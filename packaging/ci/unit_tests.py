#!/usr/bin/env python3
"""Splits the unit tests over jobs, runs one group of them, and counts at the end that every test ran once.

unit_tests.py plan OUT_DIR [--only FILE...]  writes tests.json, all tests or those of some files, and prints the groups
unit_tests.py run GROUP DIR [--minutes N]    runs a group and writes DIR/GROUP.json
unit_tests.py count DIR                      compares the reports in DIR with tests.json

A test of the web engine, of the script engine or of the app compiles that whole part, however few tests are run: about ten
minutes and most of a runner's memory. One process that compiles two of them has the first in memory during the second. So each
has jobs of its own, split by file. All other packages together take a few minutes.
"""

import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys

# Groups by path, and the number of jobs for each. What no other group takes goes to "rest".
GROUPS = {
    "web": (("pkg/engine/web/",), 2),
    "scripts": (("pkg/engine/js/",), 1),
    "app": (("pkg/app/",), 1),
    # Programs of their own around the engine, with a test or two each.
    "probes": (("bench/memory/", "tests/apps/", "tests/sites/"), 1),
}
# A workspace of its own, for a tool that is run by hand, and what compiler.sh adds to the library and tests there.
NOT_OURS = ("tools/idl/", "packaging/flashwright/std/")
# More tests than this in one job are worth another one.
WORTH_A_JOB = 100


def written():
    """How many tests each file declares, as its text says: the plan must not depend on the compiler's answer alone."""
    lines = subprocess.run(["git", "grep", "-cE", '^test "', "--", "*.blood"], stdout=subprocess.PIPE, text=True, check=True).stdout.splitlines()
    counts = Counter({file: int(number) for file, number in (line.rsplit(":", 1) for line in lines)})
    return Counter({file: number for file, number in counts.items() if not file.startswith(NOT_OURS)})


