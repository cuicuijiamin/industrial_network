#include "tt5g/TtScheduleTable.h"

#include <algorithm>
#include <charconv>
#include <array>
#include <cmath>
#include <locale>
#include <map>
#include <numeric>
#include <sstream>
#include <set>
#include <tuple>
#include <stdexcept>
#include <string>

namespace tt5g {
namespace {

using Row = std::vector<std::string>;

Row split(const std::string& line)
{
    Row fields;
    std::istringstream input(line);
    for (std::string field; std::getline(input, field, ','); ) {
        const auto start = field.find_first_not_of(" \t\r");
        const auto end = field.find_last_not_of(" \t\r");
        fields.push_back(start == std::string::npos ? "" : field.substr(start, end - start + 1));
    }
    if (!line.empty() && line.back() == ',')
        fields.emplace_back();
    return fields;
}

std::vector<Row> readRows(std::istream& csv, const std::string& header)
{
    std::string line;
    if (!std::getline(csv, line))
        throw std::runtime_error("CSV is empty or could not be read");
    if (line.compare(0, 3, "\xEF\xBB\xBF") == 0)
        line.erase(0, 3);
    const auto columns = split(header);
    if (split(line) != columns)
        throw std::runtime_error("Unexpected CSV header, expected " + header);
    std::vector<Row> rows;
    for (int number = 2; std::getline(csv, line); ++number) {
        if (line.find_first_not_of(" \t\r") == std::string::npos)
            continue;
        auto row = split(line);
        if (row.size() != columns.size())
            throw std::runtime_error("Wrong number of columns on CSV line " + std::to_string(number));
        rows.push_back(std::move(row));
    }
    if (csv.bad() || rows.empty())
        throw std::runtime_error("CSV read failed or contains no data rows");
    return rows;
}

int number(const Row& row, size_t column)
{
    const auto& value = row.at(column);
    int result = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, result);
    if (parsed.ec != std::errc() || parsed.ptr != end || result < 0)
        throw std::runtime_error("Expected nonnegative integer in CSV column " + std::to_string(column + 1));
    return result;
}

bool overlapInTime(const TtScheduleEntry& a, const TtScheduleEntry& b)
{
    // The difference between window start times can be any value congruent
    // to (b.offset - a.offset) modulo gcd(a.period, b.period).
    const int64_t gcd = std::gcd(a.periodSlots, b.periodSlots);
    const int64_t delta = static_cast<int64_t>(b.offsetSlot) - a.offsetSlot;
    const auto lower = 1 - static_cast<int64_t>(b.durationSlots);
    const auto first = lower + ((delta - lower) % gcd + gcd) % gcd;
    return first < a.durationSlots;
}

} // namespace

TtScheduleTable TtScheduleTable::read(std::istream& csv)
{
    TtScheduleTable table;
    for (const auto& row : readRows(csv, "flowId,ueId,gnbId,direction,periodSlots,offsetSlot,durationSlots,carrierId,rbStart,rbCount,attemptId,replicaId")) {
        if (row[3] != "UL" && row[3] != "DL")
            throw std::runtime_error("Direction must be UL or DL");
        const auto direction = row[3] == "UL" ? Direction::UL : Direction::DL;
        TtScheduleEntry entry{number(row, 0), number(row, 1), number(row, 2), direction,
                              number(row, 4), number(row, 5), number(row, 6), number(row, 7),
                              number(row, 8), number(row, 9), number(row, 10), number(row, 11)};
        if (entry.flowId == 0 || entry.offsetSlot >= entry.periodSlots ||
            entry.durationSlots == 0 || entry.durationSlots > entry.periodSlots || entry.rbCount == 0)
            throw std::runtime_error("Invalid time or frequency window for flow " + row[0]);
        table.entries_.push_back(entry);
    }
    return table;
}

