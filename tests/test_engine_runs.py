import os
import subprocess
import time
from pathlib import Path

import pytest
from reuse.build import parse_build_log
from reuse.common import ReuseError
from reuse.engine import command_line


def passing(*names):
    return [{"fullTestPath": n, "state": "Success", "entries": []} for n in names]


@pytest.fixture
def demo(cmd, repo):
    cmd("new-plugin", "Demo", "--summary", "A demo plugin.")
    return repo.plugins_dir / "Demo"


def state(cmd):
    return cmd("list")[1]["plugins"][0]["verification"]["state"]


@pytest.mark.parametrize("line, file, number, code", [
    (r"C:\My Games\A.cpp(12): error C2065: 'x': undeclared identifier", r"C:\My Games\A.cpp", 12, "C2065"),
    (r"C:\G\A.cpp(12,7): fatal error C1083: Cannot open include file", r"C:\G\A.cpp", 12, "C1083"),
    (r"C:\G\A.h(30): Error: Unable to find 'class' with name 'UFoo'", r"C:\G\A.h", 30, None),
    ("/home/g/A.cpp:12:7: error: use of undeclared identifier 'x'", "/home/g/A.cpp", 12, None),
    ("A.cpp.obj : error LNK2019: unresolved external symbol", "A.cpp.obj", None, "LNK2019"),
    ("LINK : fatal error LNK1104: cannot open file", "LINK", None, "LNK1104"),
    ("ld.lld: error: undefined symbol: Foo()", "ld.lld", None, None),
])
def test_compiler_errors_are_located(line, file, number, code):
    [found] = parse_build_log(f"[1/9] Compile A.cpp\n{line}\n")
    assert (found["severity"], found["file"], found.get("line"), found.get("code")) == \
        ("error", file, number, code)


def test_windows_command_quotes_only_the_value():
    line = command_line(Path("E.exe"), [Path("C/My Game/G.uproject"), ("-AbsLog", "C:/My Logs/a.log"), "-NullRHI"],
                        windows=True)
    assert line.replace("\\", "/") == '"E.exe" "C/My Game/G.uproject" -AbsLog="C:/My Logs/a.log" -NullRHI'
    with pytest.raises(ReuseError):
        command_line(Path("E.exe"), [("-A", 'x" -B')], windows=True)


def test_doctor(cmd, fake_engine, monkeypatch, tmp_path):
    code, out = cmd("doctor")
    assert code == 0 and "5.9.0" in out["summary"]
    monkeypatch.setenv("UE_ROOT", str(tmp_path / "nowhere"))
    code, out = cmd("doctor")
    assert code == 2 and "UE_ROOT" in out["summary"] and out["fix"]


def test_no_engine_says_what_to_do(cmd, monkeypatch, tmp_path):
    monkeypatch.delenv("UE_ROOT", raising=False)
    monkeypatch.setattr(Path, "home", lambda: tmp_path)
    monkeypatch.setattr("reuse.engine._launcher_installs", lambda: iter(()))
    monkeypatch.setattr("reuse.engine._registered_builds", lambda: iter(()))
    code, out = cmd("build")
    assert code == 2 and "5.9" in out["summary"] and "UE_ROOT" in out["fix"]


def test_engine_found_by_association(cmd, fake_engine, monkeypatch):
    root = Path(os.environ["UE_ROOT"])
    monkeypatch.delenv("UE_ROOT")
    monkeypatch.setattr("reuse.engine._launcher_installs", lambda: iter([("5.8", root / "x"), ("5.9", root)]))
    monkeypatch.setattr("reuse.engine._registered_builds", lambda: iter(()))
    assert cmd("doctor")[1]["found_by"] == "EngineAssociation 5.9"


def test_build_failure(cmd, fake_engine):
    fake_engine(build_exit=6, build_output="/g/A.cpp:3:1: error: bad\n/g/A.cpp:3:1: error: bad\n/g/A.cpp:4:1: warning: hm")
    code, out = cmd("build")
    assert code == 1 and [p["message"] for p in out["problems"]] == ["bad", "hm"]


def test_build_failure_without_known_errors_shows_the_log_end(cmd, fake_engine):
    fake_engine(build_exit=5, build_output="something odd happened")
    code, out = cmd("build")
    assert code == 1 and out["log_tail"] == ["something odd happened"]


