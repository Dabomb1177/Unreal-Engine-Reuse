"""core-test and syntax, on a generated plugin and on deliberate mistakes."""
import shutil

import pytest

pytestmark = pytest.mark.skipif(not (shutil.which("clang++") and shutil.which("g++")),
                                reason="needs clang++ and g++")

HEADER = "Source/Demo/Public/DemoComponent.h"
SOURCE = "Source/Demo/Private/DemoComponent.cpp"
CORE = "Source/Demo/Private/Core/DemoCore.cpp"
CORE_TESTS = "CoreTests/DemoCoreTests.cpp"


@pytest.fixture
def demo(cmd, repo):
    assert cmd("new-plugin", "Demo", "--summary", "A demo plugin.")[0] == 0
    return repo.plugins_dir / "Demo"


def edit(path, old, new):
    text = path.read_text()
    assert old in text
    path.write_text(text.replace(old, new))


def messages(result):
    return " | ".join(p["message"] for p in result["plugins"][0].get("problems", []))


def test_generated_plugin_passes(cmd, demo):
    code, out = cmd("core-test")
    assert code == 0, out
    assert out["plugins"][0]["optimized"]["passed"] == out["plugins"][0]["sanitized"]["passed"] == 2
    code, out = cmd("syntax")
    assert code == 0, out


@pytest.mark.parametrize("file, old, new, expected", [
    (CORE_TESTS, "EXPECT_EQ(Value.Get(), 10)", "EXPECT_EQ(Value.Get(), 11)", "Value.Get() is 10, expected 11"),
    (CORE, "Value = Clamped;", "Value = Clampd;", "Clampd"),
    (CORE, "Value = Clamped;", "Value = PI;", "IS_A_MACRO_IN_UNREAL"),
])
def test_core_mistakes_are_reported(cmd, demo, file, old, new, expected):
    edit(demo / file, old, new)
    code, out = cmd("core-test")
    assert code == 1 and expected in messages(out)


def test_sanitizers_catch_memory_errors(cmd, demo):
    edit(demo / CORE_TESTS, "TEST(StaysInRange)\n{",
         "TEST(StaysInRange)\n{\n\tstd::vector<int> V(3);\n\tvolatile int I = 3;\n\tV.data()[I] = 1;")
    code, out = cmd("core-test")
    assert code == 1 and "sanitized tests crashed" in out["plugins"][0]["summary"]


def test_hanging_core_test_is_stopped(cmd, demo):
    edit(demo / CORE_TESTS, "TEST(StaysInRange)\n{", "TEST(StaysInRange)\n{\n\tfor (volatile int I = 0;; I = I + 1) { }")
    code, out = cmd("core-test", "--timeout", "2")
    assert code == 1 and "stopped after 2 s" in out["plugins"][0]["summary"]
    assert out["plugins"][0]["log_tail"] == ["RUN StaysInRange"]


@pytest.mark.parametrize("file, old, new, expected", [
    (SOURCE, "Rules.Set(NewValue)", "Rules.Sett(NewValue)", "Sett"),
    (SOURCE, "::SetValue(int32 NewValue)", "::SetValue(float NewValue)", "does not match any declaration"),
    (SOURCE, '#include "GameFramework/Actor.h"\n', "", "uses AActor without"),
    (SOURCE, '#include "GameFramework/Actor.h"', '#include "GameFramework/Actr.h"', "unknown engine header"),
    (SOURCE, "OnRep_Value(OldValue); //", 'UE_LOG(LogTemp, Log, TEXT("%s"), GetName()); //', "pass *String"),
])
def test_unreal_layer_mistakes_are_reported(cmd, demo, file, old, new, expected):
    edit(demo / file, old, new)
    code, out = cmd("syntax")
    assert code == 1 and expected in messages(out)


def test_rpc_implementations_are_declared(cmd, demo):
    edit(demo / HEADER, "private:\n", "private:\n\tUFUNCTION(Server, Reliable, WithValidation)\n\tvoid ServerAsk(int32 Amount);\n\n")
    with open(demo / SOURCE, "a") as f:
        f.write("\nvoid UDemoComponent::ServerAsk_Implementation(int32 Amount) { SetValue(Amount); }\n"
                "bool UDemoComponent::ServerAsk_Validate(int32 Amount) { return Amount > 0; }\n")
    code, out = cmd("syntax")
    assert code == 0, out
    edit(demo / SOURCE, "ServerAsk_Implementation(int32 Amount)", "ServerAsk_Implementation(FString Amount)")
    assert cmd("syntax")[0] == 1