std::vector<TtFlowSpec> TtScheduleTable::readFlows(std::istream& csv)
{
    std::vector<TtFlowSpec> flows;
    for (const auto& row : readRows(csv, "flowId,sourceUeId,destinationUeId,drbId,packetBytes,periodSlots,generationSlot,deadlineSlots,reliabilityTarget")) {
        double target = 0;
        std::istringstream reliability(row[8]);
        reliability.imbue(std::locale::classic());
        if (!(reliability >> target) || !reliability.eof() || !std::isfinite(target) || target <= 0 || target > 1)
            throw std::runtime_error("Invalid reliability target for flow " + row[0]);
        flows.push_back({number(row, 0), number(row, 1), number(row, 2), number(row, 3),
                         number(row, 4), number(row, 5), number(row, 6), number(row, 7), target});
    }
    return flows;
}

void TtScheduleTable::activate(int64_t slot)
{
    if (slot < 0)
        throw std::runtime_error("Activation slot must be nonnegative");
    activationSlot_ = slot;
}

bool TtScheduleTable::hasResourceConflict() const
{
    for (auto a = entries_.begin(); a != entries_.end(); ++a)
        for (auto b = std::next(a); b != entries_.end(); ++b)
            if (a->gnbId == b->gnbId && a->direction == b->direction && a->carrierId == b->carrierId &&
                static_cast<int64_t>(a->rbStart) < static_cast<int64_t>(b->rbStart) + b->rbCount &&
                static_cast<int64_t>(b->rbStart) < static_cast<int64_t>(a->rbStart) + a->rbCount &&
                overlapInTime(*a, *b))
                return true;
    return false;
}

// 运行时查表， TtController:opportunities会调用entriesAt，从调度表中查找指定基站、方向和时隙的发送条目，供MAC执行
std::vector<const TtScheduleEntry *> TtScheduleTable::entriesAt(int gnbId, Direction direction, int64_t slot) const
{
    std::vector<const TtScheduleEntry *> entries;
    if (slot < activationSlot_)
        return entries;
    const auto relative = slot - activationSlot_;
    for (const auto& entry : entries_)
        if (entry.gnbId == gnbId && entry.direction == direction && relative >= entry.offsetSlot &&
            (relative - entry.offsetSlot) % entry.periodSlots < entry.durationSlots)
            entries.push_back(&entry);
    return entries;
}

bool TtScheduleTable::isReserved(int gnbId, Direction direction, int carrierId, int64_t slot, int rb) const
{
    const auto entries = entriesAt(gnbId, direction, slot);
    return std::any_of(entries.begin(), entries.end(), [=](const auto *entry) {
        return entry->carrierId == carrierId && rb >= entry->rbStart && rb - entry->rbStart < entry->rbCount;
    });
}

const TtScheduleEntry& TtScheduleTable::leg(int flowId, Direction direction, int replica) const
{
    const TtScheduleEntry *first = nullptr;
    for (const auto& entry : entries_)
        if (entry.flowId == flowId && entry.direction == direction &&
            entry.replicaId == replica && entry.attemptId == 0 &&
            (!first || entry.offsetSlot < first->offsetSlot))
            first = &entry;
    if (first)
        return *first;
    throw std::runtime_error("No TT schedule leg for flow " + std::to_string(flowId));
}

int64_t TtScheduleTable::remainingRbs(const TtScheduleEntry& entry) const
{
    int64_t total = 0;
    for (const auto& candidate : entries_)
        if (candidate.flowId == entry.flowId && candidate.direction == entry.direction &&
            candidate.replicaId == entry.replicaId && candidate.attemptId == entry.attemptId &&
            (candidate.offsetSlot > entry.offsetSlot ||
             (candidate.offsetSlot == entry.offsetSlot && candidate.segmentId >= entry.segmentId)))
            total += candidate.rbCount;
    return total;
}

