#include "AIController.h"
#include "Components/SkeletalMeshComponent.h"
#include "CrowdBudgetComponent.h"
#include "CrowdBudgetSubsystem.h"
#include "CrowdBudgetTestRescuer.h"
#include "Engine/Engine.h"
#include "Engine/EngineBaseTypes.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/FloatingPawnMovement.h"
#include "GameFramework/WorldSettings.h"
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
		if (!World->HasBegunPlay())
		{
			// Without a game mode nobody else starts the actors.
			for (TActorIterator<AWorldSettings> It(World); It; ++It)
			{
				It->NotifyBeginPlay();
			}
		}
	}

	~FScopedTestWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	void Tick(int32 Frames)
	{
		for (int32 Frame = 0; Frame < Frames; ++Frame)
		{
			World->Tick(LEVELTICK_All, 1 / 60.f);
			++GFrameCounter;
		}
	}

	UWorld* World = nullptr;
};

UCrowdBudgetComponent* AddBudget(AActor* Actor)
{
	UCrowdBudgetComponent* Budget = NewObject<UCrowdBudgetComponent>(Actor);
	Budget->RegisterComponent();
	return Budget;
}

/** Flies along X at 100 cm per second for as long as its movement component ticks. */
struct FFlyer
{
	explicit FFlyer(FScopedTestWorld& Test)
	{
		Pawn = Test.World->SpawnActor<ADefaultPawn>();
		Pawn->SpawnDefaultController();
		Movement = Cast<UFloatingPawnMovement>(Pawn->GetMovementComponent());
		Movement->Deceleration = 0;
		Movement->Velocity = FVector(100, 0, 0);
		Rescuer = NewObject<UCrowdBudgetTestRescuer>(Pawn);
		Rescuer->RegisterComponent();
		Budget = AddBudget(Pawn);
	}

	double X() const { return Pawn->GetActorLocation().X; }