def test_passing_run_is_recorded_until_the_source_changes(cmd, fake_engine, demo):
    assert state(cmd) == "unverified"
    fake_engine(tests=passing("Reuse.Demo.A", "Reuse.Demo.B"))
    code, out = cmd("test", "Demo")
    assert code == 0 and out["verified"] == ["Demo"] and out["tests"] == {"Success": 2}
    assert state(cmd) == "verified"
    (demo / "README.md").write_bytes((demo / "README.md").read_bytes().replace(b"\n", b"\r\n"))
    assert state(cmd) == "verified"  # line endings alone do not matter
    (demo / "README.md").write_text("changed")
    assert state(cmd) == "stale"


def test_engine_receives_whole_paths(cmd, fake_engine, demo, repo):
    fake_engine(tests=passing("Reuse.Demo.A"))
    cmd("test", "Demo")
    build, editor = fake_engine.calls()
    assert build[1:4:2] == ["ReuseHostEditor", "Development"]
    assert f"-Project={repo.host.resolve()}" in build
    assert editor[1] == str(repo.host.resolve())
    assert "-ExecCmds=Automation RunTests Reuse.Demo.;Quit" in editor


@pytest.mark.parametrize("scenario, words", [
    ({"tests": []}, "no tests matched"),
    ({"tests": None, "exit": 3, "output": "Assertion failed: Ptr [File:A.cpp] [Line: 9]"}, "no test report"),
    ({"tests": passing("Reuse.Demo.A"), "exit": 1}, "exited with code 1"),
    ({"tests": passing("Reuse.Demo.A") + [{"fullTestPath": "Reuse.Demo.B", "state": "NotRun"}]}, "1 of 2"),
    ({"tests": [{"fullTestPath": "Reuse.Demo.A", "state": "Skipped"}]}, "skipped"),
    ({"tests": passing("Reuse.Other.A")}, "ran no tests: Demo"),
    ({"build_exit": 6, "tests": passing("Reuse.Demo.A")}, "tests not run"),
])
def test_anything_short_of_a_full_pass_fails(cmd, fake_engine, demo, scenario, words):
    fake_engine(**scenario)
    code, out = cmd("test", "Demo")
    assert code == 1 and not out["ok"] and words in out["summary"]
    assert state(cmd) == "unverified"


def test_failed_test_points_at_the_line(cmd, fake_engine, demo):
    fake_engine(tests=[{"fullTestPath": "Reuse.Demo.A", "state": "Fail", "entries": [
        {"event": {"type": "Info", "message": "noise"}},
        {"event": {"type": "Error", "message": "Expected 5"}, "filename": "T.cpp", "lineNumber": 40}]}])
    _, out = cmd("test", "Demo")
    assert out["problems"] == [{"severity": "error", "message": "Reuse.Demo.A: Expected 5",
                                "file": "T.cpp", "line": 40}]


@pytest.mark.parametrize("args", [("--no-build", "Demo"), ("--filter", "Reuse.Demo.A")])
def test_partial_runs_verify_nothing(cmd, fake_engine, demo, args):
    fake_engine(tests=passing("Reuse.Demo.A"))
    code, out = cmd("test", *args)
    assert code == 0 and "verified" not in out and state(cmd) == "unverified"


def test_edit_during_the_run_is_not_verified(cmd, fake_engine, demo):
    fake_engine(tests=passing("Reuse.Demo.A"), touch=str(demo / "README.md"))
    code, out = cmd("test", "Demo")
    assert code == 0 and out["verified"] == [] and "Demo" in out["not_recorded"]
    assert state(cmd) == "unverified"


def test_timeout_stops_the_engine_and_its_children(cmd, fake_engine, demo, tmp_path):
    fake_engine(hang=str(tmp_path / "pid"))
    started = time.monotonic()
    code, out = cmd("test", "Demo", "--timeout", "4")
    assert code == 1 and "stopped after 4 s" in out["summary"] and time.monotonic() - started < 30
    pid = int((tmp_path / "pid").read_text())
    time.sleep(0.5)
    if os.name == "nt":
        listing = subprocess.run(["tasklist", "/FI", f"PID eq {pid}"], capture_output=True, text=True).stdout
        assert str(pid) not in listing
    else:
        stat = Path(f"/proc/{pid}/stat")
        assert not stat.exists() or stat.read_text().rsplit(")", 1)[1].split()[0] == "Z"


def test_filter_cannot_smuggle_commands(cmd, fake_engine):
    assert cmd("test", "--filter", "A;Quit")[0] == 2