void TtScheduleTable::selectScheduledFlows(std::vector<TtFlowSpec>& flows) const
{
    std::map<int, int> firstUplink;
    for (const auto& entry : entries_) {
        if (entry.direction != Direction::UL || entry.replicaId != 0 || entry.attemptId != 0)
            continue;
        auto [it, inserted] = firstUplink.emplace(entry.flowId, entry.offsetSlot);
        if (!inserted)
            it->second = std::min(it->second, entry.offsetSlot);
    }
    flows.erase(std::remove_if(flows.begin(), flows.end(), [&](const auto& flow) {
        return firstUplink.find(flow.flowId) == firstUplink.end();
    }), flows.end());
    for (auto& flow : flows)
        flow.generationSlot = firstUplink.at(flow.flowId);
}

void TtScheduleTable::prepareHarqSegments()
{
    using Attempt = std::vector<TtScheduleEntry>;
    std::map<std::tuple<int, Direction, int>, std::map<int, Attempt>> bursts;
    for (const auto& entry : entries_)
        bursts[{entry.flowId, entry.direction, entry.replicaId}][entry.attemptId].push_back(entry);

    std::vector<TtScheduleEntry> segments;
    for (auto& [leg, attempts] : bursts) {
        // Split at the union of slot boundaries so all attempts carry the same
        // transport blocks even when their RBs are spread across different slots.
        std::set<int64_t> boundaries;
        for (auto& [id, windows] : attempts) {
            std::sort(windows.begin(), windows.end(), [](const auto& a, const auto& b) {
                return a.offsetSlot < b.offsetSlot;
            });
            int64_t end = 0;
            for (const auto& window : windows) {
                end += window.rbCount;
                boundaries.insert(end);
            }
        }
        for (const auto& [id, windows] : attempts) {
            int64_t offset = 0;
            int segmentId = 0;
            auto boundary = boundaries.begin();
            for (const auto& window : windows) {
                const auto end = offset + window.rbCount;
                int rb = window.rbStart;
                while (offset < end) {
                    auto segment = window;
                    segment.rbStart = rb;
                    segment.rbCount = *boundary - offset;
                    segment.segmentId = segmentId++;
                    segments.push_back(segment);
                    rb += segment.rbCount;
                    offset = *boundary++;
                }
            }
        }
    }
    entries_ = std::move(segments);
}

