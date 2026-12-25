"""Find an installed Unreal Engine and run its command-line programs."""
from __future__ import annotations

import configparser
import os
import signal
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

from .common import ReuseError, read_json

IS_WINDOWS = os.name == "nt"
PLATFORM = "Win64" if IS_WINDOWS else "Mac" if sys.platform == "darwin" else "Linux"


@dataclass
class Engine:
    root: Path
    found_by: str

    @property
    def version(self) -> str:
        v = read_json(self.root / "Engine/Build/Build.version")
        return f"{v['MajorVersion']}.{v['MinorVersion']}.{v['PatchVersion']}"

    @property
    def build_script(self) -> Path:
        batch = self.root / "Engine/Build/BatchFiles"
        return batch / "Build.bat" if IS_WINDOWS else batch / PLATFORM / "Build.sh"

    @property
    def editor(self) -> Path:
        name = "UnrealEditor-Cmd.exe" if IS_WINDOWS else "UnrealEditor-Cmd"
        return self.root / "Engine/Binaries" / PLATFORM / name


def _is_engine(root: Path) -> bool:
    return (root / "Engine/Build/Build.version").is_file()


def _launcher_installs():
    """Engines installed by the Epic Games Launcher, as (association, root)."""
    base = {
        "Win64": Path(os.environ.get("PROGRAMDATA", r"C:\ProgramData")) / "Epic",
        "Mac": Path.home() / "Library/Application Support/Epic",
    }.get(PLATFORM)
    listing = base / "UnrealEngineLauncher/LauncherInstalled.dat" if base else None
    if listing and listing.is_file():
        for item in read_json(listing).get("InstallationList", []):
            app = str(item.get("AppName", ""))
            if app.startswith("UE_"):
                yield app[3:], Path(item["InstallLocation"])


def _registered_builds():
    """Installed and source builds the engine registered itself, as (association, root)."""
    if IS_WINDOWS:
        import winreg
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                                r"SOFTWARE\EpicGames\Unreal Engine") as key:
                for i in range(winreg.QueryInfoKey(key)[0]):
                    name = winreg.EnumKey(key, i)
                    try:
                        with winreg.OpenKey(key, name) as sub:
                            yield name, Path(winreg.QueryValueEx(sub, "InstalledDirectory")[0])
                    except OSError:
                        continue
        except OSError:
            pass
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER,
                                r"Software\Epic Games\Unreal Engine\Builds") as key:
                for i in range(winreg.QueryInfoKey(key)[1]):
                    name, value, _ = winreg.EnumValue(key, i)
                    yield name, Path(value)
        except OSError:
            pass
        return
    config = {"Linux": Path.home() / ".config/Epic",
              "Mac": Path.home() / "Library/Application Support/Epic"}[PLATFORM]
    ini = config / "UnrealEngine/Install.ini"
    if ini.is_file():
        parser = configparser.ConfigParser(strict=False, interpolation=None)
        parser.optionxform = str
        try:
            parser.read(ini, encoding="utf-8-sig")
        except configparser.Error:
            return
        if parser.has_section("Installations"):
            for name, value in parser.items("Installations"):
                yield name, Path(value)


def find_engine(uproject: Path, explicit: str | None = None) -> Engine:
    """--engine, then UE_ROOT, then the engine the project is associated with."""
    for source, value in (("--engine", explicit), ("UE_ROOT", os.environ.get("UE_ROOT"))):
        if value:
            root = Path(value).expanduser().resolve()
            if not _is_engine(root):
                raise ReuseError(f"{source} is {root}, which is not an Unreal Engine folder",
                                 "point it at the folder that contains 'Engine'")
            return Engine(root, source)

    wanted = str(read_json(uproject).get("EngineAssociation", ""))
    installs = [(name, root) for name, root in [*_launcher_installs(), *_registered_builds()]
                if _is_engine(root)]
    for name, root in installs:
        if wanted and name.strip("{}").lower() == wanted.strip("{}").lower():
            return Engine(root, f"EngineAssociation {wanted}")
    others = ", ".join(sorted({name for name, _ in installs})) or "none"
    raise ReuseError(f"Unreal Engine {wanted or '(no EngineAssociation)'} not found; "
                     f"engines on this machine: {others}",
                     "install that version, or set UE_ROOT to the folder that contains 'Engine'")


def command_line(program: Path, args, windows: bool = IS_WINDOWS):
    """Build a command from plain strings, paths and (option, value) pairs.

    On Windows Unreal reads its raw command line and stops an unquoted value at the first
    space, so it needs -Option="C:/My Games/x". Python would quote the whole argument
    instead, hence the hand-built string. Elsewhere the engine re-quotes values itself.
    """
    plain, quoted = [str(program)], [f'"{program}"']
    for arg in args:
        option, value = arg if isinstance(arg, tuple) else (None, arg)
        if '"' in str(value):
            raise ReuseError(f"arguments cannot contain double quotes: {value}")
        prefix = f"{option}=" if option else ""
        plain.append(f"{prefix}{value}")
        quoted.append(str(value) if isinstance(arg, str) else f'{prefix}"{value}"')
    return " ".join(quoted) if windows else plain


def _stop_tree(process: subprocess.Popen):
    """Stop the process we started and its children, and nothing else."""
    if IS_WINDOWS:
        subprocess.run(["taskkill", "/PID", str(process.pid), "/T", "/F"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    else:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    process.wait()


def run(command, log: Path, timeout: float, cwd: Path) -> int | None:
    """Run to completion with all output in `log`. None means it hit the timeout."""
    log.parent.mkdir(parents=True, exist_ok=True)
    with open(log, "wb") as out:
        try:
            process = subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT,
                                       stdin=subprocess.DEVNULL, cwd=cwd,
                                       start_new_session=not IS_WINDOWS)
        except OSError as e:
            raise ReuseError(f"cannot start the engine program: {e}") from e
        try:
            return process.wait(timeout)
        except subprocess.TimeoutExpired:
            _stop_tree(process)
            return None
        except BaseException:
            _stop_tree(process)
            raise
