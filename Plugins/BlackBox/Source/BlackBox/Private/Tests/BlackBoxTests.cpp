#include "BlackBox.h"

#include "BlackBoxClock.h"
#include "BlackBoxLibrary.h"
#include "BlackBoxSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && BLACKBOX_ENABLED

DEFINE_LOG_CATEGORY_STATIC(LogBlackBoxTest, Log, All);

namespace
{
/** A game with an empty world that lasts for one test. */
struct FScopedGame
{
	FScopedGame()
	{
		Game = NewObject<UGameInstance>(GEngine);
		Game->InitializeStandalone();
		World = Game->GetWorld();
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		BlackBox = Game->GetSubsystem<UBlackBoxSubsystem>();
	}

	~FScopedGame()
	{
		End();
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	void End()
	{
		if (BlackBox)
		{
			Game->Shutdown();
			BlackBox = nullptr;
		}
	}

	UGameInstance* Game = nullptr;
	UWorld* World = nullptr;
	UBlackBoxSubsystem* BlackBox = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBlackBoxAnswersTest, "Reuse.BlackBox.EventsAndDecisionsCanBeAskedFor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FBlackBoxAnswersTest::RunTest(const FString& Parameters)
{
	FScopedGame Test;
	if (!TestNotNull(TEXT("recording starts by itself"), Test.BlackBox))
	{
		return false;
	}
	APawn* Zombie = Test.World->SpawnActor<APawn>();
	APawn* Player = Test.World->SpawnActor<APawn>();
	const FBlackBox Box = FBlackBox::For(Zombie);
	Box.SetName(Zombie, TEXT("Runner"));
	const TArray<FBlackBoxOption> Options = {{TEXT("chase"), 0.4, {{"distance", -0.001}}}, {TEXT("wait"), 0.1, {{"distance", 0}}}};
	const int64 Decision = Box.Decision("choose_action", Zombie, {{"distance", 600.0}, {"target", Player}}, Options, 0);
	const int64 Stopped = Box.Event("stopped", Zombie, {{"reason", "blocked"}, {"tries", 3}, {"at", FVector(1, 2, 3)}, {"alone", true}}, Decision);
	TestTrue(TEXT("events have numbers"), Decision > 0 && Stopped > Decision);

	const FString Why = Test.BlackBox->Ask(TEXT("events stopped for \"Runner\" where tries = 3 and alone and reason = 'blocked'"));
	TestTrue(TEXT("the event is found by name and values: ") + Why, Why.Contains(TEXT("\"blocked\"")));
	const FString Explained = Test.BlackBox->Ask(TEXT("explain last choose_action"));
	TestTrue(TEXT("the weights give the flip point: ") + Explained, Explained.Contains(TEXT("recorded weights")));
	const FString Trace = UBlackBoxLibrary::AskBlackBox(Zombie, TEXT("trace last stopped"));
	TestTrue(TEXT("the cause is linked: ") + Trace, Trace.Contains(TEXT("choose_action")));

	const TObjectPtr<APawn> Held = Player;
	const AActor* Nobody = nullptr;
	const uint8 Small = 7;
	const uint64 Large = 1ull << 40;
	Box.Important("kinds", Zombie, {{"small", Small}, {"unsigned", 9u}, {"large", Large}, {"negative", int64(-5)}, {"half", 0.5f}, {"held", Held},
		{"nobody", Nobody}, {"tag", FName(TEXT("Red"))}, {"wide", TEXT("w")}, {"string", FString(TEXT("s"))}});
	const FString Kinds = Test.BlackBox->Ask(TEXT("count kinds where small = 7 and unsigned = 9 and large = 1099511627776 and negative = -5 and half = 0.5"
		" and held.kind = 'Pawn' and not has(nobody) and tag = 'Red' and wide = 'w' and string = 's'"));
	TestTrue(TEXT("every kind of value arrives: ") + Kinds, Kinds.Contains(TEXT("\"count\":1}")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBlackBoxWhyTest, "Reuse.BlackBox.WhyWorksWithoutAnyCode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FBlackBoxWhyTest::RunTest(const FString& Parameters)
{
	FScopedGame Test;
	if (!TestNotNull(TEXT("recording starts by itself"), Test.BlackBox))
	{
		return false;
	}
	AActor* Thing = Test.World->SpawnActor<APawn>();
	const FString Why = Test.BlackBox->Ask(FString::Printf(TEXT("why '%s'"), *Thing->GetName()));
	TestTrue(TEXT("it is known where it is: ") + Why, Why.Contains(TEXT("\"still_since\"")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBlackBoxBasicsTest, "Reuse.BlackBox.PawnsDamageAndErrorsAreRecorded",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FBlackBoxBasicsTest::RunTest(const FString& Parameters)
{
	FScopedGame Test;
	if (!TestNotNull(TEXT("recording starts by itself"), Test.BlackBox))
	{
		return false;
	}
	Test.BlackBox->Update(0);
	APawn* Pawn = Test.World->SpawnActor<APawn>();
	AActor* Barrel = Test.World->SpawnActor<AActor>(); // pawns take no damage without a game mode
	UBlackBoxLibrary::TrackActor(Barrel);
	{
		const FBlackBoxCause Scope(FBlackBox::For(Pawn).Important("trap", Pawn));
		UGameplayStatics::ApplyDamage(Barrel, 40, nullptr, Pawn, UDamageType::StaticClass());
	}
	AddExpectedError(TEXT("the recorder should hear this"));
	UE_LOG(LogBlackBoxTest, Error, TEXT("the recorder should hear this"));
	Pawn->Destroy();

	const auto Count = [&](const TCHAR* Events)
	{
		return Test.BlackBox->Ask(FString(TEXT("count ")) + Events).Contains(TEXT("\"count\":1}"));
	};
	TestTrue(TEXT("spawn"), Count(TEXT("spawn where not placed")));
	TestTrue(TEXT("damage"), Count(TEXT("damage where amount = 40 and has(cause) and by.kind = 'Pawn'")));
	TestTrue(TEXT("end"), Count(TEXT("end where reason = 'destroyed'")));
	TestTrue(TEXT("log"), Count(TEXT("log_error where text ~ \"should hear this\"")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBlackBoxFilesTest, "Reuse.BlackBox.FilesAreWritten",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FBlackBoxFilesTest::RunTest(const FString& Parameters)
{
	FScopedGame Test;
	if (!TestNotNull(TEXT("recording starts by itself"), Test.BlackBox))
	{
		return false;
	}
	Test.BlackBox->Update(0);
	const FString File = Test.BlackBox->GetRecordingPath() + TEXT(".main.0001.bbox");
	Test.End();
	TestTrue(TEXT("the file is complete when the game ends: ") + File, IFileManager::Get().FileSize(*File) > 100);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBlackBoxClockTest, "Reuse.BlackBox.ClientsHearTheServer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FBlackBoxClockTest::RunTest(const FString& Parameters)
{
	const ABlackBoxClock* Clock = GetDefault<ABlackBoxClock>();
	TestTrue(TEXT("replicates"), Clock->GetIsReplicated());
	TestTrue(TEXT("to everyone"), Clock->bAlwaysRelevant);
	TArray<FLifetimeProperty> Properties, Usual;
	Clock->GetLifetimeReplicatedProps(Properties);
	GetDefault<AInfo>()->GetLifetimeReplicatedProps(Usual);
	TestEqual(TEXT("with its reading and the numbers of actors"), Properties.Num() - Usual.Num(), 2);
	return true;
}

#endif
