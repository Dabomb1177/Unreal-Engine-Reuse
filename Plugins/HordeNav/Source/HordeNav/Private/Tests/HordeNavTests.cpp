#include "HordeNavComponent.h"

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

UHordeNavComponent* AddComponent(UWorld* World)
{
	AActor* Actor = World->SpawnActor<AActor>();
	UHordeNavComponent* Component = NewObject<UHordeNavComponent>(Actor);
	Component->RegisterComponent();
	return Component;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavServerSetsValueTest, "Reuse.HordeNav.ServerSetsValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavServerSetsValueTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UHordeNavComponent* Component = AddComponent(Test.World);

	TestTrue(TEXT("the component replicates"), Component->GetIsReplicated());
	TestTrue(TEXT("the server may set the value"), Component->SetValue(5));
	TestEqual(TEXT("the value changed"), Component->GetValue(), 5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavClientCannotSetValueTest, "Reuse.HordeNav.ClientCannotSetValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavClientCannotSetValueTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UHordeNavComponent* Component = AddComponent(Test.World);
	Component->GetOwner()->SetRole(ROLE_SimulatedProxy);

	TestFalse(TEXT("a client may not set the value"), Component->SetValue(5));
	TestEqual(TEXT("the value did not change"), Component->GetValue(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
