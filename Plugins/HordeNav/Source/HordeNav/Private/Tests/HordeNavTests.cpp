#include "AIController.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HordeNavAgentComponent.h"
#include "HordeNavDoorComponent.h"
#include "HordeNavLinkComponent.h"
#include "HordeNavSubsystem.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
constexpr float Frame = 1.f / 30;

/** A solid floor at height 0 in an empty world, and one zombie on it. The walkable surface is up to the test. */
struct FHordeNavTestWorld
{
	FHordeNavTestWorld()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		Horde = World->GetSubsystem<UHordeNavSubsystem>();

		UBoxComponent* Floor = AddRoot<UBoxComponent>(FVector(0, 0, -50));
		Floor->SetBoxExtent(FVector(3000, 3000, 50));
		Floor->SetCollisionProfileName(TEXT("BlockAll"));
	}

	~FHordeNavTestWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	/** An actor that consists of one component. Play begins for it when Begin is called. */
	template <class T>
	T* AddRoot(const FVector& Location)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		T* Component = NewObject<T>(Actor);
		Actor->SetRootComponent(Component);
		Component->RegisterComponent();
		Component->SetWorldLocation(Location);
		return Component;
	}

	void AddZombie(const FVector& Feet, bool bServer = true)
	{
		Zombie = World->SpawnActor<ACharacter>(Feet + FVector(0, 0, 90), FRotator::ZeroRotator);
		World->SpawnActor<AAIController>()->Possess(Zombie);
		Agent = NewObject<UHordeNavAgentComponent>(Zombie);
		Agent->RegisterComponent();
		if (!bServer)
		{
			Zombie->SetRole(ROLE_SimulatedProxy);
		}
		Zombie->DispatchBeginPlay();
	}

	/** Runs the world until the condition holds. False when it never does. */
	bool Until(float Seconds, TFunctionRef<bool()> Condition)
	{
		for (float Time = 0; Time < Seconds; Time += Frame)
		{
			World->Tick(LEVELTICK_All, Frame);
			if (Condition())
			{
				return true;
			}
		}
		return false;
	}

	static TArray<FVector> Square(double X0, double X1, double HalfWidth)
	{
		return {FVector(X0, -HalfWidth, 0), FVector(X1, -HalfWidth, 0), FVector(X1, HalfWidth, 0), FVector(X0, HalfWidth, 0)};
	}

	UWorld* World = nullptr;
	UHordeNavSubsystem* Horde = nullptr;
	ACharacter* Zombie = nullptr;
	UHordeNavAgentComponent* Agent = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavChaseTest, "Reuse.HordeNav.CharacterWalksToItsTarget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavChaseTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 1000, 500)}, {}, 35);
	AActor* Target = Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner();
	Test.Horde->AddTarget(Target);
	Test.AddZombie(FVector(-800, 0, 0));

	TestTrue(TEXT("the component replicates"), Test.Agent->GetIsReplicated());
	TestEqual(TEXT("it joined"), Test.Horde->GetStats().Agents, 1);
	TestTrue(TEXT("it gets there"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	TestTrue(TEXT("and stands next to its target"), FVector::Dist2D(Test.Zombie->GetActorLocation(), Target->GetActorLocation()) < 140);
	TestTrue(TEXT("which it knows"), Test.Agent->GetTarget() == Target);
	TestEqual(TEXT("the target knows its pursuers"), Test.Horde->GetPursuerCount(Target), 1);

	Test.Horde->SetTargetEnabled(Target, false);
	TestTrue(TEXT("a disabled target is left alone"), Test.Until(2, [&] { return Test.Agent->GetState() == EHordeNavState::Idle; }));
	Test.Agent->SetInHorde(false);
	TestEqual(TEXT("it left"), Test.Horde->GetStats().Agents, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavDoorTest, "Reuse.HordeNav.DoorClosesAndOpensTheWay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavDoorTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 0, 100), Test.Square(0, 1000, 100)}, {{1}, {0}}, 35);
	Test.Horde->AddTarget(Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner());
	UHordeNavDoorComponent* Door = Test.AddRoot<UHordeNavDoorComponent>(FVector(0, 0, 110));
	Door->SetBoxExtent(FVector(10, 150, 110));
	Door->SetOpen(false);
	Door->GetOwner()->DispatchBeginPlay();
	Test.AddZombie(FVector(-800, 0, 0));

	TestTrue(TEXT("the door is in the way"), Door->IsConnected());
	TestTrue(TEXT("there is no route"), Test.Until(2, [&] { return Test.Agent->GetState() == EHordeNavState::NoRoute; }));
	Door->SetOpen(true);
	TestTrue(TEXT("until it opens"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavLinkTest, "Reuse.HordeNav.VaultCarriesTheCharacterAcross",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavLinkTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, -60, 200), Test.Square(60, 1000, 200)}, {}, 35);
	Test.Horde->AddTarget(Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner());
	UHordeNavLinkComponent* Link = Test.AddRoot<UHordeNavLinkComponent>(FVector(-80, 0, 0));
	Link->Kind = EHordeNavCrossing::Vault;
	Link->End = FVector(160, 0, 0);
	Link->Seconds = 0.5f;
	Link->GetOwner()->DispatchBeginPlay();
	Test.AddZombie(FVector(-800, 0, 0));

	TestTrue(TEXT("both ends are on the surface"), Link->IsConnected());
	TestTrue(TEXT("the crossing begins"), Test.Until(10, [&] { return Test.Agent->GetCrossing().bActive; }));
	TestTrue(TEXT("it says which link"), Test.Agent->GetCrossing().Link == Link && Test.Agent->GetCrossing().Kind == EHordeNavCrossing::Vault);
	TestTrue(TEXT("the character does not walk meanwhile"), Test.Zombie->GetCharacterMovement()->MovementMode == MOVE_None);
	TestTrue(TEXT("the crossing ends"), Test.Until(1, [&] { return !Test.Agent->GetCrossing().bActive; }));
	TestTrue(TEXT("on the other side"), Test.Zombie->GetActorLocation().X > 0);
	TestTrue(TEXT("where it walks again"), Test.Zombie->GetCharacterMovement()->MovementMode == MOVE_Walking);
	TestTrue(TEXT("to its target"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavClientTest, "Reuse.HordeNav.ClientsDoNotSteer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavClientTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 1000, 500)}, {}, 35);
	Test.AddZombie(FVector::ZeroVector, false);
	Test.Agent->SetInHorde(true);
	TestEqual(TEXT("a client's copy does not join"), Test.Horde->GetStats().Agents, 0);
	TestFalse(TEXT("nor choose targets"), Test.Agent->ChaseOnly(Test.Zombie));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
