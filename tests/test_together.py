"""The plugins of a zombies game, together: whole matches with their real cores, and the guide that connects them.

tests/together/Match.h is the game around the cores. To look at a match by hand, run the program that is built here:
  .coretest/together/together --seed 5 --players 3 --rounds 12 --verbose
  .coretest/together/together --seeds 8 --off AntiStuck      (or any other name in struct Switches)
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
CORES = ["HordeNav", "AntiStuck", "RoundDirector", "CrowdBudget", "ArenaEconomy"]
GUIDE = ROOT / "docs" / "zombies-game.md"
WORKERS = min(4, os.cpu_count() or 1)

# Seed, players, first and last round, frames per second. Late rounds have up to a hundred zombies at once.
MATCHES = [(1, 1, 1, 5, 60), (2, 2, 5, 8, 20), (34, 4, 12, 12, 20), (35, 4, 13, 13, 30), (23, 3, 9, 10, 20)]
COMPARED = MATCHES[2:4]  # Many zombies at once.
BUSY = MATCHES[4]
QUICK = MATCHES[0]
SHORTEST = (1, 1, 1, 1, 60)
MUST_BE_ZERO = ["working_replaced", "seen_appearing", "seen_moved", "wrong_points", "wrong_counts", "over_budget",
                "endless_rounds", "left_lent", "moved_by_two", "slow_while_freed", "no_way_seconds"]

# The tools with which ArenaEconomy judges a design play no part in a match and take long to compile.
SPARED = {"Planner", "Balance"}

needs_clang = pytest.mark.skipif(not shutil.which("clang++"), reason="needs clang++")


def build():
    """Compile the cores and the match with all of them. Kept until a file changes."""
    source = ROOT / "tests" / "together" / "main.cpp"
    folders = {name: ROOT / "Plugins" / name / "Source" / name for name in CORES}
    files = sorted([Path(__file__), *source.parent.glob("*"), *(ROOT / "Plugins/AntiStuck/CoreTests").glob("Sim.h"),
                    *(ROOT / "Plugins/CrowdBudget/CoreTests").glob("EngineTick.h"),
                    *(f for folder in folders.values() for f in folder.glob("*/Core/**/*") if f.is_file())])
    key = hashlib.sha256(b"".join(str(f).encode() + f.read_bytes() for f in files)).hexdigest()
    out = ROOT / ".coretest" / "together"
    out.mkdir(parents=True, exist_ok=True)
    program, mark = out / "together", out / "built"
    if program.is_file() and mark.is_file() and mark.read_text() == key:
        return program

    def includes(names):
        return [f"-I{folders[name] / part}" for name in names for part in ("Public", "Private")]

    def compile_one(job):
        name, file, include = job
        done = subprocess.run(["clang++", "-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Wshadow",
                               *include, "-c", file, "-o", out / f"{name}.o"], capture_output=True, text=True)
        assert done.returncode == 0, done.stderr[:4000]
        return out / f"{name}.o"

    jobs = [("main", source, includes(CORES))]
    for name, folder in folders.items():
        jobs += [(f"{name}-{f.stem}", f, includes([name])) for f in folder.glob("Private/Core/**/*.cpp") if f.stem not in SPARED]
    jobs.sort(key=lambda job: -job[1].stat().st_size)
    with ThreadPoolExecutor(WORKERS) as pool:
        objects = list(pool.map(compile_one, jobs))
    done = subprocess.run(["clang++", *objects, "-o", program], capture_output=True, text=True)
    assert done.returncode == 0, done.stderr[:4000]
    mark.write_text(key)
    return program


def play(match, *off):
    seed, players, first, last, hz = match
    command = [build.program, "--seed", seed, "--players", players, "--from", first, "--rounds", last, "--hz", hz]
    for name in off:
        command += ["--off", name]
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, timeout=300)
    assert done.returncode == 0, done.stderr
    return json.loads(done.stdout)


SYSTEMS = ["AntiStuck", "HordeNav", "CrowdBudget"]
# What is noticed when a connection is missing, and in which match.
BROKEN = {
    "AntiStuckAsksHorde": (BUSY, lambda r, n: r["noticed"] == 0 and r["stuck_seconds"] > 5 * max(5, n["stuck_seconds"])),
    "HordeIsTold": (QUICK, lambda r, n: r["moved_by_two"] > 0),
    "HordeGetsBack": (QUICK, lambda r, n: r["left_lent"] > 0),
    "DirectorKnowsWhy": (BUSY, lambda r, n: r["working_replaced"] > 0),
    "FullRateWhileFreed": (BUSY, lambda r, n: r["slow_while_freed"] > 0),
    "DoorTellsHorde": (QUICK, lambda r, n: r["no_way_seconds"] > 0),
    "DoorTellsDirector": (QUICK, lambda r, n: r["spawned_behind_doors"] == 0),
    "PoolForgetsPoints": (QUICK, lambda r, n: r["wrong_points"] > 0),
    "DeadLeaveHorde": (SHORTEST, lambda r, n: r["wrong_counts"] > 0),
    "HordePassesDowned": (BUSY, lambda r, n: r["over_downed"] < n["over_downed"] / 10),
}


@pytest.fixture(scope="module")
def played():
    """Every match of these tests, all at once: they are separate programs."""
    build.program = build()
    jobs = [(m,) for m in [*MATCHES, SHORTEST]] + [(m, name) for name in SYSTEMS for m in COMPARED]
    jobs += [(match, name) for name, (match, _) in BROKEN.items()]
    with ThreadPoolExecutor(WORKERS) as pool:
        return dict(zip(jobs, pool.map(lambda job: play(*job), jobs)))


def total(results, name):
    return sum(r[name] for r in results)


@needs_clang
def test_matches_are_sound(played):
    matches = [played[m,] for m in MATCHES]
    for result in matches:
        assert {name: result[name] for name in MUST_BE_ZERO} == dict.fromkeys(MUST_BE_ZERO, 0), result
        assert result["rounds"] >= 5, result
        assert result["doors"] >= 2 and result["spawned_behind_doors"] > 0, result
        assert result["longest_stuck"] < 20, result
    assert total(matches, "kills") > 1000
    assert max(r["most_alive"] for r in matches) >= 40
    assert total(matches, "freed") > 50
    # Whoever is caught is free again soon: in all of these matches together, for less than a thousandth of the time.
    assert total(matches, "stuck_seconds") < 0.001 * total(matches, "zombie_seconds")


@needs_clang
def test_equal_seeds_give_equal_matches(played):
    first, second = played[MATCHES[0],], play(MATCHES[0])
    assert {k: v for k, v in first.items() if k != "took"} == {k: v for k, v in second.items() if k != "took"}
    assert first["hash"] != played[MATCHES[1],]["hash"]


@needs_clang
def test_each_system_contributes(played):
    normal = [played[m,] for m in COMPARED]
    without = {name: [played[m, name] for m in COMPARED] for name in SYSTEMS}
    assert total(without["AntiStuck"], "stuck_seconds") > 5 * max(5, total(normal, "stuck_seconds"))
    assert total(without["AntiStuck"], "replaced") > total(normal, "replaced")
    assert total(without["HordeNav"], "stuck_seconds") > total(normal, "stuck_seconds")
    assert min(r["moves_per_frame"] for r in without["CrowdBudget"]) == 1 > max(r["moves_per_frame"] for r in normal)
    # What the budget saves does not get zombies caught.
    assert total(normal, "stuck_seconds") < total(without["CrowdBudget"], "stuck_seconds") + 20


@needs_clang
@pytest.mark.parametrize("off", BROKEN)
def test_broken_connections_are_noticed(played, off):
    match, notices = BROKEN[off]
    assert notices(played[match, off], played[match,]), played[match, off]


# ---------------------------------------------------------------- the guide

ENGINE = {
    "AddDynamic", "PlayAnimMontage", "GetCapsuleComponent", "SetCollisionEnabled", "SetCollisionResponseToChannel", "GetPlayerState",
    "SetLifeSpan", "ApplyDamage", "TakeDamage", "BeginPlay", "HasAuthority", "Min", "ACharacter", "AIController",
}


def headers(folder):
    return "\n".join(f.read_text(encoding="utf-8") for f in sorted(folder.glob("Source/*/Public/*.h")))


def declarations():
    """Every class of the plugins, with the functions and properties that its header declares, and how many arguments each takes."""
    classes = {}
    for plugin in sorted((ROOT / "Plugins").iterdir()):
        text = re.sub(r"//[^\n]*|/\*.*?\*/", "", headers(plugin), flags=re.S)
        text = re.sub(r"\bU(?:PROPERTY|FUNCTION|ENUM|CLASS|STRUCT)\((?:[^()]|\([^()]*\))*\)", "", text)
        parts = re.split(r"\n(?:class|struct|enum class)\s+(?:\w+_API\s+)?(?=\w+\s*(?:final\s*)?(?::|\{|\n))", text)
        for part in parts[1:]:
            name = re.match(r"\w+", part).group(0)
            body = part.split("\n};")[0]
            members = classes.setdefault(name, {})
            for call in re.finditer(r"\b(\w+)\s*\(([^()]*(?:\([^()]*\)[^()]*)*)\)\s*(?:const)?\s*(?:override)?\s*(?:;|\{|=)", body):
                arguments = [a for a in call.group(2).split(",") if a.strip()]
                members[call.group(1)] = (sum("=" not in a for a in arguments), len(arguments))
            for value in re.finditer(r"\b(\w+)(?:\s*=[^;(]*|\s*\{[^;(]*\})?;", body):
                members.setdefault(value.group(1), None)
            for value in re.finditer(r"^\s*(\w+)\s*(?:=\s*\d+)?\s*,?\s*$", body, re.M):
                members.setdefault(value.group(1), None)
    return classes


def arguments_of(text, start):
    depth, count, some = 0, 0, False
    for c in text[start:]:
        if c in "([{<" and not (c == "<" and depth == 0):
            depth += 1
        elif c in ")]}>" and depth:
            depth -= 1
        elif c == ")":
            return count + some
        elif c == "," and not depth:
            count += 1
        some = some or not c.isspace()
    raise AssertionError("no end")


def check_guide(text):
    classes, problems = declarations(), []
    code = "\n".join(re.findall(r"```cpp\n(.*?)```", text, re.S))
    known = {member for members in classes.values() for member in members} | set(classes)
    known |= set(re.findall(r"\bA\w+::(\w+)\(", code))  # Functions of the game itself.
    code = re.sub(r"//[^\n]*", "", code)
    variables = dict((m.group(1), m.group(2)) for m in re.finditer(r"\b(\w+) = CreateDefaultSubobject<(\w+)>", code))
    variables |= {m.group(2): m.group(1) for m in re.finditer(r"\b(U\w+)\* (\w+)\b", code)}
    variables |= {"Purchasable": "UArenaPurchasableComponent", "HordeDoor": "UHordeNavDoorComponent", "Shooter": "UHitRewindShooterComponent"}
    uses = [(variables[m.group(1)], m.group(2), m.end()) for m in re.finditer(r"\b(\w+)->(\w+)\b", code) if m.group(1) in variables]
    uses += [(m.group(1), m.group(2), m.end()) for m in re.finditer(r"\b([UE]\w+)::(\w+)", code) if m.group(1) in classes]
    uses += [(m.group(1), m.group(2), m.end()) for m in re.finditer(r"\b(U\w+)::Get\(this\)->(\w+)", code)]
    for owner, member, end in uses:
        takes = classes.get(owner, {}).get(member, "missing")
        if takes == "missing":
            problems.append(f"{owner} has no {member}")
        elif takes and code[end:end + 1] == "(" and not takes[0] <= arguments_of(code, end + 1) <= takes[1]:
            problems.append(f"{owner}::{member} takes {takes} arguments")
    prose = re.sub(r"```.*?```", "", text, flags=re.S)
    for quoted in re.findall(r"`([^`\n]+)`", prose):
        for name in re.findall(r"\b[UAFE]?[A-Z][a-z]\w*[A-Z]\w*\b|\bb[A-Z]\w+\b", quoted) if "/" not in quoted else []:
            if name not in known | ENGINE and not (ROOT / "Plugins" / name).is_dir() and not re.search(rf"\b{name}\b", SOURCES):
                problems.append(f"nothing is called {name}")
    return problems, len(uses)


SOURCES = "\n".join(f.read_text(encoding="utf-8") for f in sorted((ROOT / "Plugins").glob("*/Source/**/*.cpp")))


def test_everything_the_guide_names_exists():
    problems, checked = check_guide(GUIDE.read_text(encoding="utf-8"))
    assert problems == []
    assert checked > 35


@pytest.mark.parametrize("old, new", [
    ("HordeNav->SetHeld(true)", "HordeNav->SetHold(true)"), ("SetPaused(true)", "SetPaused()"), ("`ClosedZones`", "`LockedZones`"),
    ("&UHordeNavDoorComponent::SetOpen", "&UHordeNavDoorComponent::Open")])
def test_mistakes_in_the_guide_are_found(old, new):
    text = GUIDE.read_text(encoding="utf-8")
    assert old in text
    assert check_guide(text.replace(old, new))[0]


def test_agents_find_the_guide():
    assert "docs/zombies-game.md" in (ROOT / "AGENTS.md").read_text(encoding="utf-8")
