"""Shared result type, repository paths and small file helpers."""
from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import subprocess
import tempfile
import time
from pathlib import Path

try:
    import fcntl
except ImportError:  # Windows, where nothing here starts compilers itself
    fcntl = None

REPO = Path(__file__).resolve().parents[2]
MAX_PROBLEMS = 20

OK, FAILED, UNUSABLE = 0, 1, 2

# Never part of a plugin's source: build output, and the records this tool writes.
GENERATED_DIRS = {"Binaries", "Intermediate", "Saved", "DerivedDataCache", "__pycache__"}
RECORD_FILES = {"verified.json", ".reuse-install.json"}
TEXT_SUFFIXES = {".h", ".hpp", ".inl", ".cpp", ".c", ".cs", ".ini", ".json", ".md", ".txt",
                 ".uplugin", ".uproject", ".usf", ".ush", ".py", ".csv"}


class ReuseError(Exception):
    """The command could not run at all (bad arguments, no engine, unreadable file)."""

    def __init__(self, message: str, fix: str = ""):
        super().__init__(message)
        self.fix = fix


def problem(message, *, file=None, line=None, code=None, severity="error"):
    item = {"severity": severity, "message": message}
    if file is not None:
        item["file"] = str(file)
    if line is not None:
        item["line"] = line
    if code:
        item["code"] = code
    return item


def limit_problems(problems):
    """Drop duplicates, put errors first and cap the list so output stays short."""
    unique, seen = [], set()
    for item in problems:
        key = json.dumps(item, sort_keys=True)
        if key not in seen:
            seen.add(key)
            unique.append(item)
    unique.sort(key=lambda p: p["severity"] != "error")
    return unique[:MAX_PROBLEMS], max(0, len(unique) - MAX_PROBLEMS)


def read_json(path: Path):
    try:
        # utf-8-sig: Unreal writes some of its JSON files with a byte order mark.
        return json.loads(path.read_text(encoding="utf-8-sig"))
    except OSError as e:
        raise ReuseError(f"cannot read {path}: {e.strerror}") from e
    except ValueError as e:
        raise ReuseError(f"{path} is not valid JSON: {e}") from e


def write_text(path: Path, text: str):
    """Write atomically, so another agent never reads a half-written file."""
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temp = tempfile.mkstemp(dir=path.parent, prefix=path.name, suffix=".tmp")
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        os.chmod(temp, 0o644)
        os.replace(temp, path)
    except BaseException:
        Path(temp).unlink(missing_ok=True)
        raise


def write_json(path: Path, data, indent="\t"):
    write_text(path, json.dumps(data, indent=indent, ensure_ascii=False) + "\n")


def source_files(root: Path):
    """Every file that belongs to a plugin, as sorted (posix relative path, path)."""
    found = []
    for folder, dirs, names in os.walk(root):
        dirs[:] = sorted(d for d in dirs if d not in GENERATED_DIRS)
        for name in names:
            path = Path(folder) / name
            rel = path.relative_to(root).as_posix()
            if rel not in RECORD_FILES:
                found.append((rel, path))
    return sorted(found)


def file_hash(path: Path) -> str:
    data = path.read_bytes()
    if path.suffix.lower() in TEXT_SUFFIXES:
        data = data.replace(b"\r\n", b"\n")  # same hash on Windows and Linux checkouts
    return hashlib.sha256(data).hexdigest()


def tree_hash(root: Path) -> str:
    digest = hashlib.sha256()
    for rel, path in source_files(root):
        digest.update(f"{rel}\0{file_hash(path)}\n".encode())
    return digest.hexdigest()


@contextlib.contextmanager
def cpu_slot():
    """Hold one of as many machine-wide slots as there are processors.

    Many agents compile at the same time; without this they would overload the machine.
    """
    if fcntl is None:
        yield
        return
    folder = Path(tempfile.gettempdir()) / f"reuse-cpu-slots-{os.getuid()}"
    folder.mkdir(mode=0o700, exist_ok=True)
    while True:
        for i in range(os.cpu_count() or 1):
            with open(folder / str(i), "w") as slot:
                try:
                    fcntl.flock(slot, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except OSError:
                    continue
                yield
                return
        time.sleep(0.05)


def run_tool(command, **options):
    """Run a compiler or a test program in a processor slot, capturing its output."""
    with cpu_slot():
        return subprocess.run([str(c) for c in command], capture_output=True, text=True,
                              errors="replace", **options)


PLUGIN_NAME = re.compile(r"[A-Z][A-Za-z0-9]{2,39}")


class Repo:
    """The layout of this repository (tests point it at a temporary copy)."""

    def __init__(self, root: Path = REPO):
        self.root = Path(root)
        self.plugins_dir = self.root / "Plugins"
        self.host = self.root / "Host" / "ReuseHost.uproject"
        self.templates = self.root / "tools" / "templates"

    def plugin_names(self):
        if not self.plugins_dir.is_dir():
            return []
        return sorted(p.name for p in self.plugins_dir.iterdir()
                      if p.is_dir() and (p / f"{p.name}.uplugin").is_file())

    def plugin(self, name: str) -> Path:
        if name not in self.plugin_names():
            known = ", ".join(self.plugin_names()) or "none yet"
            raise ReuseError(f"no plugin named {name!r}", f"plugins here: {known}")
        return self.plugins_dir / name

    def show(self, path) -> str:
        try:
            return Path(path).resolve().relative_to(self.root.resolve()).as_posix()
        except ValueError:
            return str(path)


def verification(plugin_dir: Path) -> dict:
    """Whether the plugin's current source passed its tests in a real engine."""
    record_path = plugin_dir / "verified.json"
    if not record_path.is_file():
        return {"state": "unverified"}
    record = read_json(record_path)
    state = "verified" if record.get("source_hash") == tree_hash(plugin_dir) else "stale"
    return {"state": state, "engine": record.get("engine"), "tests": record.get("tests")}


def enable_plugin(uproject: Path, name: str) -> bool:
    """Enable a plugin in a .uproject. Returns whether the file changed."""
    raw = uproject.read_bytes()
    data = read_json(uproject)
    entries = data.setdefault("Plugins", [])
    for entry in entries:
        if entry.get("Name") == name:
            if entry.get("Enabled") is True:
                return False
            entry["Enabled"] = True
            break
    else:
        entries.append({"Name": name, "Enabled": True})
    match = re.search(rb"\n([ \t]+)\S", raw)
    write_json(uproject, data, indent=match.group(1).decode() if match else "\t")
    return True
