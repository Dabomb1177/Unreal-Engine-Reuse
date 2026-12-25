#include "ArenaEconomyComponent.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
/** An empty game world that lasts for one test. */
struct FScopedTestWorld
{
	FScopedTestWorld()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
	}

	~FScopedTestWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	UWorld* World = nullptr;
};

UArenaEconomyComponent* AddComponent(UWorld* World)
{
	AActor* Actor = World->SpawnActor<AActor>();
	UArenaEconomyComponent* Component = NewObject<UArenaEconomyComponent>(Actor);
	Component->RegisterComponent();
	return Component;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyServerSetsValueTest, "Reuse.ArenaEconomy.ServerSetsValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyServerSetsValueTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UArenaEconomyComponent* Component = AddComponent(Test.World);

	TestTrue(TEXT("the component replicates"), Component->GetIsReplicated());
	TestTrue(TEXT("the server may set the value"), Component->SetValue(5));
	TestEqual(TEXT("the value changed"), Component->GetValue(), 5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyClientCannotSetValueTest, "Reuse.ArenaEconomy.ClientCannotSetValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyClientCannotSetValueTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UArenaEconomyComponent* Component = AddComponent(Test.World);
	Component->GetOwner()->SetRole(ROLE_SimulatedProxy);

	TestFalse(TEXT("a client may not set the value"), Component->SetValue(5));
	TestEqual(TEXT("the value did not change"), Component->GetValue(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
