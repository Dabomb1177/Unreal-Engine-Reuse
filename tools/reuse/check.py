"""Static checks that need no engine: layout, manifests and common multiplayer mistakes."""
from __future__ import annotations

import re
from pathlib import Path

from .common import (FAILED, OK, PLUGIN_NAME, ReuseError, limit_problems, problem, read_json,
                     source_files)

MANIFEST_TEXT = ("name", "summary", "multiplayer")
PLACEHOLDER = "TODO"


def strip_comments(code: str) -> str:
    """Blank out comments and string contents, keeping every newline in place."""
    def blank(m):
        text = m.group(0)
        if text.startswith(("/*", "//")):
            return re.sub(r"[^\n]", " ", text)
        return '"' + " " * (len(text) - 2) + '"'
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', blank, code, flags=re.S)


def line_of(text: str, index: int) -> int:
    return text.count("\n", 0, index) + 1


def balanced(text: str, start: int, pair="()") -> int:
    """Index just past the bracket that closes the one at `start` (or the end of text)."""
    depth = 0
    for i in range(start, len(text)):
        depth += (text[i] == pair[0]) - (text[i] == pair[1])
        if depth == 0:
            return i + 1
    return len(text)


CLASS = re.compile(r"\bclass\s+(?:[A-Z0-9_]+_API\s+)?(\w+)\s*(?:final\s*)?(?::[^;{]*)?\{")


def class_bodies(text: str):
    for m in CLASS.finditer(text):
        yield m.group(1), m.end() - 1, balanced(text, m.end() - 1, "{}")


def macro_uses(text: str, macro: str, start: int, end: int):
    """Yield (arguments, index, index after the closing bracket) for MACRO(...)."""
    for m in re.compile(rf"\b{macro}\s*\(").finditer(text, start, end):
        close = balanced(text, m.end() - 1)
        yield text[m.end():close - 1], m.start(), close


def check_replication(headers, sources, show):
    """Replicated properties fail silently in Unreal when any of these steps is missing."""
    problems = []
    all_code = "\n".join(text for _, text in [*sources, *headers])
    for path, text in headers:
        for cls, start, end in class_bodies(text):
            replicated = []
            for args, at, after in macro_uses(text, "UPROPERTY", start, end):
                if not re.search(r"\bReplicated(Using)?\b", args):
                    continue
                name = re.search(r"(\w+)\s*(?:\[[^\]]*\]\s*)?(?:=[^;]*|\{[^;]*\})?;", text[after:end])
                if not name:
                    continue
                line = line_of(text, at)
                replicated.append((name.group(1), line))
                using = re.search(r"\bReplicatedUsing\s*=\s*(\w+)", args)
                if using and not any(re.match(rf"[^;{{]*\b{using.group(1)}\s*\(", text[close:end])
                                     for _, _, close in macro_uses(text, "UFUNCTION", start, end)):
                    problems.append(problem(
                        f"{cls}::{using.group(1)} handles replication but is not declared as a UFUNCTION()",
                        file=show(path), line=line, code="REP002"))
            if not replicated:
                continue
            body = re.search(rf"\b{cls}::GetLifetimeReplicatedProps\s*\([^)]*\)\s*const\s*\{{", all_code)
            if not body:
                problems.append(problem(f"{cls} has replicated properties but no GetLifetimeReplicatedProps",
                                        file=show(path), line=replicated[0][1], code="REP003"))
                continue
            code = all_code[body.end() - 1:balanced(all_code, body.end() - 1, "{}")]
            if "Super::GetLifetimeReplicatedProps" not in code:
                problems.append(problem(f"{cls}::GetLifetimeReplicatedProps does not call Super",
                                        file=show(path), line=replicated[0][1], code="REP004"))
            for name, line in replicated:
                if not re.search(rf"\bDOREPLIFETIME\w*\s*\(\s*\w+\s*,\s*{name}\b", code):
                    problems.append(problem(f"{cls}::{name} is Replicated but has no DOREPLIFETIME entry",
                                            file=show(path), line=line, code="REP001"))
    return problems


def check_header(path, text, show):
    problems = []
    if not re.search(r"^\s*#pragma once\b", text, re.M):
        problems.append(problem("header has no #pragma once", file=show(path), line=1, code="HDR001"))
    includes = list(re.finditer(r'^\s*#include\s+["<]([^">]+)[">]', text, re.M))
    generated = f"{path.stem}.generated.h"
    if re.search(r"^\s*(UCLASS|USTRUCT|UENUM|UINTERFACE)\s*\(", text, re.M):
        if not includes or includes[-1].group(1) != generated:
            line = line_of(text, includes[-1].start(1)) if includes else 1
            problems.append(problem(f'the last #include must be "{generated}"', file=show(path),
                                    line=line, code="HDR002"))
    return problems


ENGINE_NAME = re.compile(r"\b(UCLASS|USTRUCT|UENUM|UPROPERTY|UFUNCTION|UE_LOG|TArray|TMap|TSet|FString|FName|"
                         r"FVector|FMath|UObject|AActor|UWorld|CoreMinimal)\b")
NONDETERMINISTIC = re.compile(r"\b(std::rand|srand|random_device|uniform_\w+_distribution|"
                              r"normal_distribution|system_clock|steady_clock|high_resolution_clock)\b")


