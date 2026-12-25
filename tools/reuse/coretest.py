"""Compile and test plugin cores, the engine-free C++ in each module's Core folders."""
from __future__ import annotations

import hashlib
import os
import re
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from .build import parse_build_log, tail
from .common import FAILED, OK, ReuseError, limit_problems, problem, run_tool

# The options Unreal itself uses: no exceptions, no RTTI, shadowed names are errors.
COMMON = ["-std=c++20", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Wshadow",
          "-Wnon-virtual-dtor"]
VARIANTS = {
    "optimized": ["clang++", *COMMON, "-Werror", "-O2"],
    "sanitized": ["g++", *COMMON, "-O1", "-g", "-fsanitize=address,undefined",
                  "-fno-sanitize-recover=all",
                  # Unreal makes these errors on Windows, and clang does not see all of them.
                  "-Werror=shadow"],
}


def core_files(folder: Path):
    sources = sorted(folder.glob("Source/*/Private/Core/**/*.cpp"))
    headers = sorted([*folder.glob("Source/*/Public/Core/**/*.h"),
                      *folder.glob("Source/*/Private/Core/**/*.h")])
    return sources, headers


def _compile(command, source, headers_key, out: Path):
    key = hashlib.sha256(" ".join(map(str, command)).encode() + headers_key + source.read_bytes()
                         + str(source).encode()).hexdigest()[:24]
    obj = out / f"{source.stem}-{key}.o"
    if obj.is_file():
        return obj, ""
    temp = obj.with_suffix(f".{os.getpid()}.tmp")
    done = run_tool([*command, "-c", source, "-o", temp])
    if done.returncode == 0:
        os.replace(temp, obj)
        return obj, ""
    return None, done.stderr


def core_test_plugin(repo, name: str, timeout: int):
    folder = repo.plugin(name)
    sources, headers = core_files(folder)
    tests = sorted((folder / "CoreTests").glob("*.cpp"))
    support = repo.root / "tools" / "coretest"
    if not headers or not tests:
        return {"plugin": name, "ok": False, "summary": "no Core headers or no CoreTests/*.cpp"}
    includes = [f"-I{p}" for p in sorted({*folder.glob("Source/*/Public"), *folder.glob("Source/*/Private"),
                                         folder / "CoreTests", support})]
    headers_key = b"".join(h.read_bytes() for h in
                           [*headers, *sorted((folder / "CoreTests").glob("*.h")), support / "coretest.h"])
    result = {"plugin": name, "ok": False}
    out_root = repo.root / ".coretest" / name

    # Unreal compiles many .cpp files as one, so names in separate files can collide.
    out_root.mkdir(parents=True, exist_ok=True)
    unity = out_root / f"unity-{os.getpid()}.cpp"
    unity.write_text('#include "unreal_macros.h"\n' +
                     "".join(f'#include "{h}"\n' for h in headers if "Public" in h.parts) +
                     "".join(f'#include "{s}"\n' for s in sources))
    try:
        done = run_tool(["clang++", *COMMON, "-Werror", "-Wno-unused-function", "-fsyntax-only",
                         *includes, unity])
    finally:
        unity.unlink(missing_ok=True)
    if done.returncode:
        found, _ = limit_problems(parse_build_log(done.stderr))
        return {**result, "summary": "does not compile as Unreal would (unity build, Unreal macros)",
                "problems": found or [problem(line) for line in tail(done.stderr)]}

    for variant, command in VARIANTS.items():
        out = out_root / variant
        out.mkdir(parents=True, exist_ok=True)
        with ThreadPoolExecutor(2) as pool:
            built = list(pool.map(lambda s: _compile([*command, *includes], s, headers_key, out),
                                  [*sources, *tests, support / "main.cpp"]))
        errors = "".join(text for _, text in built)
        if errors:
            found, omitted = limit_problems(parse_build_log(errors))
            return {**result, "summary": f"{variant} build failed", "problems": found,
                    "problems_omitted": omitted}
        program = out / f"tests-{os.getpid()}"
        try:
            linked = run_tool([*command, *[o for o, _ in built], "-o", program])
            if linked.returncode:
                return {**result, "summary": f"{variant} link failed", "log_tail": tail(linked.stderr)}
            try:
                ran = run_tool([program], timeout=timeout)
            except subprocess.TimeoutExpired as e:
                text = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else e.stdout or ""
                return {**result, "summary": f"{variant} tests stopped after {timeout} s",
                        "log_tail": tail(text, 5)}
        finally:
            program.unlink(missing_ok=True)
        passed = re.findall(r"^PASS (\w+) (\d+)$", ran.stdout, re.M)
        failed = re.findall(r"^FAIL (\w+) \d+$", ran.stdout, re.M)
        result[variant] = {"passed": len(passed), "failed": failed,
                           "slowest_ms": dict(sorted(((n, int(ms)) for n, ms in passed),
                                                     key=lambda t: -t[1])[:3])}
        if ran.returncode or failed or not passed:
            found, omitted = limit_problems(parse_build_log(ran.stdout))
            result["summary"] = f"{variant} tests failed" if failed else \
                f"{variant} tests crashed (exit code {ran.returncode})" if ran.returncode else "no tests ran"
            if found:
                result["problems"] = found
            if not failed:
                result["log_tail"] = tail(ran.stdout, 3) + tail(ran.stderr, 25)
            return result
    result["ok"] = True
    result["summary"] = f"{result['optimized']['passed']} core tests passed, with and without sanitizers"
    return result


def core_test(repo, plugins=(), timeout=300):
    for compiler in ("clang++", "g++"):
        if not shutil.which(compiler):
            raise ReuseError(f"core tests need {compiler}", "run them on Linux with clang and gcc")
    names = list(dict.fromkeys(plugins)) or repo.plugin_names()
    with ThreadPoolExecutor(4) as pool:
        results = list(pool.map(lambda name: core_test_plugin(repo, name, timeout), names))
    bad = [r["plugin"] for r in results if not r["ok"]]
    summary = f"{len(bad)} of {len(results)} plugins failed: {', '.join(bad)}" if bad else \
        f"all {len(results)} plugin cores passed"
    return (FAILED if bad else OK), {"ok": not bad, "summary": summary, "plugins": results}
