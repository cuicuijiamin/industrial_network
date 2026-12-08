"""Convert scheduler logs into one set of OMNeT++ configurations per flow count."""

import argparse
import csv
import math
import re
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

SIMULATIONS = Path(__file__).resolve().parents[1] / "simulations"
MODES = ("Normal", "DHarq", "MtSr", "Both")
DUAL_MODES = {"MtSr", "Both"}
BURST_MODES = {"DHarq", "Both"}
LOG_NAME = re.compile(r"flow([1-9][0-9]*)(Normal|DHarq|MtSr|Both)\.csv", re.IGNORECASE)
SOURCE_FIELDS = (
    "flow_id", "packet_period", "packet_size", "deadline_time", "source_device",
    "base_station", "end_device", "uplink", "downlink",
)
SECONDARY_FIELDS = ("secondary_base_station", "secondary_uplink", "secondary_downlink")
FLOW_FIELDS = (
    "flowId", "sourceUeId", "destinationUeId", "drbId", "packetBytes",
    "periodSlots", "generationSlot", "deadlineSlots", "reliabilityTarget",
)
SCHEDULE_FIELDS = (
    "flowId", "ueId", "gnbId", "direction", "periodSlots", "offsetSlot",
    "durationSlots", "carrierId", "rbStart", "rbCount", "attemptId", "replicaId",
)
INTEGER = r"[0-9]+(?:\.0*)?"
RB_PAIR = re.compile(rf"\[\s*({INTEGER})\s+({INTEGER})\s*\]")
ATTEMPT = re.compile(rf"\[\s*{RB_PAIR.pattern}(?:\s*\.\s*{RB_PAIR.pattern})*\s*\]")
ALLOCATION = re.compile(rf"\[\s*{ATTEMPT.pattern}(?:\s*\.\s*{ATTEMPT.pattern})*\s*\]")


@dataclass(frozen=True)
class Flow:
    id: int
    source: int
    destination: int
    period: int
    deadline: int
    size: int


@dataclass(frozen=True)
class ScheduledFlow:
    flow: Flow
    uplink: list[list[tuple[int, int, int]]]
    downlink: list[list[tuple[int, int, int]]]


def parse_attempt(value, first_rb, width, expected_rbs):
    slots = defaultdict(set)
    pairs = RB_PAIR.findall(value)
    for time, frequency in pairs:
        slot, rb = (int(number.partition(".")[0]) for number in (time, frequency))
        if not first_rb <= rb < first_rb + width or rb in slots[slot]:
            raise ValueError(f"duplicate or out-of-range RB {rb} in slot {slot}")
        slots[slot].add(rb)
    if len(pairs) != expected_rbs:
        raise ValueError("allocated RB count differs from packet_size")
    ranges = []
    for slot, rbs in sorted(slots.items()):
        start = min(rbs)
        if max(rbs) - start + 1 != len(rbs):
            raise ValueError(f"RBs in slot {slot} must form a contiguous range")
        ranges.append((slot, start - first_rb, len(rbs)))
    return ranges


def parse_allocation(value, first_rb, width, expected_rbs, burst):
    if not ALLOCATION.fullmatch(value.strip()):
        raise ValueError("expected a list of attempts with integer [slot. RB.] pairs")
    attempts = [parse_attempt(item.group(), first_rb, width, expected_rbs) for item in ATTEMPT.finditer(value)]
    if (burst and not 2 <= len(attempts) <= 4) or (not burst and len(attempts) != 1):
        raise ValueError("unexpected number of attempts for this mode")
    if any(previous[-1][0] >= current[0][0] for previous, current in zip(attempts, attempts[1:])):
        raise ValueError("attempt slots must increase without overlap")
    return attempts