@pytest.mark.parametrize("line, expected", [
    ('#include "CoreMinimal.h"', "COR001"), ("// FVector in a comment is fine\nFVector* P;", "COR002"),
    ("int Roll() { return srand(1), 0; }", "COR003"),
])
def test_cores_stay_free_of_unreal(cmd, demo, line, expected):
    with open(demo / CORE, "a") as f:
        f.write("\n" + line + "\n")
    assert expected in {p["code"] for p in cmd("check")[1]["problems"]}


def test_missing_engine_members_can_be_declared(cmd, demo, repo):
    edit(demo / SOURCE, "OnRep_Value(OldValue); //", "GetOwner()->DoNewThing(3); //")
    assert "DoNewThing" in messages(cmd("syntax")[1])
    extra = repo.root / "tools/ue_stubs/extra/Demo.members"
    extra.write_text("AActor: void DoNewThing(int32);  // added in 5.9\n")
    assert cmd("syntax")[0] == 0
    extra.write_text("ANotThere: void DoNewThing(int32);\n")
    code, out = cmd("syntax")
    assert code == 2 and "ANotThere" in out["summary"]


def test_names_that_collide_in_a_unity_build_are_reported(cmd, demo):
    for file in ("One", "Two"):
        (demo / f"Source/Demo/Private/{file}.cpp").write_text(
            '#include "CoreMinimal.h"\nstatic int32 Limit() { return 1; }\nint32 Use' + file + "() { return Limit(); }\n")
    code, out = cmd("syntax")
    assert code == 1 and "redefinition of 'Limit'" in messages(out)


def test_unlisted_modules_are_reported(cmd, demo):
    edit(demo / SOURCE, '#include "GameFramework/Actor.h"', '#include "AIController.h"\n#include "GameFramework/Actor.h"')
    assert "does not list AIModule" in messages(cmd("syntax")[1])
    edit(demo / "Source/Demo/Demo.Build.cs", '"Engine"', '"Engine", "AIModule"')
    assert cmd("syntax")[0] == 0


def test_names_that_hide_a_nested_type_are_reported(cmd, demo):
    """Clang says nothing about these; only g++ does."""
    edit(demo / HEADER, "private:\n", "private:\n\tstruct FMark { int32 At = 0; };\n\n")
    edit(demo / SOURCE, "const AActor* Owner = GetOwner();", "const AActor* Owner = GetOwner(); int32 FMark = 0; (void)FMark;")
    assert "shadows a member of" in messages(cmd("syntax")[1])


def test_core_names_that_hide_a_nested_type_are_reported(cmd, demo):
    edit(demo / "Source/Demo/Public/Core/DemoCore.h", "private:\n", "private:\n\tstruct Mark { int At = 0; };\n")
    edit(demo / CORE, "const bool bChanged", "const int Mark = 0; (void)Mark; const bool bChanged")
    code, out = cmd("core-test")
    assert code == 1 and "shadows a member of" in messages(out)


def test_containers_of_local_structs(cmd, demo):
    line = "const AActor* Owner = GetOwner();"
    good = line + " struct FMark { int32 At = 0; }; TArray<FMark> Marks; Marks.Add({1}); TMap<int32, FMark> Known; Known.Add(1, Marks[0]);"
    edit(demo / SOURCE, line, good)
    assert cmd("syntax")[0] == 0
    edit(demo / SOURCE, good, good + ' Marks.Add(TEXT("x")); int32 First = Marks[0]; (void)First;')
    found = messages(cmd("syntax")[1])
    assert "no matching member function for call to 'Add'" in found and "FMark" in found


def test_mixed_integer_types_are_reported(cmd, demo):
    edit(demo / SOURCE, "OnRep_Value(OldValue); //", "FMath::Max(uint32(1), OldValue); //")
    assert "Max" in messages(cmd("syntax")[1])
