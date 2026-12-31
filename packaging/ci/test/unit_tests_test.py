#!/usr/bin/env python3
"""No test may get lost between the jobs without the count at the end saying so."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).parents[1]))
import unit_tests


def tests(file, count):
    return [{"name": f"{file} {i}", "file": file} for i in range(count)]


def report(rows, **changes):
    choices = [{"name": row["name"]} for row in rows]
    return {"listing": False, "picked": len(rows), "executed": len(rows), "passed": len(rows), "choices": choices, "exclusions": [], **changes}


TESTS = [row for i in range(30) for row in tests(f"pkg/engine/web/{i:02}_tests.blood", 11 + i * 3)]
TESTS += tests("pkg/app/app_tests.blood", 40) + tests("pkg/layout/flex_tests.blood", 300) + tests("pkg/css/css_tests.blood", 5)


class UnitTests(unittest.TestCase):
    def setUp(self):
        self.groups = unit_tests.plan(TESTS)
        self.reports = {name: report(rows) for name, rows in self.groups.items()}

    def problems(self, listed=None):
        return "\n".join(unit_tests.count(TESTS, self.reports, listed)[0])

    def test_groups_hold_every_test_once_in_whole_files(self):
        self.assertEqual(list(self.groups), ["web-1", "web-2", "web-3", "app", "rest"])
        names = [row["name"] for rows in self.groups.values() for row in rows]
        self.assertEqual(sorted(names), sorted(row["name"] for row in TESTS))
        files = [file for rows in self.groups.values() for file in {row["file"] for row in rows}]
        self.assertEqual(len(files), len(set(files)))
        sizes = [len(self.groups[f"web-{i}"]) for i in (1, 2, 3)]
        self.assertLess(max(sizes) - min(sizes), 200)

    def test_few_tests_stay_in_one_job(self):
        self.assertEqual(list(unit_tests.plan(TESTS[:50])), ["web"])
        self.assertEqual(unit_tests.plan([]), {})

    def test_same_name_twice_is_refused(self):
        with self.assertRaises(ValueError):
            unit_tests.plan(TESTS + TESTS[:1])

    def test_count_accepts_a_complete_run(self):
        self.assertEqual(self.problems(report(TESTS, listing=True)), "")

    def test_count_finds_what_is_missing(self):
        lost = self.groups["app"][0]["name"]
        self.reports["app"] = report(self.groups["app"][1:])
        self.assertIn(f"missing 1: {lost}", self.problems())
        del self.reports["app"]
        self.assertIn("app has no report", self.problems())

    def test_count_finds_what_ran_twice_or_failed(self):
        self.reports["app"] = report(self.groups["app"] + self.groups["rest"][:1])
        self.assertIn("too many 1", self.problems())
        self.reports["app"] = report(self.groups["app"], passed=39)
        self.assertIn("39 passed", self.problems())

    def test_count_accepts_tests_for_other_systems(self):
        rows = self.groups["app"]
        self.reports["app"] = report(rows[1:], exclusions=[{"name": rows[0]["name"]}])
        self.assertEqual(self.problems(), "")

    def test_count_compares_the_plan_with_the_list(self):
        self.assertIn("compared with a run of all tests: missing 1", self.problems(report(TESTS + tests("pkg/new_tests.blood", 1), listing=True)))


if __name__ == "__main__":
    unittest.main()
