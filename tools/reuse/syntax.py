"""Compile the Unreal layer of a plugin against hand-written stand-ins for engine headers.

This catches typos, mismatched declarations, wrong argument types and missing includes. The
stand-ins were written from knowledge of the API, not from Epic's source, so a pass does not
mean the plugin compiles in Unreal. Only `test` can show that.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from .build import parse_build_log, tail
from .check import balanced, line_of, macro_uses, strip_comments
from .common import FAILED, OK, ReuseError, limit_problems, problem

CLASS = re.compile(r"\b(class|struct)\s+(?:[A-Z0-9_]+_API\s+)?(\w+)\s*(?:final\s*)?(?::\s*public\s+([\w:<>]+)[^;{]*)?\{")
DECLARATION = re.compile(r"\s*(?:virtual\s+)?(?:static\s+)?(?P<ret>[\w:<>,\s*&]+?[\s*&])(?P<name>\w+)\s*\(")


def _expand_functions(text: str, clean: str) -> str:
    """Declare what Unreal Header Tool would generate for RPCs and native events."""
    inserts = []
    for args, _, after in macro_uses(clean, "UFUNCTION", 0, len(clean)):
        rpc = re.search(r"\b(Server|Client|NetMulticast)\b", args)
        native = "BlueprintNativeEvent" in args
        if not (rpc or native):
            continue
        m = DECLARATION.match(clean, after)
        if not m:
            continue
        close = balanced(clean, m.end() - 1)
        end = clean.find(";", close)
        params, const = text[m.end():close - 1], " const" if "const" in clean[close:end] else ""
        ret, name = m.group("ret").strip(), m.group("name")
        extra = f" virtual {ret} {name}_Implementation({params}){const};"
        if "WithValidation" in args:
            extra += f" virtual bool {name}_Validate({params});"
        if native:
            sep = ", " if params.strip() else ""
            obj = "const UObject*" if const else "UObject*"
            extra += f" static {ret} Execute_{name}({obj} O{sep}{params});"
        inserts.append((end + 1, extra))
    for at, extra in sorted(inserts, reverse=True):
        text = text[:at] + extra + text[at:]
    return text


def _expand_bodies(text: str) -> str:
    """Give every reflected class what GENERATED_BODY() would, without moving any line."""
    clean, inserts = strip_comments(text), []
    for m in CLASS.finditer(clean):
        body = re.compile(r"\s*GENERATED_(?:U(?:CLASS|STRUCT|INTERFACE)_)?BODY\(\)").match(clean, m.end())
        if not body:
            continue
        kind, name, base = m.groups()
        parent = f"using Super = {base}; " if base else ""
        if kind == "struct":
            code = f" {parent}static UScriptStruct* StaticStruct();"
        else:
            code = f" public: {parent}using ThisClass = {name}; using UClassType = {name}; " \
                   f"static UClass* StaticClass(); private:"
        inserts.append((body.end(), code))
    for at, code in reversed(inserts):
        text = text[:at] + code + text[at:]
    return text


def _stub_header(stubs: Path, plugin: str) -> str:
    """The stand-ins, plus members this plugin adds to them in extra/<Plugin>.members.

    Each line there is `Class: declarations`, because C++ cannot reopen a class.
    """
    text = (stubs / "UEStub.h").read_text(encoding="utf-8")
    added = stubs / "extra" / f"{plugin}.members"
    if added.is_file():
        for number, raw in enumerate(added.read_text(encoding="utf-8").splitlines(), 1):
            line = raw.split("//")[0].strip()
            if not line:
                continue
            name, _, members = line.partition(":")
            m = re.search(rf"\b(?:class|struct)\s+{re.escape(name.strip())}\b[^;{{(]*\{{", text)
            if not m or not members.strip():
                raise ReuseError(f"{added.name}:{number}: no stand-in class {name.strip()!r}, or no members",
                                 "write `Class: declarations;`, or declare a new class in the .h file")
            text = text[:m.end()] + f" public: {members.strip()}" + text[m.end():]
    return text


def _known(repo, plugin: str):
    """Engine headers the stand-ins cover, and which header each engine type needs."""
    headers, owner = set(), {}
    stubs = repo.root / "tools" / "ue_stubs"
    for listing in (stubs / "headers.txt", stubs / "extra" / f"{plugin}.txt"):
        if listing.is_file():
            for raw in listing.read_text(encoding="utf-8").splitlines():
                parts = raw.split("#")[0].split()
                if parts:
                    headers.add(parts[0])
                    owner.update(dict.fromkeys(parts[1:], parts[0]))
    return headers, owner


def check_modules(repo, folder: Path, includes_of):
    """A header from a module that Build.cs does not list fails to compile or link."""
    owners = []
    for raw in (repo.root / "tools/ue_stubs/modules.txt").read_text(encoding="utf-8").splitlines():
        module, *headers = raw.split("#")[0].split() or [None]
        owners += [(header, module) for header in headers]
    problems, reported = [], set()
    for path, includes in includes_of.items():
        module_dir = folder / "Source" / path.relative_to(folder / "Source").parts[0]
        rules = module_dir / f"{module_dir.name}.Build.cs"
        listed = set(re.findall(r'"(\w+)"', rules.read_text(encoding="utf-8-sig"))) if rules.is_file() else set()
        for header in includes:
            for prefix, needed in owners:
                matches = header.startswith(prefix) if prefix.endswith("/") else header == prefix
                if matches and needed not in listed and (rules, needed) not in reported:
                    reported.add((rules, needed))
                    problems.append(problem(f"includes {header} but {rules.name} does not list {needed}",
                                            file=repo.show(path), code="UE003"))
    return problems


def syntax_plugin(repo, name: str):
    folder = repo.plugin(name)
    known, owner = _known(repo, name)
    stubs = repo.root / "tools" / "ue_stubs"
    problems, includes_of, texts = [], {}, {}
    files = sorted([*folder.glob("Source/**/*.h"), *folder.glob("Source/**/*.cpp")])
    own = {}
    for path in files:
        parts = path.relative_to(folder / "Source").parts
        if len(parts) > 2 and parts[1] in ("Public", "Private"):
            own["/".join(parts[2:])] = path
    with tempfile.TemporaryDirectory(prefix=f"syntax-{name}-") as temp:
        temp = Path(temp)
        engine = temp / "engine"
        for path in files:
            text = path.read_text(encoding="utf-8-sig")
            texts[path] = strip_comments(text)
            found = re.findall(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"', text, re.M)
            includes_of[path] = found
            for header in found:
                if header in own or (path.parent / header).is_file() or header.endswith(".generated.h"):
                    continue
                if header not in known:
                    at = line_of(text, text.index(f'"{header}"'))
                    problems.append(problem(
                        f"unknown engine header {header}; if you are sure it exists, add it to "
                        f"tools/ue_stubs/extra/{name}.txt", file=repo.show(path), line=at, code="UE001"))
            if path.suffix == ".h":
                text = _expand_functions(text, strip_comments(text))
                text = _expand_bodies(text)
            text = re.sub(r'(#[ \t]*include[ \t]+"[^"]+\.generated\.h")', r"// \1", text)
            out = temp / path.relative_to(folder)
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text(text, encoding="utf-8")
        for header in known:
            out = engine / header
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text('#pragma once\n#include "UEStub.h"\n', encoding="utf-8")
        (engine / "UEStub.h").write_text(_stub_header(stubs, name), encoding="utf-8")
        extra = stubs / "extra" / f"{name}.h"
        prelude = temp / "prelude.h"
        prelude.write_text('#include "UEStub.h"\n' + (f'#include "{extra}"\n' if extra.is_file() else ""))

        problems += check_modules(repo, folder, includes_of)

        # Unreal only sees the types a file includes, so a missing include breaks the real build.
        def reachable(path, seen):
            for header in includes_of.get(path, ()):
                target = own.get(header) or (path.parent / header)
                if target in includes_of and target not in seen:
                    seen.add(target)
                    reachable(target, seen)
            return seen

        for path in files:
            if path.suffix != ".cpp":
                continue
            group = {path, *reachable(path, set())}
            have = {h for p in group for h in includes_of[p]}
            for symbol, header in owner.items():
                if header not in have:
                    m = re.search(rf"\b{symbol}\b(?!\s*;)", texts[path])
                    if m:
                        problems.append(problem(f'uses {symbol} without #include "{header}"',
                                                file=repo.show(path), line=line_of(texts[path], m.start()),
                                                code="UE002"))

        module_dirs = [p for p in (temp / "Source").glob("*/*") if p.name in ("Public", "Private")]
        exports = [f"-D{p.parent.name.upper()}_API=" for p in module_dirs]
        command = ["clang++", "-std=c++20", *sorted(set(exports)), "-fno-exceptions", "-fno-rtti", "-Wall",
                   "-Wshadow", "-Wno-unused-value", "-Wno-unused-private-field", "-Wno-undefined-inline",
                   "-Wno-undefined-internal", "-Wno-unused-variable", "-Wno-unused-function",
                   "-Wno-undefined-var-template", "-ferror-limit=30",
                   f"-I{engine}", *[f"-I{d}" for d in module_dirs], "-include", str(prelude)]
        # Parse the stand-ins once instead of once per file.
        compiled = subprocess.run([*command[:-2], "-x", "c++-header", str(prelude), "-o", f"{prelude}.pch"],
                                  capture_output=True, text=True, errors="replace")
        if compiled.returncode == 0:
            command[-2:] = ["-include-pch", f"{prelude}.pch"]

        def compile_one(path):
            # No processor slot: this takes about a second and should not queue behind long tests.
            return subprocess.run([*command, "-fsyntax-only", str(path)],
                                  capture_output=True, text=True, errors="replace").stderr

        def find_shadows(path):
            return subprocess.run(
                ["g++", "-std=c++20", "-fsyntax-only", "-fno-exceptions", "-fno-rtti", "-Wshadow",
                 *sorted(set(exports)), f"-I{engine}", *[f"-I{d}" for d in module_dirs],
                 "-include", str(prelude), str(path)], capture_output=True, text=True, errors="replace").stderr

        sources = [p for p in files if p.suffix == ".cpp"]
        with ThreadPoolExecutor(2) as pool:
            # Unreal also compiles a module's files as one, where names in separate files can collide.
            units = [temp / p.relative_to(folder) for p in sources]
            for module in sorted({p.parts[len(temp.parts) + 1] for p in units}):
                unity = temp / f"Unity_{module}.cpp"
                unity.write_text("".join(f'#include "{p}"\n' for p in units
                                         if p.parts[len(temp.parts) + 1] == module))
                units.append(unity)
            output = "".join(pool.map(compile_one, units))
            # Unreal on Windows rejects a local that hides a member, inherited ones included. Only g++ tells.
            shadows = "".join(pool.map(find_shadows, units[len(sources):]))
        output += "".join(line + "\n" for line in shadows.splitlines()
                          if line.endswith("[-Wshadow]") or " error: " in line)
        for item in parse_build_log(output):
            item["file"] = item["file"].replace(str(temp), repo.show(folder))
            problems.append(item)
        if output.strip() and not problems:
            problems += [problem(line) for line in tail(output)]
    shown, omitted = limit_problems(problems)
    result = {"plugin": name, "ok": not problems, "files": len(sources),
              "summary": f"{len(problems)} problems"}
    if shown:
        result["problems"] = shown
    if omitted:
        result["problems_omitted"] = omitted
    return result


def syntax(repo, plugins=()):
    for compiler in ("clang++", "g++"):
        if not shutil.which(compiler):
            raise ReuseError(f"this needs {compiler}", "run it on Linux with clang and gcc")
    names = list(dict.fromkeys(plugins)) or repo.plugin_names()
    with ThreadPoolExecutor(4) as pool:
        results = list(pool.map(lambda name: syntax_plugin(repo, name), names))
    bad = [r["plugin"] for r in results if not r["ok"]]
    return (FAILED if bad else OK), {
        "ok": not bad, "summary": f"{len(bad)} of {len(results)} plugins have problems" if bad else
        f"{len(results)} plugins match the stand-in headers",
        "note": "stand-ins are hand-written; only `test` proves a plugin compiles in Unreal",
        "plugins": results}