def read_flows(source, mode, bands, processing_slots):
    def ue_index(name):
        match = re.fullmatch(r"UE([0-9]+)", name)
        if not match:
            raise ValueError(f"invalid UE label {name!r}")
        return int(match[1])

    flows = []
    ids = set()
    cells = set()
    dual = mode in DUAL_MODES
    burst = mode in BURST_MODES
    width = bands // 2 if dual else bands
    with source.open(newline="", encoding="utf-8-sig") as file:
        reader = csv.DictReader(file)
        header = tuple(reader.fieldnames or ())
        explicit_secondary = dual and header == SOURCE_FIELDS + SECONDARY_FIELDS
        if header != SOURCE_FIELDS and not explicit_secondary:
            raise ValueError(f"{source.name}: unexpected {mode} scheduler CSV header")
        for row in reader:
            try:
                if None in row or any(value is None for value in row.values()):
                    raise ValueError("unexpected number of CSV columns")
                id_, period, size, deadline = (
                    int(row[key]) for key in ("flow_id", "packet_period", "packet_size", "deadline_time")
                )
                sender = ue_index(row["source_device"])
                receiver = ue_index(row["end_device"])
                if id_ in ids or id_ <= 0 or size <= 0 or not 0 < deadline <= period or sender == receiver:
                    raise ValueError("invalid flow ID, size, period, deadline or endpoints")
                if not re.fullmatch(r"gnb[0-9]+", row["base_station"], re.IGNORECASE):
                    raise ValueError("invalid gNB label")
                primary_cell = row["base_station"].lower()
                secondary = None
                up = parse_allocation(row["uplink"], 0, width, size, burst)
                down = parse_allocation(row["downlink"], bands, width, size, burst)
                if explicit_secondary:
                    secondary = row["secondary_base_station"]
                    if not re.fullmatch(r"gnb[0-9]+", secondary, re.IGNORECASE) or secondary.lower() == primary_cell:
                        raise ValueError("invalid secondary gNB label")
                    secondary = secondary.lower()
                    for direction, primary, lower in (("uplink", up, 0), ("downlink", down, bands)):
                        # Local RB indices are relative to each sub-band, so equality
                        # verifies that the explicit secondary uses exactly the +width shift.
                        secondary_grants = parse_allocation(
                            row[f"secondary_{direction}"], lower + width, width, size, burst
                        )
                        if secondary_grants != primary:
                            raise ValueError(f"secondary {direction} must mirror the primary with RB offset +{width}")
                ul_start, ul_end = up[0][0][0], up[-1][-1][0]
                dl_start, dl_end = down[0][0][0], down[-1][-1][0]
                if dl_end >= period or dl_start - ul_end < 2 + max(1, processing_slots):
                    raise ValueError("slot offsets violate the period or gNB processing bound")
                if dl_end - ul_start + 2 > deadline:
                    raise ValueError("deadline is shorter than the OMNeT++ radio pipeline")
                flows.append(ScheduledFlow(Flow(id_, sender, receiver, period, deadline, size), up, down))
                ids.add(id_)
                cells.add((primary_cell, secondary))
            except ValueError as error:
                raise ValueError(f"{source.name} line {reader.line_num}, flow {row['flow_id']}: {error}") from error
    if not flows or len(cells) != 1:
        raise ValueError(f"{source.name}: expected at least one flow and a consistent gNB path mapping")
    return flows


