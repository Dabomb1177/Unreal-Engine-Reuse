"""Compile a project's editor target and reduce the log to its errors."""
from __future__ import annotations

import os
import re
import time
from pathlib import Path

from .common import FAILED, OK, ReuseError, limit_problems, problem, tree_hash, write_json
from .engine import PLATFORM, command_line, find_engine, run

DIAGNOSTICS = [
    # MSVC, C# rules files and Unreal Header Tool: File.cpp(12,3): error C2065: text
    re.compile(r"^\s*(?:\[[^\]]*\]\s*)?(?P<file>(?:[A-Za-z]:)?[^():]+?)\((?P<line>\d+)(?:,\d+)?\)\s*:\s*"
               r"(?P<sev>fatal error|error|warning)\s*(?P<code>[A-Z]+\d+)?\s*:\s*(?P<msg>.+)$", re.I),
    # Clang: /path/File.cpp:12:3: error: text
    re.compile(r"^\s*(?:\[[^\]]*\]\s*)?(?P<file>(?:[A-Za-z]:)?[^:]+):(?P<line>\d+):\d+:\s*"
               r"(?P<sev>fatal error|error|warning):\s*(?P<msg>.+)$", re.I),
    # MSVC linker: Module.obj : error LNK2019: text
    re.compile(r"^\s*(?P<file>[^:]*?(?:LINK|\.obj|\.lib|\.dll))\s*:\s*"
               r"(?P<sev>fatal error|error)\s*(?P<code>LNK\d+)\s*:\s*(?P<msg>.+)$", re.I),
    # LLVM linker
    re.compile(r"^\s*(?P<file>ld\.lld|ld|lld-link)\s*:\s*(?P<sev>error)\s*:\s*(?P<msg>.+)$", re.I),
]
GENERAL = re.compile(r"^\s*(?:Unhandled exception|ERROR|BUILD FAILED|UnrealBuildTool failed)\b[:\s]", re.I)


def parse_build_log(text: str):
    problems, general = [], []
    for raw in text.splitlines():
        for pattern in DIAGNOSTICS:
            m = pattern.match(raw)
            if m:
                g = m.groupdict()
                problems.append(problem(
                    g["msg"].strip(), file=g["file"].strip(),
                    line=int(g["line"]) if g.get("line") else None, code=g.get("code"),
                    severity="warning" if g["sev"].lower() == "warning" else "error"))
                break
        else:
            if GENERAL.match(raw):
                general.append(problem(raw.strip()))
    if not any(p["severity"] == "error" for p in problems):
        problems += general
    return problems


def tail(text: str, lines=15):
    return [line for line in text.splitlines() if line.strip()][-lines:]


def run_dir(uproject: Path) -> Path:
    """A new folder per run, so agents working at the same time never share output."""
    name = f"{time.strftime('%Y%m%d-%H%M%S')}-{os.getpid()}"
    return uproject.parent / "Saved" / "Reuse" / name


def resolve_project(repo, project: str | None) -> Path:
    path = Path(project).expanduser().resolve() if project else repo.host.resolve()
    if path.is_dir():
        found = sorted(path.glob("*.uproject"))
        if len(found) != 1:
            raise ReuseError(f"{path} contains {len(found)} .uproject files",
                             "pass the .uproject file itself")
        path = found[0]
    if path.suffix != ".uproject" or not path.is_file():
        raise ReuseError(f"{path} is not a .uproject file")
    return path


def build(repo, project=None, engine=None, target=None, timeout=7200, out: Path | None = None):
    uproject = resolve_project(repo, project)
    found = find_engine(uproject, engine)
    log = (out or run_dir(uproject)) / "build.log"
    command = command_line(found.build_script, [
        target or f"{uproject.stem}Editor", PLATFORM, "Development",
        ("-Project", uproject), "-WaitMutex", "-NoHotReloadFromIDE"])
    started = time.monotonic()
    code = run(command, log, timeout, uproject.parent)
    text = log.read_text(encoding="utf-8", errors="replace")
    problems, omitted = limit_problems(parse_build_log(text))
    result = {"ok": code == 0, "engine": found.version, "seconds": round(time.monotonic() - started),
              "log": str(log)}
    if code is None:
        result["summary"] = f"build stopped after {timeout} s"
    elif code == 0:
        result["summary"] = "build succeeded"
    else:
        errors = sum(p["severity"] == "error" for p in problems)
        result["summary"] = f"build failed (exit code {code})"
        if not errors:
            result["log_tail"] = tail(text)
    if problems:
        result["problems"] = problems
    if omitted:
        result["problems_omitted"] = omitted
    return (OK if code == 0 else FAILED), result


def record_verified(repo, names, hashes, tests_by_plugin, engine_version):
    """Mark plugins whose source did not change while it was built and tested."""
    recorded = []
    for name in names:
        folder = repo.plugin(name)
        if tree_hash(folder) == hashes[name]:
            write_json(folder / "verified.json", {
                "source_hash": hashes[name], "engine": engine_version, "platform": PLATFORM,
                "tests": tests_by_plugin[name], "date": time.strftime("%Y-%m-%d", time.gmtime())})
            recorded.append(name)
    return recorded