void TtScheduleTable::validate(const std::vector<TtFlowSpec>& flows, int numUes, int numGnbs,
                                int numBands, int processingSlots, Mode mode) const
{
    if (hasResourceConflict())
        throw std::runtime_error("Conflicting TT reservations on the same direction and carrier");
    const int replicas = replicaCount(mode);
    const int maxAttempts = usesHarqBurst(mode) ? 4 : 1;
    std::map<int, const TtFlowSpec *> flowIds;
    for (const auto& flow : flows) {
        if (flow.flowId <= 0 || !flowIds.emplace(flow.flowId, &flow).second ||
            flow.drbId <= 0 || flow.drbId > 32 ||
            flow.sourceUeId < 0 || flow.sourceUeId >= numUes ||
            flow.destinationUeId < 0 || flow.destinationUeId >= numUes ||
            flow.sourceUeId == flow.destinationUeId || flow.packetBytes <= 0 ||
            flow.generationSlot < 0 || flow.generationSlot >= flow.periodSlots ||
            flow.deadlineSlots <= 0 || flow.deadlineSlots > flow.periodSlots ||
            !std::isfinite(flow.reliabilityTarget) || flow.reliabilityTarget <= 0 || flow.reliabilityTarget > 1)
            throw std::runtime_error("Invalid requirements for flow " + std::to_string(flow.flowId));
    }

    using Attempts = std::map<std::pair<int, int>, const TtScheduleEntry *>;
    std::map<int, std::array<std::map<Direction, Attempts>, 2>> byFlow;
    for (const auto& entry : entries_) {
        auto found = flowIds.find(entry.flowId);
        if (found == flowIds.end() || entry.ueId >= numUes || entry.gnbId < 1 || entry.gnbId > numGnbs ||
            entry.periodSlots != found->second->periodSlots || entry.carrierId != 0 || entry.durationSlots != 1 ||
            entry.attemptId >= maxAttempts || entry.replicaId >= replicas ||
            static_cast<int64_t>(entry.rbStart) + entry.rbCount > numBands ||
            !byFlow[entry.flowId][entry.replicaId][entry.direction].emplace(
                    std::make_pair(entry.attemptId, entry.offsetSlot), &entry).second)
            throw std::runtime_error("Invalid schedule entry for flow " + std::to_string(entry.flowId));
    }

    std::map<std::pair<int, int>, int> bearerOwners;
    for (const auto& flow : flows) {
        for (int replica = 0; replica < replicas; ++replica) {
            const auto& ul = byFlow[flow.flowId][replica][Direction::UL];
            const auto& dl = byFlow[flow.flowId][replica][Direction::DL];
            if (ul.empty() || dl.empty())
                throw std::runtime_error("Missing UL or DL leg for flow " + std::to_string(flow.flowId));
            for (const auto *attempts : {&ul, &dl}) {
                const auto& first = *attempts->begin()->second;
                int attemptId = 0;
                int previousOffset = -1;
                std::vector<int64_t> widths(1, 0);
                for (const auto& [key, attempt] : *attempts) {
                    if ((previousOffset == -1 && key.first != 0) ||
                        (key.first != attemptId && key.first != attemptId + 1) ||
                        attempt->offsetSlot <= previousOffset ||
                        attempt->gnbId != first.gnbId || attempt->ueId != first.ueId)
                        throw std::runtime_error("Inconsistent attempt sequence for flow " + std::to_string(flow.flowId));
                    if (key.first != attemptId) {
                        attemptId = key.first;
                        widths.push_back(0);
                    }
                    widths.back() += attempt->rbCount;
                    previousOffset = attempt->offsetSlot;
                }
                if ((mode == Mode::Both && widths.size() < 2) ||
                    !std::all_of(widths.begin(), widths.end(), [&](auto width) { return width == widths.front(); }))
                    throw std::runtime_error("Invalid HARQ attempt count or unequal RB totals for flow " +
                                             std::to_string(flow.flowId));
                const auto [owner, inserted] = bearerOwners.emplace(std::make_pair(first.ueId, flow.drbId), flow.flowId);
                if (!inserted && owner->second != flow.flowId)
                    throw std::runtime_error("DRB " + std::to_string(flow.drbId) + " is shared by multiple TT flows on UE " +
                                             std::to_string(first.ueId));
            }
            const auto& ulFirst = *ul.begin()->second;
            const auto& dlFirst = *dl.begin()->second;
            const auto& ulLast = *ul.rbegin()->second;
            const auto& dlLast = *dl.rbegin()->second;
            if (ulFirst.gnbId != dlFirst.gnbId || ulFirst.ueId == dlFirst.ueId ||
                ulFirst.offsetSlot < flow.generationSlot ||
                dlFirst.offsetSlot - static_cast<int64_t>(ulLast.offsetSlot) < 2LL + std::max(1, processingSlots) ||
                2LL + dlLast.offsetSlot - flow.generationSlot > flow.deadlineSlots)
                throw std::runtime_error("Invalid endpoint or generation/UL/processing/DL/deadline order for flow " +
                                         std::to_string(flow.flowId));
            if (ulFirst.ueId != flow.sourceUeId || dlFirst.ueId != flow.destinationUeId)
                throw std::runtime_error("Schedule path does not match source/destination UE of flow " +
                                         std::to_string(flow.flowId));
            if (replica > 0) {
                const auto& primaryDl = byFlow[flow.flowId][0].at(Direction::DL);
                const bool synchronized = std::equal(dl.begin(), dl.end(), primaryDl.begin(), primaryDl.end(),
                    [](const auto& a, const auto& b) { return a.first == b.first; });
                if (dlFirst.gnbId == primaryDl.begin()->second->gnbId || !synchronized)
                    throw std::runtime_error("MT-SR requires distinct gNBs with synchronized DL for flow " +
                                             std::to_string(flow.flowId));
            }
        }
    }
}

} // namespace tt5g
