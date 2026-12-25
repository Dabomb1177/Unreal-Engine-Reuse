"""Command line. Every command prints one JSON object and uses the exit codes in common.py."""
from __future__ import annotations

import argparse
import json
import sys

from .build import build, resolve_project
from .check import check
from .common import OK, UNUSABLE, Repo, ReuseError
from .coretest import core_test
from .engine import find_engine
from .plugins import install, list_plugins, new_plugin
from .syntax import syntax
from .testrun import test


def doctor(repo, project=None, engine=None):
    uproject = resolve_project(repo, project)
    found = find_engine(uproject, engine)
    missing = [str(p) for p in (found.build_script, found.editor) if not p.is_file()]
    if missing:
        raise ReuseError(f"the engine at {found.root} is missing {', '.join(missing)}",
                         "repair the installation, or build the editor if this is a source build")
    return OK, {"ok": True, "summary": f"Unreal Engine {found.version} is ready",
                "engine": str(found.root), "found_by": found.found_by, "project": str(uproject)}


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise ReuseError(message, f"run: {self.prog} --help")


def parser():
    p = Parser(prog="reuse.py", description="Tools for the reusable Unreal plugins. "
               "Output is JSON. Exit codes: 0 ok, 1 failed, 2 could not run.")
    sub = p.add_subparsers(dest="command", required=True)

    def engine_args(c):
        c.add_argument("--project", help=".uproject file or folder (default: the host project)")
        c.add_argument("--engine", help="folder that contains 'Engine' (default: UE_ROOT, then the "
                                        "project's own engine)")
        return c

    c = engine_args(sub.add_parser("doctor", help="find the engine a project uses"))
    c.set_defaults(run=lambda r, a: doctor(r, a.project, a.engine))

    c = sub.add_parser("list", help="show every plugin and whether it is verified")
    c.set_defaults(run=lambda r, a: list_plugins(r))

    c = sub.add_parser("new-plugin", help="create a plugin from the template")
    c.add_argument("name")
    c.add_argument("--summary", required=True, help="one line: what it gives a game")
    c.set_defaults(run=lambda r, a: new_plugin(r, a.name, a.summary))

    c = sub.add_parser("check", help="static checks; needs no engine")
    c.add_argument("plugins", nargs="*")
    c.set_defaults(run=lambda r, a: check(r, a.plugins))

    c = sub.add_parser("core-test", help="compile and test the engine-free cores; needs no engine")
    c.add_argument("plugins", nargs="*")
    c.add_argument("--timeout", type=int, default=300, help="seconds for each test program")
    c.set_defaults(run=lambda r, a: core_test(r, a.plugins, a.timeout))

    c = sub.add_parser("syntax", help="check the Unreal layer against stand-in headers; needs no engine")
    c.add_argument("plugins", nargs="*")
    c.set_defaults(run=lambda r, a: syntax(r, a.plugins))

    c = engine_args(sub.add_parser("build", help="compile a project's editor target"))
    c.add_argument("--target", help="default: <Project>Editor")
    c.add_argument("--timeout", type=int, default=7200, help="seconds")
    c.set_defaults(run=lambda r, a: build(r, a.project, a.engine, a.target, a.timeout))

    c = engine_args(sub.add_parser("test", help="build, then run automation tests"))
    c.add_argument("plugins", nargs="*", help="default: every plugin")
    c.add_argument("--filter", help="Unreal test filter for a game's own tests")
    c.add_argument("--no-build", action="store_true", help="skip building; records nothing as verified")
    c.add_argument("--rendering", action="store_true", help="render offscreen (needs a GPU)")
    c.add_argument("--timeout", type=int, default=1800, help="seconds for the test run")
    c.set_defaults(run=lambda r, a: test(r, a.plugins, a.filter, a.project, a.engine, a.no_build,
                                         a.rendering, a.timeout))

    c = sub.add_parser("install", help="copy a plugin and what it requires into a game")
    c.add_argument("plugin")
    c.add_argument("--to", required=True, help="the game's .uproject file or folder")
    c.add_argument("--allow-unverified", action="store_true")
    c.add_argument("--overwrite", action="store_true", help="discard local changes in the game's copy")
    c.set_defaults(run=lambda r, a: install(r, a.plugin, a.to, a.allow_unverified, a.overwrite))
    return p


def main(argv=None, repo=None) -> int:
    try:
        args = parser().parse_args(argv)
        code, result = args.run(repo or Repo(), args)
    except ReuseError as e:
        code, result = UNUSABLE, {"ok": False, "summary": str(e)}
        if e.fix:
            result["fix"] = e.fix
    sys.stdout.reconfigure(encoding="utf-8") if hasattr(sys.stdout, "reconfigure") else None
    print(json.dumps(result, indent=2, ensure_ascii=False))
    return code
