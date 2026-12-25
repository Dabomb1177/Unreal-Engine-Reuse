#!/usr/bin/env python3
"""Runs the threaded core tests under ThreadSanitizer, with g++ or the compiler named in CXX.

Then does it again with the one memory order that publishes events weakened, to show that a race would be
noticed. Takes a minute or two and prints one line of JSON.
"""
import json
import os
import pathlib
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

PLUGIN = pathlib.Path(__file__).resolve().parents[1]
CORE = PLUGIN / "Source" / "BlackBox"
HARNESS = PLUGIN.parents[1] / "tools" / "coretest"
PUBLISH = "Head.store(ReservedAt + Size, std::memory_order_release)"


def build_and_run(folder, headers):
    """(races reported, tests failed, other trouble)"""
    compiler = os.environ.get("CXX", "g++")
    flags = ["-std=c++20", "-O1", "-g", "-fsanitize=thread", "-fno-exceptions", "-fno-rtti", "-Wno-tsan"]
    includes = [f"-I{path}" for path in (*headers, CORE / "Public", CORE / "Private", PLUGIN / "CoreTests", HARNESS)]
    sources = [*(CORE / "Private" / "Core").glob("*.cpp"), PLUGIN / "CoreTests" / "BlackBoxThreadTests.cpp", HARNESS / "main.cpp"]

    def compile_one(source):
        target = folder / (source.stem + ".o")
        # Compiled from a copy, so that a changed header next to it is not found first.
        done = subprocess.run([compiler, *flags, *includes, "-c", "-x", "c++", "-", "-o", target], input=source.read_text(encoding="utf-8"),
                              capture_output=True, text=True)
        return target, done.stderr if done.returncode else ""
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        built = list(pool.map(compile_one, sources))
    trouble = "".join(error for _, error in built)
    if not trouble:
        linked = subprocess.run([compiler, *flags, *[target for target, _ in built], "-o", folder / "tests"], capture_output=True, text=True)
        trouble = linked.stderr if linked.returncode else ""
    if trouble:
        return 0, 0, trouble[:2000]
    ran = subprocess.run([folder / "tests"], capture_output=True, text=True, errors="replace")
    return ran.stderr.count("WARNING: ThreadSanitizer: data race"), ran.stdout.count("\nFAIL "), ""


def main():
    with tempfile.TemporaryDirectory() as temporary:
        normal, weakened = pathlib.Path(temporary, "normal"), pathlib.Path(temporary, "weakened")
        patched = weakened / "Core"
        normal.mkdir()
        patched.mkdir(parents=True)
        header = (CORE / "Private" / "Core" / "BlackBoxThreads.h").read_text(encoding="utf-8")
        assert header.count(PUBLISH) == 1, "BlackBoxThreads.h changed; update PUBLISH in this script"
        (patched / "BlackBoxThreads.h").write_text(header.replace(PUBLISH, PUBLISH.replace("release", "relaxed")), encoding="utf-8")
        races, failed, trouble = build_and_run(normal, [])
        control = build_and_run(weakened, [weakened]) if not trouble else (0, 0, "")
    good = not trouble and not control[2] and races == 0 and failed == 0 and control[0] > 0
    print(json.dumps({"ok": good, "races": races, "failed_tests": failed, "races_when_weakened": control[0], "trouble": trouble or control[2]}))
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