def split(rows, count):
    """Whole files, in order, in up to `count` parts with about as many tests each."""
    files = Counter(row["file"] for row in rows)
    count = min(count, len(files), len(rows) // WORTH_A_JOB + 1)
    part_of, before = {}, 0
    for file in sorted(files):
        part_of[file] = (before + files[file] // 2) * count // len(rows)
        before += files[file]
    parts = [[] for _ in range(count)]
    for row in rows:
        parts[part_of[row["file"]]].append(row)
    return [part for part in parts if part]


def plan(rows):
    rows = sorted(rows, key=lambda row: (row["file"], row["name"]))
    if len({row["name"] for row in rows}) != len(rows):
        raise ValueError("two tests have the same name")
    pools = {name: [] for name in (*GROUPS, "rest")}
    for row in rows:
        pools[next((name for name, (paths, _) in GROUPS.items() if row["file"].startswith(paths)), "rest")].append(row)
    groups = {}
    for name, pool in pools.items():
        parts = split(pool, GROUPS[name][1] if name in GROUPS else 1) if pool else []
        for i, part in enumerate(parts, 1):
            groups[name if len(parts) == 1 else f"{name}-{i}"] = part
    return groups


def failures(report):
    """What a person needs to know about the tests that did not pass."""
    for row in report["choices"]:
        seen = row["observation"]
        if row["refusal"]:
            yield f"{row['name']}: does not compile\n{row['refusal']}"
        elif not row["replay_passed"] and (seen is None or seen["stop"] != "Complete"):
            seen = seen or {"stop": "did not run", "detail": "", "stdout": "", "stderr": ""}
            yield "\n".join(filter(None, (f"{row['name']}: {seen['stop']}", seen["detail"], seen["stdout"], seen["stderr"])))


def passed(report):
    """The tests that a report says ran and passed now, and those that this system leaves out."""
    if report["listing"]:
        raise ValueError("a list is not a run")
    ran = [row["name"] for row in report["choices"]]
    if (report["picked"], report["executed"], report["passed"]) != (len(ran),) * 3:
        raise ValueError(f"{report['picked']} tests, {report['executed']} ran and {report['passed']} passed")
    return ran, [row["name"] for row in report["exclusions"]]


def difference(expected, actual):
    expected, actual = Counter(expected), Counter(actual)
    missing, extra = list((expected - actual).elements()), list((actual - expected).elements())
    return [f"{word} {len(names)}: {', '.join(names[:10])}" for word, names in (("missing", missing), ("too many", extra)) if names]


def count(tests, reports):
    """Problems with the reports of all groups together: none if every test of the plan ran once and passed."""
    problems, ran, left_out = [], [], []
    for name in plan(tests):
        if name not in reports:
            problems.append(f"{name} has no report")
            continue
        try:
            names, excluded = passed(reports[name])
            ran += names
            left_out += excluded
        except ValueError as error:
            problems.append(f"{name}: {error}")
    problems += difference([row["name"] for row in tests], ran + left_out)
    return problems, len(ran), len(left_out)


def blood(*args, minutes, report):
    """Runs the compiler with a limit on time and memory. Its answer goes to a file, what it says meanwhile to the log."""
    limited = Path(__file__).with_name("limited.sh")
    with open(report, "w") as out:
        return subprocess.run([limited, str(minutes), "blood", *args], stdout=out, check=False).returncode


def run(group, directory, minutes):
    rows = plan(json.loads((directory / "tests.json").read_text()))[group]
    files = sorted({row["file"] for row in rows})
    report = directory / f"{group}.json"
    print(f"{len(rows)} tests in {len(files)} files", flush=True)
    names = [arg for row in rows for arg in ("-k", row["name"])]
    code = blood("test", "--all-reaching", "--exact", *names, "--json", minutes=minutes, report=report)
    if code == 124:
        # A test that does not compile makes the compiler link every other one by itself, which takes hours. A check names it.
        print(f"The tests of {group} took more than {minutes} minutes. Does one of these files not compile?\n" + "\n".join(files), flush=True)
        report.unlink()
        subprocess.run([Path(__file__).with_name("limited.sh"), "25", "blood", "check", "--all-errors", *files], check=False)
        return 1
    try:
        answer = json.loads(report.read_text())
    except ValueError:
        print(report.read_text()[-20000:])
        return code or 1
    for text in failures(answer):
        print(f"\n{text}")
    print(f"\n{answer['passed']} passed, {answer['failed']} failed, {answer['refused']} do not compile, {answer['skipped']} left out")
    return code


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    command = commands.add_parser("plan")
    command.add_argument("directory", type=Path)
    command.add_argument("--only", nargs="*")
    command = commands.add_parser("run")
    command.add_argument("group")
    command.add_argument("directory", type=Path)
    command.add_argument("--minutes", type=int, default=30)
    command = commands.add_parser("count")
    command.add_argument("directory", type=Path)
    args = parser.parse_args()
    if args.command == "run":
        return run(args.group, args.directory, args.minutes)
    if args.command == "plan":
        answer = subprocess.run(["blood", "map", "--kind", "test", "--all", "--limit", "100000", "--json"], stdout=subprocess.PIPE, check=True)
        rows = [{"name": row["name"], "file": row["file"]} for row in json.loads(answer.stdout)]
        problems = difference(written().elements(), [row["file"] for row in rows])
        if problems:
            print("The compiler's list of tests differs from the sources, by file:", *problems, sep="\n", file=sys.stderr)
            return 1
        if args.only is not None:
            rows = [row for row in rows if row["file"] in args.only]
        args.directory.mkdir(parents=True, exist_ok=True)
        (args.directory / "tests.json").write_text(json.dumps(rows))
        groups = plan(rows)
        for name, group in groups.items():
            print(f"{name}: {len(group)} tests in {len({row['file'] for row in group})} files", file=sys.stderr)
        print(json.dumps(list(groups)))
        return 0
    read = {path.stem: json.loads(path.read_text()) for path in args.directory.glob("*.json")}
    problems, ran, left_out = count(read.pop("tests"), read)
    print("\n".join(problems) or f"All {ran} tests ran once and passed. {left_out} are for other systems.")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
