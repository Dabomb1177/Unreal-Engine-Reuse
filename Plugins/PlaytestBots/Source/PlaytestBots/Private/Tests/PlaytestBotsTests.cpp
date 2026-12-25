#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PlaytestBotController.h"
#include "PlaytestGameAdapter.h"
#include "PlaytestSenses.h"
#include "PlaytestSubsystem.h"
#include "PlaytestTestCharacter.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
constexpr float Frame = 1.f / 30;

/** A standalone game in an empty level, without a local player. Frames are run by hand. */
struct FPlaytestTestGame
{
	FPlaytestTestGame()
	{
		Game = NewObject<UGameInstance>(GEngine);
		Game->AddToRoot();
		Game->InitializeStandalone();
		World = Game->GetWorld();
		World->SetGameMode(FURL());
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		World->GetAuthGameMode()->DefaultPawnClass = ACharacter::StaticClass();
		Playtest = Game->GetSubsystem<UPlaytestSubsystem>();
	}

	~FPlaytestTestGame()
	{
		Game->Shutdown();
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
		Game->RemoveFromRoot();
	}

	void AddBox(const FVector& Low, const FVector& High)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
		Actor->SetRootComponent(Box);
		Box->SetBoxExtent((High - Low) / 2.);
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Box->RegisterComponent();
		Box->SetWorldLocation((Low + High) / 2.);
	}

	void RunFrames(int32 Count)
	{
		for (int32 Index = 0; Index < Count; ++Index)
		{
			World->Tick(LEVELTICK_All, Frame);
			Playtest->Tick(Frame);
		}
	}

	UGameInstance* Game = nullptr;
	UWorld* World = nullptr;
	UPlaytestSubsystem* Playtest = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlaytestWholeRunTest, "Reuse.PlaytestBots.FindsAndReplaysAFallFromTheLevel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FPlaytestWholeRunTest::RunTest(const FString& Parameters)
{
	FPlaytestTestGame Test;
	// A roof terrace with a parapet along three sides. The fourth is open.
	Test.AddBox(FVector(-600., -600., -100.), FVector(600., 600., 0.));
	Test.AddBox(FVector(-600., -640., 0.), FVector(600., -600., 300.));
	Test.AddBox(FVector(-600., 600., 0.), FVector(600., 640., 300.));
	Test.AddBox(FVector(-640., -640., 0.), FVector(-600., 640., 300.));
	Test.World->SpawnActor<APlayerStart>(FVector(-200., 0., 100.), FRotator::ZeroRotator);

	FPlaytestOptions Options;
	Options.Parse(TEXT("PlaytestBots=2 PlaytestMinutes=1 PlaytestSeed=5 PlaytestBuild=test"));
	Options.Folder = FPaths::ProjectSavedDir() / TEXT("PlaytestBotsAutomationTest");
	IFileManager::Get().DeleteDirectory(*Options.Folder, false, true);
	TestTrue(TEXT("it starts"), Test.Playtest->StartRun(Options));
	TestFalse(TEXT("only once"), Test.Playtest->StartRun(Options));

	Test.RunFrames(60);
	TestTrue(TEXT("the bots found a body"), Test.Playtest->GetPhase() == EPlaytestPhase::Playing);
	const TArray<APawn*> Pawns = Test.Playtest->GetBotPawns();
	TestEqual(TEXT("one for each"), Pawns.Num(), 2);
	TArray<FVector> Before;
	for (APawn* Pawn : Pawns)
	{
		TestTrue(TEXT("enemies take it for a person"), Pawn->IsPlayerControlled());
		Before.Add(Pawn->GetActorLocation());
	}
	APawn* First = UGameplayStatics::GetPlayerPawn(Test.World, 0);
	TestTrue(TEXT("and whoever asks for the first player gets a bot"), First && Pawns.Contains(First));
	Test.RunFrames(90);
	for (int32 Index = 0; Index < Pawns.Num(); ++Index)
	{
		TestTrue(TEXT("movement input moves the pawn"), IsValid(Pawns[Index]) && FVector::Dist2D(Before[Index], Pawns[Index]->GetActorLocation()) > 50.);
	}

	int32 Problems = 0;
	bool bReplayed = false;
	for (int32 Second = 0; Second < 720 && Test.Playtest->GetPhase() != EPlaytestPhase::Idle; ++Second)
	{
		Test.RunFrames(30);
		Problems = FMath::Max(Problems, Test.Playtest->GetProblemCount());
		bReplayed |= Test.Playtest->GetPhase() == EPlaytestPhase::Replaying;
	}
	TestTrue(TEXT("the run ended"), Test.Playtest->GetPhase() == EPlaytestPhase::Idle);
	TestTrue(TEXT("the open side was found"), Problems > 0);
	TestTrue(TEXT("its recording was replayed"), bReplayed);
	TestEqual(TEXT("the bots are gone"), Test.Playtest->GetBotPawns().Num(), 0);

	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(Options.Folder / TEXT("*.md")), true, false);
	TestEqual(TEXT("there is one report"), Files.Num(), 1);
	FString Report;
	TestTrue(TEXT("which can be read"), Files.Num() == 1 && FFileHelper::LoadFileToString(Report, *(Options.Folder / Files[0])));
	TestTrue(TEXT("and names the problem"), Report.Contains(TEXT("FellOutOfWorld")));
	TestTrue(TEXT("and what was not judged"), Report.Contains(TEXT("no-enemies")) && Report.Contains(TEXT("no-health")));
	FString Result;
	TestTrue(TEXT("there is a result"), FFileHelper::LoadFileToString(Result, *(Options.Folder / TEXT("Result.json"))));
	TestTrue(TEXT("that says problems"), Result.Contains(TEXT("\"outcome\": \"problems\"")));
	IFileManager::Get().DeleteDirectory(*Options.Folder, false, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlaytestSensesTest, "Reuse.PlaytestBots.FeelsWallsStepsRailingsAndEdges",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FPlaytestSensesTest::RunTest(const FString& Parameters)
{
	FPlaytestTestGame Test;
	Test.AddBox(FVector(-60., -300., -100.), FVector(460., 300., 0.));
	Test.AddBox(FVector(100., -50., 0.), FVector(140., 50., 300.)); // A wall ahead.
	Test.AddBox(FVector(-50., 70., 0.), FVector(50., 150., 30.));   // A step to the right.
	Test.AddBox(FVector(-50., -58., 0.), FVector(50., -52., 70.));  // A railing to the left.
	const ACharacter* Pawn = Test.World->SpawnActor<ACharacter>(FVector(0., 0., 90.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("the pawn"), Pawn))
	{
		return false;
	}
	Test.RunFrames(3);

	const PlaytestBots::FFeeler Feeler(*Pawn);
	const reuse::playtestbots::Probe Wall = Feeler.Feel(0), Step = Feeler.Feel(2), Edge = Feeler.Feel(4), Railing = Feeler.Feel(6);
	TestTrue(TEXT("the wall blocks walking and jumping"), Wall.bBlocked && Wall.bBlockedAbove);
	TestTrue(TEXT("a step does not"), !Step.bBlocked && Step.bFloor);
	TestEqual(TEXT("and lifts the feet"), Step.FloorZ, 30., 5.);
	TestTrue(TEXT("there is nothing beyond the edge"), !Edge.bBlocked && !Edge.bFloor);
	TestTrue(TEXT("a railing can only be jumped over"), Railing.bBlocked && !Railing.bBlockedAbove && Railing.bFloor);
	TestEqual(TEXT("onto the floor behind it"), Railing.FloorZ, 0., 5.);
	TestTrue(TEXT("the pawn has a floor below"), Feeler.HasFloorBelow());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlaytestNamesTest, "Reuse.PlaytestBots.FindsValuesAndButtonsByName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FPlaytestNamesTest::RunTest(const FString& Parameters)
{
	FPlaytestTestGame Test;
	APlaytestTestCharacter* Pawn = Test.World->SpawnActor<APlaytestTestCharacter>(FVector(0., 0., 90.), FRotator::ZeroRotator);
	UPlaytestGameAdapter* Adapter = NewObject<UPlaytestGameAdapter>(Test.Playtest);

	FPlaytestPlayer State = Adapter->DescribePlayer(Pawn);
	TestEqual(TEXT("health as a share of its maximum"), State.Health, 0.25f);
	TestEqual(TEXT("ammunition without a maximum counts from the most seen"), State.Ammo, 1.f);
	TestTrue(TEXT("alive"), State.bAlive && !State.bDown);
	Pawn->Ammo = 15;
	Pawn->bIsDowned = true;
	State = Adapter->DescribePlayer(Pawn);
	TestEqual(TEXT("half of it is left"), State.Ammo, 0.5f);
	TestTrue(TEXT("down"), !State.bAlive && State.bDown);
	Pawn->bIsDowned = false;
	Pawn->Health = 0.f;
	State = Adapter->DescribePlayer(Pawn);
	TestTrue(TEXT("dead"), !State.bAlive && !State.bDown);

	FPlaytestValue Charge, Speed, Missing, Loose, Attribute, Getter, Unsafe;
	Charge.SetNames({TEXT("Nothing"), TEXT("Stats.Charge")});
	Speed.SetNames({TEXT("MaxWalkSpeed")});
	Missing.SetNames({TEXT("Stats"), TEXT("Stats.Nothing"), TEXT("Tags")});
	TestEqual(TEXT("a dot reaches into a struct"), Charge.Read(Pawn).Get(0.), 7.);
	TestTrue(TEXT("components count"), Speed.Read(Pawn).Get(0.) > 0.);
	TestFalse(TEXT("only numbers and flags do"), Missing.Read(Pawn).IsSet());
	Loose.SetNames({TEXT("Is Downed")});
	Attribute.SetNames({TEXT("Mana")});
	Getter.SetNames({TEXT("Shield")});
	Unsafe.SetNames({TEXT("Armour")});
	TestTrue(TEXT("spelling does not matter"), Loose.Read(Pawn).IsSet());
	TestEqual(TEXT("an attribute stands for its current value"), Attribute.Read(Pawn).Get(0.), 60.);
	TestEqual(TEXT("a function that returns the value will do"), Getter.Read(Pawn).Get(0.), 12.);
	TestTrue(TEXT("one that may change something will not"), !Unsafe.Read(Pawn).IsSet() && Pawn->Interactions == 0);

	Adapter->PressButton(Pawn, EPlaytestButton::Fire, true);
	Adapter->PressButton(Pawn, EPlaytestButton::Fire, false);
	Adapter->ReleaseButton(Pawn, EPlaytestButton::Fire);
	TestEqual(TEXT("a button with a release is pressed once"), Pawn->FirePresses, 1);
	TestEqual(TEXT("and released once"), Pawn->FireReleases, 1);
	Adapter->PressButton(Pawn, EPlaytestButton::Interact, true);
	Adapter->PressButton(Pawn, EPlaytestButton::Interact, false);
	TestEqual(TEXT("one without is repeated"), Pawn->Interactions, 2);
	Adapter->PressButton(Pawn, EPlaytestButton::Reload, true);
	TestEqual(TEXT("functions with parameters are left alone"), Pawn->Interactions, 2);

	APlaytestBotController* Bot = Test.World->SpawnActor<APlaytestBotController>();
	Bot->Possess(Pawn);
	Adapter->Look(Pawn, FRotator(0., 90., 0.));
	Test.RunFrames(2);
	TestEqual(TEXT("the pawn faces where the bot looks"), Pawn->GetActorRotation().Yaw, 90., 1.);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
