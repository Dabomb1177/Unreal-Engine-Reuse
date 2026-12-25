"""Run Unreal automation tests without the editor window and report the outcome."""
from __future__ import annotations

import re
import time
from collections import Counter

from .build import build, record_verified, resolve_project, run_dir, tail
from .common import FAILED, OK, ReuseError, limit_problems, problem, read_json, tree_hash
from .engine import command_line, find_engine, run

CRASH = re.compile(r"(Fatal error[:!]|Assertion failed:|Ensure condition failed:|"
                   r"Unhandled Exception:|=== Critical error: ===|Signal \d+ caught)")


def parse_report(report: dict):
    """Turn Unreal's index.json into (counts by state, problems, [(test path, state)])."""
    counts, problems, tests = Counter(), [], []
    for test in report.get("tests", []):
        path = test.get("fullTestPath") or test.get("testDisplayName") or "(unnamed test)"
        state = str(test.get("state", "Unknown"))
        counts[state] += 1
        tests.append((path, state))
        if state in ("Success", "Skipped"):
            continue
        errors = [e for e in test.get("entries", [])
                  if str(e.get("event", {}).get("type", "")).lower() == "error"]
        for entry in errors:
            line = entry.get("lineNumber")
            problems.append(problem(f"{path}: {entry['event'].get('message', '')}",
                                    file=entry.get("filename") or None,
                                    line=line if isinstance(line, int) and line > 0 else None))
        if not errors:
            problems.append(problem(f"{path}: ended as {state} with no error message"))
    return counts, problems, tests


def crash_lines(text: str):
    lines = text.splitlines()
    return [problem(line.strip()) for line in lines if CRASH.search(line)]


def test(repo, plugins=(), test_filter=None, project=None, engine=None, no_build=False,
         rendering=False, timeout=1800):
    if plugins and test_filter:
        raise ReuseError("use either plugin names or --filter, not both")
    if test_filter and re.search(r"[,;\"]", test_filter):
        raise ReuseError("--filter cannot contain commas, semicolons or quotes",
                         "join several filters with +")
    uproject = resolve_project(repo, project)
    is_host = uproject == repo.host.resolve()
    names = list(dict.fromkeys(plugins)) or (repo.plugin_names() if is_host else [])
    for name in names:
        repo.plugin(name)
    if not names and not test_filter:
        raise ReuseError("nothing to test", "name a plugin, or pass --filter for your own tests")
    wanted = test_filter or "+".join(f"Reuse.{name}." for name in names)

    found = find_engine(uproject, engine)
    out = run_dir(uproject)
    hashes = {name: tree_hash(repo.plugin(name)) for name in names}
    if not no_build:
        code, built = build(repo, str(uproject), engine, out=out)
        if code != OK:
            built["summary"] = "tests not run: " + built["summary"]
            return code, built

    report_dir, log = out / "report", out / "test.log"
    command = command_line(found.editor, [
        uproject,
        ("-ExecCmds", f"Automation RunTests {wanted};Quit"),
        ("-TestExit", "Automation Test Queue Empty"),
        ("-ReportExportPath", report_dir), ("-AbsLog", out / "engine.log"),
        "-RenderOffscreen" if rendering else "-NullRHI",
        "-Unattended", "-NoPause", "-NoSplash", "-NoSound", "-stdout", "-FullStdOutLogOutput"])
    started = time.monotonic()
    exit_code = run(command, log, timeout, uproject.parent)
    text = log.read_text(encoding="utf-8", errors="replace")
    result = {"ok": False, "engine": found.version, "filter": wanted,
              "seconds": round(time.monotonic() - started), "log": str(log)}

    index = report_dir / "index.json"
    counts, problems, tests = parse_report(read_json(index)) if index.is_file() else (Counter(), [], [])
    result["tests"] = dict(counts)
    passed, total = counts["Success"], sum(counts.values())
    if exit_code is None:
        result["summary"] = f"stopped after {timeout} s; {passed} tests had passed"
        problems += crash_lines(text)
    elif not index.is_file():
        result["summary"] = f"the editor exited with code {exit_code} and wrote no test report"
        problems += crash_lines(text)
        result["log_tail"] = tail(text)
    elif not total:
        result["summary"] = f"no tests matched {wanted!r}"
    elif problems:
        result["summary"] = f"{total - passed - counts['Skipped']} of {total} tests failed"
    elif exit_code != 0:
        result["summary"] = f"all tests passed but the editor exited with code {exit_code}"
        problems += crash_lines(text)
        result["log_tail"] = tail(text)
    elif not passed:
        result["summary"] = f"all {total} matching tests were skipped"
    else:
        result["ok"] = True
        result["summary"] = f"{passed} tests passed"

    by_plugin = {name: [s for path, s in tests if path.startswith(f"Reuse.{name}.")] for name in names}
    untested = [name for name, states in by_plugin.items() if not states] if not test_filter else []
    if result["ok"] and untested:
        result["ok"] = False
        result["summary"] += f", but these plugins ran no tests: {', '.join(untested)}"
    if result["ok"] and is_host and not test_filter and not no_build:
        clean = [n for n, states in by_plugin.items() if all(s == "Success" for s in states)]
        result["verified"] = record_verified(
            repo, clean, hashes, {n: len(by_plugin[n]) for n in clean}, found.version)
        changed = sorted(set(clean) - set(result["verified"]))
        if changed:
            result["not_recorded"] = f"source changed during the run: {', '.join(changed)}"
    shown, omitted = limit_problems(problems)
    if shown:
        result["problems"] = shown
    if omitted:
        result["problems_omitted"] = omitted
    return (OK if result["ok"] else FAILED), result
