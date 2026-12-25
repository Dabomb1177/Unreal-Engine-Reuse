"""List plugins, create new ones and copy them into other Unreal projects."""
from __future__ import annotations

import os
import shutil
import tempfile
from pathlib import Path

from .build import resolve_project
from .common import (FAILED, OK, PLUGIN_NAME, ReuseError, enable_plugin, file_hash, read_json,
                     source_files, tree_hash, verification, write_json, write_text)

INSTALL_RECORD = ".reuse-install.json"


def list_plugins(repo):
    items = []
    for name in repo.plugin_names():
        folder = repo.plugin(name)
        manifest = read_json(folder / "reuse.json")
        items.append({"name": name, "summary": manifest.get("summary"),
                      "multiplayer": manifest.get("multiplayer"), "tags": manifest.get("tags", []),
                      "requires": manifest.get("requires", []), "readme": repo.show(folder / "README.md"),
                      "verification": verification(folder)})
    return OK, {"ok": True, "summary": f"{len(items)} plugins", "plugins": items}


def new_plugin(repo, name: str, summary: str):
    if not PLUGIN_NAME.fullmatch(name):
        raise ReuseError(f"{name!r} is not a usable plugin name",
                         "use PascalCase, 3 to 40 letters or digits, for example SaveGames")
    target = repo.plugins_dir / name
    if any(p.name.lower() == name.lower() for p in repo.plugins_dir.glob("*")):
        raise ReuseError(f"{repo.show(target)} already exists")
    if not summary.strip() or any(c in summary for c in '"\\\n'):
        raise ReuseError("--summary must be one line without quotes or backslashes")
    tokens = {"__NAME__": name, "__UPPER__": name.upper(), "__LOWER__": name.lower(),
              "__SUMMARY__": summary.strip()}

    def fill(text):
        for token, value in tokens.items():
            text = text.replace(token, value)
        return text

    template = repo.templates / "plugin"
    created = []
    for rel, path in source_files(template):
        out = target / fill(rel).removesuffix(".tmpl")
        write_text(out, fill(path.read_text(encoding="utf-8")))
        created.append(repo.show(out))
    enable_plugin(repo.host, name)
    return OK, {"ok": True, "summary": f"created {repo.show(target)}", "files": created,
                "next": f"replace the example, fill in the TODOs, then run: python reuse.py check {name}"}


def with_requirements(repo, name, seen=None):
    """The plugin and everything it requires, dependencies first."""
    seen = {} if seen is None else seen
    if name not in seen:
        seen[name] = None
        for needed in read_json(repo.plugin(name) / "reuse.json").get("requires", []):
            with_requirements(repo, needed, seen)
        seen[name] = seen.pop(name)
    return list(seen)


def local_changes(installed: Path):
    """Files edited, added or deleted since this tool installed the plugin."""
    record = installed / INSTALL_RECORD
    if not record.is_file():
        return None
    before = read_json(record).get("files", {})
    now = {rel: file_hash(path) for rel, path in source_files(installed)}
    return sorted(rel for rel in before.keys() | now.keys() if before.get(rel) != now.get(rel))


def install(repo, name: str, to: str, allow_unverified=False, overwrite=False):
    uproject = resolve_project(repo, to)
    if uproject == repo.host.resolve():
        raise ReuseError("the host project already loads every plugin from Plugins/")
    names = with_requirements(repo, name)

    # Look at everything first, so a refusal never leaves a half-finished install.
    refused, to_copy, current = [], [], []
    for item in names:
        source, target = repo.plugin(item), uproject.parent / "Plugins" / item
        state = verification(source)["state"]
        if state != "verified" and not allow_unverified:
            refused.append(f"{item} is {state}: its current source has not passed its tests in Unreal "
                           "(run test, or pass --allow-unverified)")
        if target.exists():
            changes = local_changes(target)
            if changes is None and not overwrite:
                refused.append(f"{target} exists and was not installed by this tool "
                               "(--overwrite replaces it)")
            elif changes and not overwrite:
                refused.append(f"{target} has local changes that would be lost: "
                               f"{', '.join(changes[:10])} (--overwrite replaces them)")
            elif changes == [] and tree_hash(target) == tree_hash(source):
                current.append(item)
                continue
        to_copy.append(item)
    if refused:
        return FAILED, {"ok": False, "summary": "nothing was installed", "reasons": refused}

    for item in to_copy:
        copy_plugin(repo.plugin(item), uproject.parent / "Plugins" / item)
    enabled = [item for item in names if enable_plugin(uproject, item)]
    result = {"ok": True, "summary": f"{name} is installed in {uproject.stem}", "copied": to_copy,
              "already_current": current, "enabled": enabled,
              "next": f"read {uproject.parent / 'Plugins' / name / 'README.md'}, then rebuild the project"}
    unverified = [n for n in names if verification(repo.plugin(n))["state"] != "verified"]
    if unverified:
        result["unverified"] = unverified
    return OK, result


def copy_plugin(source: Path, target: Path):
    """Build the new copy beside the target, then swap it in."""
    target.parent.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix=f".{target.name}-", dir=target.parent))
    try:
        fresh, old = staging / "new", staging / "old"
        files = {}
        for rel, path in source_files(source):
            out = fresh / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, out)
            files[rel] = file_hash(path)
        write_json(fresh / INSTALL_RECORD, {"plugin": source.name, "source_hash": tree_hash(source),
                                            "files": files})
        if target.exists():
            os.replace(target, old)
        try:
            os.replace(fresh, target)
        except OSError:
            if old.exists():
                os.replace(old, target)
            raise
    finally:
        shutil.rmtree(staging, ignore_errors=True)
