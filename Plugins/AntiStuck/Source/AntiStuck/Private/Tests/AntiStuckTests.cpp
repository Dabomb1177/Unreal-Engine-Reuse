#include "AntiStuckComponent.h"

#include "AntiStuckSubsystem.h"
#include "AntiStuckTestMover.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
/** A floor, and a ledge that is too high for the step height of 45 cm of the character that walks against it. */
struct FLedgeWorld
{
	explicit FLedgeWorld(double Height = 60)
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		AddBox(FVector(0, 0, -50), FVector(2000, 2000, 50));
		AddBox(FVector(700, 0, 0.5 * Height), FVector(500, 1000, 0.5 * Height));

		Character = World->SpawnActor<ACharacter>(ACharacter::StaticClass(), FTransform(FVector(0, 0, 95)));
		Character->GetCharacterMovement()->bRunPhysicsWithNoController = true;
		Character->GetCharacterMovement()->MaxStepHeight = 45;
	}

	~FLedgeWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	void AddBox(const FVector& Center, const FVector& Extent)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
		Box->SetBoxExtent(Extent);
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Actor->SetRootComponent(Box);
		Box->RegisterComponent();
		Actor->SetActorLocation(Center);
	}

	UAntiStuckComponent* AddHelp()
	{
		UAntiStuckComponent* Component = NewObject<UAntiStuckComponent>(Character);
		Component->RegisterComponent();
		return Component;
	}

	template <class T>
	T* AddPart()
	{
		T* Component = NewObject<T>(Character);
		Component->RegisterComponent();
		return Component;
	}

	/** Walks towards the ledge for one frame. */
	void Step(const UAntiStuckTestMover* Mover = nullptr)
	{
		if (Mover)
		{
			Mover->Move();
		}
		else
		{
			Character->AddMovementInput(FVector(1, 0, 0));
		}
		++GFrameCounter; // Timers and the search budget count frames.
		World->Tick(LEVELTICK_All, 1.f / 60);
	}

	double FeetHeight() const
	{
		return Character->GetActorLocation().Z - Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	}

	UWorld* World = nullptr;
	ACharacter* Character = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAntiStuckLedgeTest, "Reuse.AntiStuck.HelpsOverALedge",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAntiStuckLedgeTest::RunTest(const FString& Parameters)
{
	FLedgeWorld Test;
	for (int32 I = 0; I < 180; ++I)
	{
		Test.Step();
	}
	TestTrue(TEXT("without help it stays in front of the ledge"), Test.FeetHeight() < 10);

	UAntiStuckComponent* Component = Test.AddHelp();
	for (int32 I = 0; I < 240 && Test.FeetHeight() < 55; ++I)
	{
		Test.Step();
	}
	TestTrue(TEXT("with help it gets onto the ledge"), Test.FeetHeight() >= 55);
	TestTrue(TEXT("it knew what was in the way"), Component->GetCause() == EAntiStuckCause::StepTooHigh);
	TestEqual(TEXT("the place is remembered"), Test.World->GetSubsystem<UAntiStuckSubsystem>()->GetNumPlaces(), 1);

	for (int32 I = 0; I < 60; ++I)
	{
		Test.Step();
	}
	TestFalse(TEXT("it lets go afterwards"), Component->IsRecovering());
	TestEqual(TEXT("the step height is the character's own again"), Test.Character->GetCharacterMovement()->MaxStepHeight, 45.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAntiStuckHopTest, "Reuse.AntiStuck.HopsWhenItBrakesInTheAir",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAntiStuckHopTest::RunTest(const FString& Parameters)
{
	FLedgeWorld Test(90);
	UCharacterMovementComponent* Movement = Test.Character->GetCharacterMovement();
	Movement->BrakingDecelerationFalling = 1500; // As in the third person template.
	Movement->GravityScale = 1.75f;
	UAntiStuckComponent* Component = Test.AddHelp();
	for (int32 I = 0; I < 600 && (Test.FeetHeight() < 85 || !Movement->IsMovingOnGround()); ++I)
	{
		Test.Step();
	}
	TestTrue(TEXT("it stands on the ledge"), Test.FeetHeight() >= 85 && Movement->IsMovingOnGround());
	TestTrue(TEXT("it hopped"), Component->GetAction() == EAntiStuckAction::Hop);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAntiStuckPauseTest, "Reuse.AntiStuck.PauseLetsGo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAntiStuckPauseTest::RunTest(const FString& Parameters)
{
	FLedgeWorld Test;
	UAntiStuckComponent* Component = Test.AddHelp();
	UCharacterMovementComponent* Movement = Test.Character->GetCharacterMovement();
	Movement->SetAvoidanceEnabled(true);
	for (int32 I = 0; I < 480 && Movement->MaxStepHeight < 46; ++I)
	{
		Test.Step();
	}
	TestTrue(TEXT("it raises the step height"), Movement->MaxStepHeight > 46);
	TestFalse(TEXT("avoidance does not turn it away meanwhile"), Movement->bUseRVOAvoidance);
	Component->SetPaused(true);
	TestFalse(TEXT("it no longer controls the character"), Component->IsRecovering());
	TestEqual(TEXT("the step height is the character's own again"), Movement->MaxStepHeight, 45.f);
	TestTrue(TEXT("avoidance is on again"), Movement->bUseRVOAvoidance);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAntiStuckMoverTest, "Reuse.AntiStuck.HelpsWhoeverIsMovedByAnotherComponent",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAntiStuckMoverTest::RunTest(const FString& Parameters)
{
	FLedgeWorld Test;
	UAntiStuckComponent* Component = Test.AddHelp();
	const UAntiStuckTestStranger* Stranger = Test.AddPart<UAntiStuckTestStranger>();
	UAntiStuckTestMover* Mover = Test.AddPart<UAntiStuckTestMover>(); // Later than the component that has to notice it.
	bool bLentWhileActing = true;
	for (int32 I = 0; I < 600 && Test.FeetHeight() < 55; ++I)
	{
		Test.Step(Mover);
		bLentWhileActing &= Mover->bLent == Component->IsRecovering();
	}
	TestTrue(TEXT("it gets onto the ledge"), Test.FeetHeight() >= 55);
	TestTrue(TEXT("the mover knows when it must not interfere"), bLentWhileActing && Mover->TimesTold >= 2);
	for (int32 I = 0; I < 60; ++I)
	{
		Test.Step(Mover);
	}
	TestFalse(TEXT("the mover has its character back"), Mover->bLent);
	TestEqual(TEXT("a function with other parameters is left alone"), Stranger->TimesTold, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAntiStuckMoverWaitsTest, "Reuse.AntiStuck.WaitsAndLetsGoWithTheMover",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAntiStuckMoverWaitsTest::RunTest(const FString& Parameters)
{
	FLedgeWorld Test;
	UAntiStuckTestMover* Mover = Test.AddPart<UAntiStuckTestMover>();
	UAntiStuckComponent* Component = Test.AddHelp();
	for (int32 I = 0; I < 120; ++I)
	{
		Test.Step(Mover);
	}
	Mover->bWaits = true;
	Mover->bLent = false;
	Component->SetPaused(true); // Forget what happened so far.
	Component->SetPaused(false);
	const int32 Told = Mover->TimesTold;
	for (int32 I = 0; I < 300; ++I)
	{
		Test.Step(Mover);
	}
	TestTrue(TEXT("whoever is to wait is not stuck"), Component->GetMotion() == EAntiStuckMotion::Standing);
	TestEqual(TEXT("nothing is taken from the mover"), Mover->TimesTold, Told);

	Mover->bWaits = false;
	for (int32 I = 0; I < 480 && !Mover->bLent; ++I)
	{
		Test.Step(Mover);
	}
	TestTrue(TEXT("it is being freed"), Mover->bLent);
	Component->DestroyComponent();
	TestFalse(TEXT("the mover gets it back when the help is removed"), Mover->bLent);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAntiStuckClientTest, "Reuse.AntiStuck.IdleOnClients",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAntiStuckClientTest::RunTest(const FString& Parameters)
{
	FLedgeWorld Test;
	Test.Character->SetRole(ROLE_SimulatedProxy);
	const UAntiStuckComponent* Component = Test.AddHelp();
	TestFalse(TEXT("it does not tick on a client"), Component->IsComponentTickEnabled());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAntiStuckReportTest, "Reuse.AntiStuck.WritesTheReport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAntiStuckReportTest::RunTest(const FString& Parameters)
{
	FLedgeWorld Test;
	UAntiStuckSubsystem* Shared = Test.World->GetSubsystem<UAntiStuckSubsystem>();
	if (!TestNotNull(TEXT("the subsystem exists"), Shared))
	{
		return false;
	}
	Shared->Places.Confirm({1, 2, 3}, {1, 0, 0}, reuse::antistuck::Cause::LowObstacle, 5);
	const FString File = Shared->WriteReport();
	FString Text;
	TestTrue(TEXT("the file can be read"), FFileHelper::LoadFileToString(Text, *File));
	TestTrue(TEXT("it contains the place"), Text.Contains(TEXT("\"location\": [1, 2, 3], \"cause\": \"LowObstacle\"")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