def check_core(folder: Path, show):
    """Cores must stay free of Unreal, so they can be compiled and tested without it."""
    problems, found = [], False
    for part in ("Public", "Private"):
        for path in sorted((folder / "Source").glob(f"*/{part}/Core/**/*")):
            if path.suffix not in (".h", ".cpp"):
                continue
            found = True
            raw = path.read_text(encoding="utf-8-sig", errors="replace")
            text = strip_comments(raw)
            for m in re.finditer(r'^\s*#include\s+"([^"]+)"', raw, re.M):
                if not m.group(1).startswith("Core/"):
                    problems.append(problem(f'core code includes "{m.group(1)}"; only <standard> headers and '
                                            '"Core/..." are allowed', file=show(path),
                                            line=line_of(raw, m.start(1)), code="COR001"))
            for pattern, why, code in ((ENGINE_NAME, "is an Unreal name", "COR002"),
                                       (NONDETERMINISTIC, "makes results differ between runs", "COR003")):
                m = pattern.search(text)
                if m:
                    problems.append(problem(f"core code uses {m.group(1)}, which {why}", file=show(path),
                                            line=line_of(text, m.start()), code=code))
    if found and not list((folder / "CoreTests").glob("*.cpp")):
        problems.append(problem("plugin has a core but no CoreTests/*.cpp", file=show(folder), code="COR004"))
    return problems


def check_plugin(repo, folder: Path):
    name, show = folder.name, repo.show
    problems = []
    if not PLUGIN_NAME.fullmatch(name):
        problems.append(problem("plugin names are PascalCase, 3 to 40 letters or digits",
                                file=show(folder), code="PLG001"))
    descriptor = folder / f"{name}.uplugin"
    try:
        uplugin = read_json(descriptor)
    except ReuseError as e:
        return [*problems, problem(str(e), file=show(descriptor), code="PLG002")]

    modules = [m.get("Name", "") for m in uplugin.get("Modules", [])]
    for module in modules:
        rules = folder / "Source" / module / f"{module}.Build.cs"
        if not rules.is_file():
            problems.append(problem(f"module {module} has no Build.cs", file=show(rules), code="PLG003"))
    for rules in sorted((folder / "Source").glob("*/*.Build.cs")):
        if rules.name[:-len(".Build.cs")] not in modules:
            problems.append(problem("module is not listed in the .uplugin", file=show(rules), code="PLG004"))

    manifest_path = folder / "reuse.json"
    try:
        manifest = read_json(manifest_path)
    except ReuseError as e:
        manifest = None
        problems.append(problem(str(e), file=show(manifest_path), code="MAN001"))
    if manifest is not None:
        for key in MANIFEST_TEXT:
            value = manifest.get(key)
            if not isinstance(value, str) or not value.strip() or PLACEHOLDER in value:
                problems.append(problem(f"reuse.json needs a real {key!r}", file=show(manifest_path),
                                        code="MAN002"))
        if manifest.get("name") not in (None, name):
            problems.append(problem(f"reuse.json 'name' must be {name}", file=show(manifest_path),
                                    code="MAN003"))
        enabled = {p.get("Name") for p in uplugin.get("Plugins", []) if p.get("Enabled")}
        for needed in manifest.get("requires", []):
            if needed not in repo.plugin_names():
                problems.append(problem(f"requires unknown plugin {needed}", file=show(manifest_path),
                                        code="MAN004"))
            elif needed not in enabled:
                problems.append(problem(f"requires {needed}, which the .uplugin does not enable",
                                        file=show(descriptor), code="MAN005"))

    readme = folder / "README.md"
    if not readme.is_file():
        problems.append(problem("plugin has no README.md", file=show(readme), code="DOC001"))
    elif PLACEHOLDER in readme.read_text(encoding="utf-8-sig", errors="replace"):
        problems.append(problem("README.md still has TODO placeholders", file=show(readme), code="DOC001"))

    headers, sources, has_test = [], [], False
    for _, path in source_files(folder):
        if path.suffix not in (".h", ".cpp"):
            continue
        raw = path.read_text(encoding="utf-8-sig", errors="replace")
        text = strip_comments(raw)
        (headers if path.suffix == ".h" else sources).append((path, text))
        if path.suffix == ".h":
            # Include paths are string literals, so this check needs the raw text.
            problems += check_header(path, raw, show)
        has_test |= "AUTOMATION_TEST" in text and f'"Reuse.{name}.' in raw
    problems += check_replication(headers, sources, show)
    problems += check_core(folder, show)
    if not has_test:
        problems.append(problem(f'no automation test named "Reuse.{name}.<Something>"',
                                file=show(folder), code="TST001"))

    if repo.host.is_file():
        on = {p.get("Name") for p in read_json(repo.host).get("Plugins", []) if p.get("Enabled")}
        if name not in on:
            problems.append(problem(f"{name} is not enabled in the host project, so it is never built",
                                    file=show(repo.host), code="PLG005"))
    return problems


def check(repo, plugins=()):
    if plugins:
        folders = [repo.plugin(name) for name in dict.fromkeys(plugins)]
    else:
        folders = [p for p in sorted(repo.plugins_dir.iterdir()) if p.is_dir()] \
            if repo.plugins_dir.is_dir() else []
    problems = [p for folder in folders for p in check_plugin(repo, folder)]
    shown, omitted = limit_problems(problems)
    result = {"ok": not problems, "checked": [f.name for f in folders],
              "summary": f"{len(problems)} problems in {len(folders)} plugins"}
    if shown:
        result["problems"] = shown
    if omitted:
        result["problems_omitted"] = omitted
    return (FAILED if problems else OK), result