	ADefaultPawn* Pawn = nullptr;
	UFloatingPawnMovement* Movement = nullptr;
	UCrowdBudgetTestRescuer* Rescuer = nullptr;
	UCrowdBudgetComponent* Budget = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdBudgetSlowMovementTest, "Reuse.CrowdBudget.SlowMovementLosesNoTime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCrowdBudgetSlowMovementTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	const FFlyer Flyer(Test);
	TestTrue(TEXT("the lowest movement level exists"), Flyer.Budget->SetChannelOverride(ECrowdBudgetChannel::Movement, 2));
	int32 Moves = 0;
	for (int32 Frame = 0; Frame < 60; ++Frame)
	{
		const double Before = Flyer.X();
		Test.Tick(1);
		Moves += Flyer.X() != Before;
	}
	TestTrue(TEXT("one second at ten updates per second"), Moves >= 7 && Moves <= 13);
	TestTrue(TEXT("each step covers the whole time since the last"), Flyer.X() > 85 && Flyer.X() < 100.1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdBudgetGivesTicksBackTest, "Reuse.CrowdBudget.GivesTicksBack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCrowdBudgetGivesTicksBackTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	const FFlyer Flyer(Test);
	const AController* Controller = Flyer.Pawn->GetController();
	const UCrowdBudgetSubsystem* Subsystem = Test.World->GetSubsystem<UCrowdBudgetSubsystem>();
	if (!TestNotNull(TEXT("there is an AI controller"), Controller) || !TestNotNull(TEXT("there is a subsystem"), Subsystem))
	{
		return false;
	}
	const float MovementBefore = Flyer.Movement->PrimaryComponentTick.TickInterval;
	const float ControllerBefore = Controller->PrimaryActorTick.TickInterval;
	Flyer.Budget->SetChannelOverride(ECrowdBudgetChannel::Movement, 2);
	Flyer.Budget->SetChannelOverride(ECrowdBudgetChannel::AI, 3);
	Test.Tick(10);
	TestTrue(TEXT("the movement is slowed down"), Flyer.Movement->PrimaryComponentTick.TickInterval > 0.05f);
	TestTrue(TEXT("the controller is slowed down"), Controller->PrimaryActorTick.TickInterval > 0.05f);

	Flyer.Movement->SetComponentTickEnabled(false);
	const double Stopped = Flyer.X();
	Test.Tick(20);
	TestEqual(TEXT("a tick that the game turned off stays off"), Flyer.X(), Stopped, 0.001);
	Flyer.Movement->SetComponentTickEnabled(true);
	Test.Tick(1);

	Flyer.Budget->SetManaged(false);
	TestEqual(TEXT("the interval of the movement is as before"), Flyer.Movement->PrimaryComponentTick.TickInterval, MovementBefore);
	TestEqual(TEXT("the interval of the controller is as before"), Controller->PrimaryActorTick.TickInterval, ControllerBefore);
	Test.Tick(10); // in case the engine still finishes the last wait
	const double Released = Flyer.X();
	Test.Tick(6);
	TestEqual(TEXT("moves in every frame"), Flyer.X(), Released + 10, 0.1);

	Flyer.Budget->SetManaged(true);
	Test.Tick(1);
	TestEqual(TEXT("managed again"), Subsystem->GetNumCharacters(), 1);
	Flyer.Pawn->Destroy();
	Test.Tick(2);
	TestEqual(TEXT("a destroyed character is forgotten"), Subsystem->GetNumCharacters(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdBudgetCriticalTest, "Reuse.CrowdBudget.CriticalBeatsOverride",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCrowdBudgetCriticalTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	const FFlyer Flyer(Test);
	Flyer.Budget->SetChannelOverride(ECrowdBudgetChannel::Movement, 2);
	Test.Tick(2);
	TestEqual(TEXT("the override is used"), Flyer.Budget->GetChannelLevel(ECrowdBudgetChannel::Movement), 2);
	Flyer.Budget->bGameplayCritical = true;
	Test.Tick(1);
	TestEqual(TEXT("critical characters move in every frame"), Flyer.Budget->GetChannelLevel(ECrowdBudgetChannel::Movement), 0);
	int32 Moves = 0;
	for (int32 Frame = 0; Frame < 20; ++Frame)
	{
		const double Before = Flyer.X();
		Test.Tick(1);
		Moves += Flyer.X() != Before;
	}
	TestTrue(TEXT("and really do"), Moves >= 14); // in case the engine still finishes a wait of 0.1 s
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdBudgetRescueTest, "Reuse.CrowdBudget.WhoeverIsBeingFreedMovesInEveryFrame",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCrowdBudgetRescueTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	const FFlyer Flyer(Test);
	Flyer.Budget->SetChannelOverride(ECrowdBudgetChannel::Movement, 2);
	Test.Tick(2);
	TestEqual(TEXT("the override is used"), Flyer.Budget->GetChannelLevel(ECrowdBudgetChannel::Movement), 2);
	Flyer.Rescuer->bRecovering = true;
	Test.Tick(1);
	TestEqual(TEXT("it moves in every frame while it is being freed"), Flyer.Budget->GetChannelLevel(ECrowdBudgetChannel::Movement), 0);
	Flyer.Rescuer->DestroyComponent();
	Test.Tick(300);
	TestEqual(TEXT("and no longer than that"), Flyer.Budget->GetChannelLevel(ECrowdBudgetChannel::Movement), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdBudgetShadowTest, "Reuse.CrowdBudget.ShadowComesBack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCrowdBudgetShadowTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	ACharacter* Character = Test.World->SpawnActor<ACharacter>();
	const USkeletalMeshComponent* Mesh = Character->GetMesh();
	UCrowdBudgetComponent* Budget = AddBudget(Character);
	const bool bShadow = Mesh->CastShadow != 0;
	const int32 ForcedLod = Mesh->GetForcedLOD();
	Budget->SetChannelOverride(ECrowdBudgetChannel::Cosmetic, 1);
	Test.Tick(2);
	TestFalse(TEXT("level 1 has no shadow"), Mesh->CastShadow != 0);
	Budget->SetManaged(false);
	TestEqual(TEXT("the shadow is as before"), Mesh->CastShadow != 0, bShadow);
	TestEqual(TEXT("the level of detail is as before"), Mesh->GetForcedLOD(), ForcedLod);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
