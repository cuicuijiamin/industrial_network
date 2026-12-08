import csv
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from GenerateConfig import MODES, SECONDARY_FIELDS, SOURCE_FIELDS, find_batches, write_scenario


class GenerateConfigTest(unittest.TestCase):
    def write_logs(self, directory, count):
        for mode in MODES:
            burst = mode in {"DHarq", "Both"}
            up = "[[[0. 0]]. [[1. 0]]]" if burst else "[[[0. 0]]]"
            down = "[[[4. 132]]. [[5. 132]]]" if burst else "[[[3. 132]]]"
            with (directory / f"flow{count}{mode}.csv").open("w", newline="") as file:
                writer = csv.writer(file)
                writer.writerow(SOURCE_FIELDS)
                writer.writerow((3, 20, 1, 10, "UE28", "gNB0", "UE5", up, down))

    def test_batches_preserve_attempts_and_shift_two_directions(self):
        with TemporaryDirectory() as tmp:
            base = Path(tmp)
            for count in (100, 200, 300):
                self.write_logs(base, count)
            batches = dict(find_batches(base))
            self.assertEqual(list(batches), [100, 200, 300])
            output = base / "Configure" / "flow100"
            write_scenario(batches[100], output, 264, 40, 1, 3, 800, 0.999)
            self.assertEqual(
                {path.name for path in output.iterdir()},
                {"flow.csv", "normal.csv", "dharq.csv", "mtsr.csv", "both.csv", "omnetpp.ini"},
            )
            expected_slots = {"mtsr": {"UL": [0], "DL": [3]}, "both": {"UL": [0, 1], "DL": [4, 5]}}
            for mode, by_direction in expected_slots.items():
                with (output / f"{mode}.csv").open(newline="") as file:
                    rows = list(csv.DictReader(file))
                for direction, slots in by_direction.items():
                    for replica in (0, 1):
                        matching = [row for row in rows if row["direction"] == direction and int(row["replicaId"]) == replica]
                        self.assertEqual([int(row["offsetSlot"]) for row in matching], slots)
                        self.assertEqual([int(row["attemptId"]) for row in matching], list(range(len(slots))))
                        self.assertTrue(all(int(row["rbStart"]) == replica * 66 for row in matching))
                        self.assertEqual({int(row["ueId"]) for row in matching}, {28 if direction == "UL" else 5})
                        self.assertEqual({int(row["gnbId"]) for row in matching}, {replica + 1})

            ini = (output / "omnetpp.ini").read_text()
            self.assertIn('*.ttController.flowFile = absFilePath("flow.csv")', ini)
            for mode in MODES:
                self.assertIn(f'*.ttController.scheduleFile = absFilePath("{mode.lower()}.csv")', ini)
            self.assertEqual([line for line in ini.splitlines() if line.startswith("*.numUe =")], ["*.numUe = 29"])
            self.assertIn("*.ue[28].radio[1].app[0].replica = 1", ini)

    def test_rejects_explicit_secondary_on_wrong_rb(self):
        with TemporaryDirectory() as tmp:
            base = Path(tmp)
            self.write_logs(base, 100)
            with (base / "flow100MtSr.csv").open("w", newline="") as file:
                writer = csv.writer(file)
                writer.writerow(SOURCE_FIELDS + SECONDARY_FIELDS)
                writer.writerow((3, 20, 1, 10, "UE28", "gNB0", "UE5",
                                 "[[[0. 0]]]", "[[[3. 132]]]", "gNB1", "[[[0. 67]]]", "[[[3. 198]]]"))
            output = base / "Configure" / "flow100"
            with self.assertRaisesRegex(ValueError, r"secondary uplink.*\+66"):
                write_scenario(dict(find_batches(base))[100], output, 264, 40, 1, 3, 800, 0.999)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
