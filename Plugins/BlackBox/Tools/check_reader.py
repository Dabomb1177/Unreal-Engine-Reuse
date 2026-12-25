#!/usr/bin/env python3
"""Proves that blackbox.py gives the same answers as the C++ core on the same files.

The core test BlackBoxReaderTests.cpp writes recordings, questions and the answers of the C++ core to a
folder and runs this with it. Texts and whole numbers must be equal, other numbers to 9 digits.
"""
import importlib.util
import json
import math
import os
import sys
import time


def difference(ours, theirs, path=""):
    """Where two answers differ, or None."""
    if isinstance(ours, bool) or isinstance(theirs, bool) or not isinstance(ours, (int, float)) or not isinstance(theirs, (int, float)):
        if type(ours) is not type(theirs):
            return f"{path}: {ours!r} instead of {theirs!r}"
        if isinstance(ours, dict):
            if list(ours) != list(theirs):
                return f"{path}: has {list(ours)} instead of {list(theirs)}"
            return next(filter(None, (difference(ours[key], theirs[key], f"{path}.{key}") for key in ours)), None)
        if isinstance(ours, list):
            if len(ours) != len(theirs):
                return f"{path}: {len(ours)} items instead of {len(theirs)}"
            return next(filter(None, (difference(a, b, f"{path}[{i}]") for i, (a, b) in enumerate(zip(ours, theirs)))), None)
        return None if ours == theirs else f"{path}: {ours!r} instead of {theirs!r}"
    if isinstance(ours, int) and isinstance(theirs, int):
        same = ours == theirs
    else:
        same = math.isclose(ours, theirs, rel_tol=1e-9, abs_tol=1e-9)
    return None if same else f"{path}: {ours!r} instead of {theirs!r}"


def main(folder):
    spec = importlib.util.spec_from_file_location("blackbox", os.path.join(os.path.dirname(os.path.abspath(__file__)), "blackbox.py"))
    blackbox = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(blackbox)
    started, asked, answered, wrong = time.time(), 0, 0, 0
    with open(os.path.join(folder, "cases.jsonl"), encoding="utf-8") as lines:
        for line in lines:
            case = json.loads(line)
            files, others = ([blackbox.File(os.path.join(folder, name)) for name in case[key]] for key in ("files", "with"))
            recording, other = blackbox.Recording(files), blackbox.Recording(others) if others else None
            for question, theirs in case["asked"]:
                ours = json.loads(json.dumps(blackbox.tidy(blackbox.answer(recording, question, other))))
                asked += 1
                answered += theirs["ok"]
                found = difference(ours, theirs)
                if found:
                    wrong += 1
                    if wrong <= 10:
                        print(f"{case['name']}: {question}\n  {found}"[:600])
    print(f"{asked} questions, {answered} with an answer, {wrong} answered differently, {time.time() - started:.1f} s")
    return 1 if wrong or not asked else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
