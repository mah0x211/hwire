import contextlib
import importlib.util
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

BENCH = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(BENCH / "shared/scripts"))
from registration import registered
from report_common import environment_block


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


production = module("production_report", BENCH / "production/scripts/report.py")
hashmaps = module("hashmap_report", BENCH / "hashmaps/scripts/report_hashmaps.py")


class ReportContractTests(unittest.TestCase):
    def test_request_only_registration_does_not_require_response(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            adapter = root / "example"
            adapter.mkdir()
            (adapter / "request.c").write_text(
                "int example_request_with_store(); size_t example_header_lookup();")
            self.assertEqual(list(registered(root, "_with_store", ("header_lookup",),
                                             directions=("request",))), ["example"])
            self.assertEqual(list(registered(root)), [])
            adapter.rename(root / "_example")
            self.assertEqual(list(registered(root, "_with_store", directions=("request",))), [])

    def test_production_baseline_is_fastest_first_lookup_total(self):
        def row(mean, label):
            return {"mean": mean, "label": label, "rciw": 0, "stddev": 0}
        group = {
            "A": {"parse": row(100, "A"), "hit": row(100, "A")},
            "B": {"parse": row(110, "B"), "hit": row(1, "B")},
        }
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            production.total_table(group, "hit", "Hit")
        first = next(line for line in output.getvalue().splitlines() if line.startswith("| B "))
        self.assertIn("1.00×", first)
        self.assertIn("Baseline", first)

    def test_environment_accepts_undetected_values(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "platform.txt"
            path.write_text("os: Linux\ncpu: \n")
            self.assertRegex(environment_block(path), r"(?m)^os  : Linux\ncpu : $")

    def test_hashmap_report_excludes_inactive_variants_and_maps(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "active.json").write_text(json.dumps(["example-native"]))
            result = (
                "count,samples,iterations,container_bytes,growths,mean_ns,stddev_ns,load_factor,rciw,operation,scenario,mode,map\n"
                "32,20,100,1000,0,100,0.1,0.5,0.01,build,reserved,case-sensitive,example\n")
            for name in ("example-native", "example-siphash", "disabled-native"):
                (root / f"{name}.csv").write_text(result)
            rows = hashmaps.load_results(root)
            self.assertEqual([(row["id"], row["variant"]) for row in rows],
                             [("example", "native")])
            (root / "active.json").write_text(
                json.dumps(["example-native", "example-siphash"]))
            rows = hashmaps.load_results(root)
            self.assertEqual([(row["id"], row["variant"]) for row in rows],
                             [("example", "native"), ("example", "siphash")])

    def test_hashmap_rounding_and_strict_crossover(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "active.json").write_text(json.dumps(["example-native"]))
            (root / "example-native.csv").write_text(
                "count,samples,iterations,container_bytes,growths,mean_ns,stddev_ns,load_factor,rciw,operation,scenario,mode,map\n"
                "32,20,100,1000,0,100.004,0.1,0.5,0.01,build,reserved,case-sensitive,example\n")
            self.assertEqual(hashmaps.load_results(root)[0]["mean_ns"], 100.00)
        def row(name, operation, mean):
            return {"id": name, "map": name, "operation": operation,
                    "mean_ns": mean, "stddev_ns": 0, "rciw": 0}
        rows = [row("A", "build", 100), row("A", "hit", 10),
                row("B", "build", 200), row("B", "hit", 5)]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            hashmaps.render_total_cost(rows, "hit")
        result = next(line for line in output.getvalue().splitlines() if line.startswith("| B "))
        self.assertEqual(result.split("|")[-2].strip(), "21")

    def test_hashmap_overview_places_every_key_count_in_its_column(self):
        rows = [{"map": name, "count": count, "operation": operation,
                 "mean_ns": scale * count + offset}
                for name, scale in (("A", 1), ("B", 2)) for count in (512, 32)
                for offset, operation in enumerate(hashmaps.OPERATIONS)]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            hashmaps.render_overview(rows, [32, 512])
        cells = [[cell.strip() for cell in line.split("|")[1:-1]]
                 for line in output.getvalue().splitlines() if line.startswith(("| A", "| B"))]
        self.assertEqual(cells, [["A", "33.00", "513.00"], ["B", "65.00", "1025.00"],
                                 ["A", "34.00", "514.00"], ["B", "66.00", "1026.00"],
                                 ["A", "35.00", "515.00"], ["B", "67.00", "1027.00"]])

    def test_hashmap_searches_after_removal_use_the_same_map_as_reference(self):
        def row(name, operation, mean, rciw=0):
            return {"id": name, "map": name, "operation": operation,
                    "mean_ns": mean, "stddev_ns": 0, "rciw": rciw}
        rows = [row("A", "hit-after-removal", 12), row("A", "hit-without-removal", 10),
                row("B", "hit-after-removal", 6), row("B", "hit-without-removal", 8, 0.03),
                row("B", "miss-after-removal", 1), row("B", "miss-without-removal", 1)]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            hashmaps.render_refilled(rows, "hit")
        cells = [[cell.strip() for cell in line.split("|")[1:-1]]
                 for line in output.getvalue().splitlines() if line.startswith(("| A", "| B"))]
        self.assertEqual([(c[0], c[2], c[4]) for c in cells],
                         [("B †", "1.00×", "-25.0%"), ("A", "2.00×", "+20.0%")])


if __name__ == "__main__":
    unittest.main()