def resource_rows(scheduled_flows, mode, bands):
    occupied = defaultdict(list)
    for scheduled in scheduled_flows:
        flow = scheduled.flow
        for replica in range(2 if mode in DUAL_MODES else 1):
            for direction, ue, attempts in (("UL", flow.source, scheduled.uplink), ("DL", flow.destination, scheduled.downlink)):
                for attempt, grants in enumerate(attempts):
                    for slot, start, count in grants:
                        start += replica * (bands // 2)
                        for rb in range(start, start + count):
                            reservations = occupied[direction, rb]
                            for period, other_slot, other_flow in reservations:
                                if (slot - other_slot) % math.gcd(flow.period, period) == 0:
                                    raise ValueError(f"{mode}: flows {other_flow} and {flow.id} collide on {direction} band {rb}")
                            reservations.append((flow.period, slot, flow.id))
                        yield (flow.id, ue, replica + 1, direction, flow.period,
                               slot, 1, 0, start, count, attempt, replica)


def assign_bearers(flows):
    used = defaultdict(set)
    result = {}
    for flow in flows:
        unavailable = used[flow.source] | used[flow.destination]
        drb = next((value for value in range(2, 33) if value not in unavailable), None)
        if drb is None:
            raise ValueError(f"flow {flow.id} cannot use a free DRB on both endpoint UEs")
        used[flow.source].add(drb)
        used[flow.destination].add(drb)
        result[flow.id] = drb
    return result, used


def render_ini(schedules, used, bands, processing_slots, numerology, activation_slot, legacy):
    num_ues = max(used) + 1
    flow_file = "flows.csv" if legacy else "flow.csv"
    harq_processes = 5
    for mode, flows in schedules.items():
        if mode in BURST_MODES:
            continue
        in_flight = defaultdict(int)
        for scheduled in flows:
            flow = scheduled.flow
            # A native ACK can arrive after the MAC tick three slots after transmission.
            copies = 1 + 3 // flow.period
            in_flight["UL", flow.source] += copies * len(scheduled.uplink[0])
            in_flight["DL", flow.destination] += copies * len(scheduled.downlink[0])
        harq_processes = max(harq_processes, max(in_flight.values()))
    if harq_processes >= 255:
        raise ValueError("the schedule exceeds the supported HARQ process ID range")
    lines = [
        "[General]",
        "network = tt_5g.simulations.Tt5gNetwork",
        "sim-time-limit = 2s",
        "seed-set = 42",
        "**.routingRecorder.enabled = false",
        "*.ttController.**.vector-recording = true",
        "**.vector-recording = false",
        "**.cmdenv-log-level = off",
        f"*.numUe = {num_ues}",
        "*.numBgCells = 0",
        "*.ue[*].servingNodeId = 0",
        "*.ue[*].nrServingNodeId = 1",
        "*.gnb.macNodeId = 1",
        "**.mobility.initFromDisplayString = false",
        "*.gnb.mobility.initialX = 500m",
        "*.gnb.mobility.initialY = 500m",
        "*.gnb.mobility.initialZ = 3m",
        "*.ue[*].mobility.initialZ = 1.5m",
        '*.gnb.cellularNic.channelModelType = "tt_5g.tt5g.InFactoryChannelModel"',
        '**.cellularNic.nrChannelModelType = "tt_5g.tt5g.InFactoryChannelModel"',
        "**.factoryClutterDensity = 0.6",
        "**.factoryClutterSize = 2m",
        "*.carrierAggregation.numComponentCarriers = 1",
        "*.carrierAggregation.componentCarrier[0].carrierFrequency = 28GHz",
        f"*.carrierAggregation.componentCarrier[0].numerologyIndex = {numerology}",
        f"*.carrierAggregation.componentCarrier[0].numBands = {bands}",
        "*.carrierAggregation.componentCarrier[0].useTdd = false",
        f'*.ttController.flowFile = absFilePath("{flow_file}")',
        f"*.ttController.activationSlot = {activation_slot}",
        f"*.ttController.processingSlots = {processing_slots}",
        "*.ttController.enableTt = true",
        '**.cellularNic.nrMac.typename = "tt_5g.tt5g.TtNrMacUe"',
        '*.gnb.cellularNic.mac.typename = "tt_5g.tt5g.TtNrMacGnb"',
        '*.gnb.cellularNic.ip2nic.typename = "tt_5g.tt5g.TtGnbForwarder"',
        '**.rrc.bearerManagement.nrRlcUmEntityModuleType = "tt_5g.tt5g.TtNrRlcUmEntity"',
        "*.gnb.cellularNic.mac.maxHarqRtx = 0",
        "**.cellularNic.nrMac.maxHarqRtx = 0",
        f"*.gnb.cellularNic.mac.harqProcesses = {harq_processes}",
        f"**.cellularNic.nrMac.harqProcesses = {harq_processes}",
        "*.gnb.cellularNic.mac.harqFbEvaluationTimer = 1",
        "**.cellularNic.nrMac.harqFbEvaluationTimer = 1",
        "*.bearerConfigurator.ulQfiRules = [{dscpAsQfi: true}]",
    ]
    if not legacy:
        lines.append("*.ttController.useScheduledFlows = true")
    if DUAL_MODES.intersection(schedules):
        lines += [
            "*.secondaryGnb.macNodeId = 2",
            "*.secondaryGnb.mobility.initialX = 500m",
            "*.secondaryGnb.mobility.initialY = 520m",
            "*.secondaryGnb.mobility.initialZ = 3m",
            '*.secondaryGnb.cellularNic.channelModelType = "tt_5g.tt5g.InFactoryChannelModel"',
            '*.secondaryGnb.cellularNic.mac.typename = "tt_5g.tt5g.TtNrMacGnb"',
            '*.secondaryGnb.cellularNic.ip2nic.typename = "tt_5g.tt5g.TtGnbForwarder"',
            "*.secondaryGnb.cellularNic.mac.maxHarqRtx = 0",
            f"*.secondaryGnb.cellularNic.mac.harqProcesses = {harq_processes}",
            "*.secondaryGnb.cellularNic.mac.harqFbEvaluationTimer = 1",
        ]
    for mode, flows in schedules.items():
        config = "ImportedNormal" if legacy else mode
        table = "schedule.csv" if legacy else f"{mode.lower()}.csv"
        replicas = 2 if mode in DUAL_MODES else 1
        lines += [
            "",
            f"[Config {config}]",
            f'description = "Imported {mode} schedule in a 3GPP InF-DL factory"',
            f'*.ttController.mode = "{mode}"',
            f'*.ttController.scheduleFile = absFilePath("{table}")',
        ]
        if replicas == 2:
            lines.append("network = tt_5g.simulations.Tt5gDualCell")
        lines.extend(render_devices(flows, used, num_ues, replicas))
    if not legacy and "Normal" in schedules:
        lines += [
            "",
            "[Config Dynamic]",
            "extends = Normal",
            'description = "Native NR MAXCI dynamic scheduling with the Normal traffic"',
            "*.ttController.enableTt = false",
            '**.cellularNic.nrMac.typename = "simu5g.stack.mac.NrMacUe"',
            '*.gnb.cellularNic.mac.typename = "simu5g.stack.mac.NrMacGnb"',
            '**.rrc.bearerManagement.nrRlcUmEntityModuleType = "simu5g.stack.rlc.NrRlcUmEntity"',
            '*.gnb.cellularNic.mac.schedulingDisciplineUl = "MAXCI"',
            '*.gnb.cellularNic.mac.schedulingDisciplineDl = "MAXCI"',
        ]
        for discipline, description in (
            ("MAXCI", "maximum carrier-to-interference"),
            ("PF", "proportional fair"),
            ("DRR", "deficit round robin"),
            ("MAXCI_MB", "multiband maximum carrier-to-interference"),
        ):
            lines += [
                "",
                f"[Config Dynamic_{discipline}]",
                "extends = Dynamic",
                f'description = "Native NR {description} scheduling"',
                f'*.gnb.cellularNic.mac.schedulingDisciplineUl = "{discipline}"',
                f'*.gnb.cellularNic.mac.schedulingDisciplineDl = "{discipline}"',
            ]
    return "\n".join(lines) + "\n"


def render_devices(flows, used, num_ues, replicas):
    radio_pattern = ".radio[*]" if replicas == 2 else ""
    bearers = [f'{{ue: "ue[*]{radio_pattern}", coreNetwork: "5gc", drbId: 1, mappedQfis: [0], isDefault: true, rlcMode: "UM", lcg: 3}}']
    senders = defaultdict(list)
    destinations = set()
    for scheduled in flows:
        flow = scheduled.flow
        senders[flow.source].append(flow.id)
        destinations.add(flow.destination)
    lines = []
    for ue in range(num_ues):
        device = f"ue[{ue}]"
        for drb in sorted(used.get(ue, ())):
            bearers.append(f'{{ue: "{device}{radio_pattern}", coreNetwork: "5gc", drbId: {drb}, mappedQfis: [{drb}], rlcMode: "UM", lcg: 0}}')
        angle = 2 * math.pi * ue / num_ues
        position = f"*.{device}" if replicas == 2 else f"*.{device}.mobility"
        lines += [
            f"{position}.initialX = {500 + 10 * math.cos(angle):.6f}m",
            f"{position}.initialY = {500 + 10 * math.sin(angle):.6f}m",
        ]
        for replica in range(replicas):
            prefix = f"*.{device}.radio[{replica}]" if replicas == 2 else f"*.{device}"
            lines.append(f"{prefix}.numApps = {len(senders[ue]) + (ue in destinations)}")
            for index, flow_id in enumerate(senders[ue]):
                app = f"{prefix}.app[{index}]"
                lines += [
                    f'{app}.typename = "tt_5g.tt5g.TtPeriodicUdpApp"',
                    f"{app}.flowId = {flow_id}",
                    f"{app}.replica = {replica}",
                    f"{app}.destPort = 1000",
                ]
            if ue in destinations:
                app = f"{prefix}.app[{len(senders[ue])}]"
                lines += [f'{app}.typename = "tt_5g.tt5g.TtUdpSink"', f"{app}.localPort = 1000"]
    lines.append("*.bearerConfigurator.staticDrbs = [" + ", ".join(bearers) + "]")
    return lines


def convert(source, output, total_rbs=264, bytes_per_rb=40, processing_slots=1,
            numerology=3, activation_slot=800, reliability_target=0.999):
    return write_scenario({"Normal": source}, output, total_rbs, bytes_per_rb, processing_slots,
                          numerology, activation_slot, reliability_target, legacy=True)


def write_scenario(sources, output, total_rbs, bytes_per_rb, processing_slots,
                   numerology, activation_slot, reliability_target, *, legacy=False):
    if total_rbs < 2 or total_rbs % 2 or bytes_per_rb < 1:
        raise ValueError("FDD total RBs must be positive and even, and bytes per RB must be positive")
    if DUAL_MODES.intersection(sources) and total_rbs % 4:
        raise ValueError("dual-path FDD requires an equal RB sub-band for each path and direction")
    if processing_slots < 0 or activation_slot < 2 or not 0 <= numerology <= 4 or not 0 < reliability_target <= 1:
        raise ValueError("invalid processing delay, activation slot, numerology or reliability target")
    bands = total_rbs // 2
    schedules = {mode: read_flows(source, mode, bands, processing_slots) for mode, source in sources.items()}
    by_id = {}
    generation_slots = {}
    for mode, scheduled_flows in schedules.items():
        for scheduled in scheduled_flows:
            flow = scheduled.flow
            if by_id.setdefault(flow.id, flow) != flow:
                raise ValueError(f"{mode}: flow {flow.id} has inconsistent requirements across modes")
            generation_slots.setdefault(flow.id, scheduled.uplink[0][0][0])
    flows = list(by_id.values())
    drbs, used = assign_bearers(flows)
    num_ues = max(used) + 1
    allocations = {mode: list(resource_rows(entries, mode, bands))
                   for mode, entries in schedules.items()}
    flow_rows = [(flow.id, flow.source, flow.destination, drbs[flow.id], flow.size * bytes_per_rb,
                  flow.period, generation_slots[flow.id], flow.deadline, reliability_target) for flow in flows]
    ini = render_ini(schedules, used, bands, processing_slots, numerology, activation_slot, legacy)
    tables = [(output / ("flows.csv" if legacy else "flow.csv"), FLOW_FIELDS, flow_rows)]
    for mode, rows in allocations.items():
        filename = "schedule.csv" if legacy else f"{mode.lower()}.csv"
        tables.append((output / filename, SCHEDULE_FIELDS, rows))
    ini_path = output / "omnetpp.ini"
    targets = {path.resolve() for path, _, _ in tables} | {ini_path.resolve()}
    if any(source.resolve() in targets for source in sources.values()):
        raise ValueError("output must not overwrite the input CSV")
    output.mkdir(parents=True, exist_ok=True)
    for path, header, rows in tables:
        with path.open("w", newline="", encoding="utf-8") as file:
            writer = csv.writer(file)
            writer.writerow(header)
            writer.writerows(rows)
    ini_path.write_text(ini, encoding="utf-8")
    return len(flows), num_ues, sum(map(len, allocations.values()))


def find_batches(log_directory):
    groups = defaultdict(dict)
    for path in sorted(log_directory.iterdir()):
        match = LOG_NAME.fullmatch(path.name)
        if not match or not path.is_file():
            continue
        count = int(match[1])
        mode = next(name for name in MODES if name.lower() == match[2].lower())
        if mode in groups[count]:
            raise ValueError(f"flow{count}: multiple CSV files for {mode}")
        groups[count][mode] = path
    if not groups:
        raise ValueError(f"{log_directory}: no flow<count><mode>.csv files")
    for count, sources in sorted(groups.items()):
        missing = [mode for mode in MODES if mode not in sources]
        if missing:
            raise ValueError(f"flow{count}: missing CSV files for {', '.join(missing)}")
        yield count, {mode: sources[mode] for mode in MODES}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input_csv", nargs="?", type=Path, help="legacy single-file Normal conversion")
    parser.add_argument("--log-dir", type=Path, help="batch input directory (defaults to the project's log/)")
    parser.add_argument("--output-dir", type=Path, help="batch output root (defaults to simulations/Configure/)")
    parser.add_argument("--total-rbs", type=int, default=264)
    parser.add_argument("--bytes-per-rb", type=int, default=40, help="UDP payload bytes per input packet_size unit")
    parser.add_argument("--processing-slots", type=int, default=1)
    parser.add_argument("--numerology", type=int, default=3)
    parser.add_argument("--activation-slot", type=int, default=800)
    parser.add_argument("--reliability-target", type=float, default=0.999)
    args = parser.parse_args()
    if args.input_csv and args.log_dir:
        parser.error("specify either a single input CSV or --log-dir")
    options = (args.total_rbs, args.bytes_per_rb, args.processing_slots, args.numerology,
               args.activation_slot, args.reliability_target)
    try:
        if args.input_csv:
            output = args.output_dir or SIMULATIONS / "generated" / args.input_csv.stem
            flows, ues, allocations = convert(args.input_csv, output, *options)
            print(f"Generated {flows} flows, {ues} primary UE slots and {allocations} reservations in {output.resolve()}")
        else:
            output = args.output_dir or SIMULATIONS / "Configure"
            for count, sources in find_batches(args.log_dir or SIMULATIONS.parent / "log"):
                folder = output / f"flow{count}"
                flows, ues, allocations = write_scenario(sources, folder, *options)
                print(f"Generated {flows} flows, {ues} primary UE slots and {allocations} reservations in {folder.resolve()}")
    except (ValueError, OSError, csv.Error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
