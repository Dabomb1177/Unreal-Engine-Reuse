import pytest

NAME = "Demo"


@pytest.fixture
def plugin(cmd, repo):
    """A freshly generated plugin with its TODOs filled in, which passes every check."""
    assert cmd("new-plugin", NAME, "--summary", "A demo plugin.")[0] == 0
    folder = repo.plugins_dir / NAME
    for name in ("reuse.json", "README.md"):
        path = folder / name
        path.write_text(path.read_text().replace("TODO", "Done"))
    return folder


def edit(path, old, new):
    text = path.read_text()
    assert old in text
    path.write_text(text.replace(old, new))


def codes(cmd):
    code, out = cmd("check", NAME)
    found = {p["code"] for p in out.get("problems", [])}
    assert code == (1 if found else 0)
    assert out["ok"] == (not found)
    return found


def test_generated_plugin_only_lacks_its_documentation(cmd):
    cmd("new-plugin", NAME, "--summary", "A demo plugin.")
    assert codes(cmd) == {"MAN002", "DOC001"}


def test_finished_plugin_is_clean(cmd, plugin):
    assert codes(cmd) == set()


HEADER = f"Source/{NAME}/Public/{NAME}Component.h"
SOURCE = f"Source/{NAME}/Private/{NAME}Component.cpp"


@pytest.mark.parametrize("file, old, new, expected", [
    (SOURCE, f"DOREPLIFETIME(U{NAME}Component, Value);", "", "REP001"),
    (SOURCE, f"DOREPLIFETIME(U{NAME}Component, Value);", f"// DOREPLIFETIME(U{NAME}Component, Value);", "REP001"),
    (HEADER, "UFUNCTION()\n\tvoid OnRep_Value", "void OnRep_Value", "REP002"),
    (SOURCE, "::GetLifetimeReplicatedProps(TArray", "::Other(TArray", "REP003"),
    (SOURCE, "Super::GetLifetimeReplicatedProps(OutLifetimeProps);", "", "REP004"),
    (HEADER, "#pragma once", "", "HDR001"),
    (HEADER, f'#include "{NAME}Component.generated.h"',
     f'#include "{NAME}Component.generated.h"\n#include "Engine/World.h"', "HDR002"),
    (f"Source/{NAME}/Private/Tests/{NAME}Tests.cpp", '"Reuse.Demo.', '"Other.Demo.', "TST001"),
    ("reuse.json", '"requires": []', '"requires": ["Missing"]', "MAN004"),
    ("reuse.json", f'"name": "{NAME}"', '"name": "Else"', "MAN003"),
    (f"{NAME}.uplugin", f'"Name": "{NAME}"', '"Name": "Gone"', "PLG003"),
])
def test_each_mistake_is_reported(cmd, plugin, file, old, new, expected):
    edit(plugin / file, old, new)
    assert expected in codes(cmd)


@pytest.mark.parametrize("declaration", [
    "TArray<FName> Items;", "TMap<int32, FName> Items;", "float Items[4];", "float Items = 1.f;",
    "FVector Items{1.0, 2.0, 3.0};", "TObjectPtr<AActor> Items;",
])
def test_replicated_property_forms(cmd, plugin, declaration):
    edit(plugin / HEADER, "\tint32 Value = 0;", f"\tint32 Value = 0;\n\n\tUPROPERTY(Replicated)\n\t{declaration}")
    _, out = cmd("check", NAME)
    assert [p["message"] for p in out["problems"]] == [
        "UDemoComponent::Items is Replicated but has no DOREPLIFETIME entry"]
    edit(plugin / SOURCE, f"DOREPLIFETIME(U{NAME}Component, Value);",
         f"DOREPLIFETIME(U{NAME}Component, Value);\n\tDOREPLIFETIME_CONDITION(U{NAME}Component, Items, COND_OwnerOnly);")
    assert codes(cmd) == set()


def test_plugin_missing_from_host_is_reported(cmd, plugin, repo):
    edit(repo.host, '"Enabled": true', '"Enabled": false')
    assert codes(cmd) == {"PLG005"}


def test_broken_descriptor_is_reported_not_crashed(cmd, plugin):
    (plugin / f"{NAME}.uplugin").write_text("{")
    assert codes(cmd) == {"PLG002"}


def test_unknown_plugin(cmd):
    code, out = cmd("check", "Nope")
    assert code == 2 and "Nope" in out["summary"]
