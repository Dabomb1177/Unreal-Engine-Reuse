import json
import os
import shutil
import stat
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from reuse import cli, engine  # noqa: E402
from reuse.common import Repo  # noqa: E402

FAKE = Path(__file__).with_name("fake_engine.py")


@pytest.fixture
def repo(tmp_path):
    """A copy of the repository in a path with a space, as on many Windows machines."""
    root = tmp_path / "My Repo"
    shutil.copytree(ROOT / "Host", root / "Host",
                    ignore=shutil.ignore_patterns("Binaries", "Intermediate", "Saved"))
    for name in ("templates", "coretest", "ue_stubs"):
        shutil.copytree(ROOT / "tools" / name, root / "tools" / name)
    host = root / "Host" / "ReuseHost.uproject"
    data = json.loads(host.read_text())
    data["Plugins"] = []
    host.write_text(json.dumps(data, indent="\t"))
    (root / "Plugins").mkdir()
    return Repo(root)


@pytest.fixture
def cmd(repo, capsys):
    def call(*args):
        code = cli.main([str(a) for a in args], repo)
        return code, json.loads(capsys.readouterr().out)
    return call


@pytest.fixture
def fake_engine(tmp_path, monkeypatch):
    """Scripts that stand in for Unreal, to test this tool's handling of an engine.

    They prove nothing about Unreal itself or about any plugin's C++.
    """
    root = tmp_path / "Fake Engine"
    version = root / "Engine/Build/Build.version"
    version.parent.mkdir(parents=True)
    version.write_text(json.dumps({"MajorVersion": 5, "MinorVersion": 9, "PatchVersion": 0}))

    def script(path, role):
        path.parent.mkdir(parents=True, exist_ok=True)
        if os.name == "nt":
            path.write_text(f'@"{sys.executable}" "{FAKE}" {role} %*\n@exit /b %ERRORLEVEL%\n')
        else:
            path.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{FAKE}" {role} "$@"\n')
            path.chmod(path.stat().st_mode | stat.S_IXUSR)
        return path

    fake = engine.Engine(root, "test")
    script(fake.build_script, "build")
    editor = script(fake.editor.with_suffix(".bat") if os.name == "nt" else fake.editor, "editor")
    monkeypatch.setattr(engine.Engine, "editor", property(lambda self: editor))
    monkeypatch.setenv("UE_ROOT", str(root))
    monkeypatch.setenv("FAKE_CALLS", str(tmp_path / "calls.jsonl"))

    def configure(**scenario):
        monkeypatch.setenv("FAKE_SCENARIO", json.dumps(scenario))
    configure.calls = lambda: [json.loads(line) for line in
                               (tmp_path / "calls.jsonl").read_text().splitlines()]
    configure(tests=[])
    return configure
