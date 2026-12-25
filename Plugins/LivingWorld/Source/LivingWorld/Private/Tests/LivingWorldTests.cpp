#include "LivingWorldTestListener.h"

#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "Kismet/GameplayStatics.h"
#include "LivingWorldRegionComponent.h"
#include "LivingWorldSettings.h"
#include "LivingWorldSetup.h"
#include "LivingWorldSubsystem.h"
#include "LivingWorldView.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
/** A running game with default settings, whatever the project has changed. */
struct FLivingWorldTestGame
{
	FLivingWorldTestGame()
	{
		ULivingWorldSettings* Settings = GetMutableDefault<ULivingWorldSettings>();
		SlotBefore = Settings->SaveSlot;
		SetupBefore = Settings->Setup;
		StartMsBefore = Settings->StartMsPerFrame;
		Settings->SaveSlot.Empty();
		Settings->Setup = TSoftObjectPtr<ULivingWorldSetup>();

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
		Living = ULivingWorldSubsystem::Get(World);
	}

	~FLivingWorldTestGame()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
		ULivingWorldSettings* Settings = GetMutableDefault<ULivingWorldSettings>();
		Settings->SaveSlot = SlotBefore;
		Settings->Setup = SetupBefore;
		Settings->StartMsPerFrame = StartMsBefore;
	}

	ULivingWorldRegionComponent* AddPlace(const TCHAR* Name, const FVector& Location)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		Actor->SetRootComponent(NewObject<USceneComponent>(Actor));
		Actor->SetActorLocation(Location);
		ULivingWorldRegionComponent* Place = NewObject<ULivingWorldRegionComponent>(Actor);
		Place->RegionName = Name;
		Place->RegisterComponent();
		return Place;
	}

	APlayerController* Join(const TCHAR* Key, const FVector& Location)
	{
		APlayerController* Player = World->SpawnActor<APlayerController>();
		if (!Player->PlayerState)
		{
			Player->PlayerState = World->SpawnActor<APlayerState>();
		}
		Player->Possess(World->SpawnActor<ACharacter>(Location, FRotator::ZeroRotator));
		Living->SetPlayerKey(Player, Key);
		return Player;
	}

	/** Frames of one second until all time that is owed has been simulated and everybody knows about it. */
	void Settle()
	{
		do
		{
			Living->Tick(1.f);
		} while (Living->GetDaysBehind() > 1.f);
		Living->Tick(100.f);
	}

	/** Two powers. The first has its capital in Harbour. */
	static ULivingWorldSetup* MakeSetup()
	{
		ULivingWorldSetup* Setup = NewObject<ULivingWorldSetup>();
		Setup->Seed = 11;
		Setup->MoreRegions = 10;
		Setup->HistoryDays = 0;
		Setup->Regions.SetNum(2);
		Setup->Regions[0].Name = TEXT("Harbour");
		Setup->Regions[0].People = 900;
		Setup->Regions[1].Name = TEXT("Mill");
		Setup->Regions[1].Position = FVector2D(400, 0);
		Setup->Factions.SetNum(2);
		Setup->Factions[0].Name = TEXT("The Wardens");
		Setup->Factions[0].Capital = TEXT("Harbour");
		Setup->Factions[1].Name = TEXT("The Crows");
		return Setup;
	}

	UWorld* World = nullptr;
	ULivingWorldSubsystem* Living = nullptr;
	FString SlotBefore;
	TSoftObjectPtr<ULivingWorldSetup> SetupBefore;
	float StartMsBefore = 0.f;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLivingWorldStartsTest, "Reuse.LivingWorld.OnePlaceStartsAWorld", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FLivingWorldStartsTest::RunTest(const FString& Parameters)
{
	FLivingWorldTestGame Game;
	Game.Living->Tick(0.1f);
	TestFalse(TEXT("a map without places has no world"), Game.Living->IsRunning());
	ULivingWorldTestListener* Listener = NewObject<ULivingWorldTestListener>(Game.World);
	Game.Living->OnWorldStarted.AddDynamic(Listener, &ULivingWorldTestListener::HandleWorldStarted);
	const ULivingWorldRegionComponent* Harbour = Game.AddPlace(TEXT("Harbour"), FVector(5000, 0, 0));
	GetMutableDefault<ULivingWorldSettings>()->StartMsPerFrame = 0.05f; // far too little for a past of 240 days
	Game.Living->Tick(0.1f);
	TestFalse(TEXT("nobody sees a world whose past is not complete"), Game.Living->IsRunning() || Harbour->GetRegion() != INDEX_NONE || Listener->Worlds > 0);
	GetMutableDefault<ULivingWorldSettings>()->StartMsPerFrame = 10.f;
	for (int32 Frame = 0; Frame < 1000 && !Game.Living->IsRunning(); ++Frame)
	{
		Game.Living->Tick(0.1f);
	}
	TestTrue(TEXT("one place starts it"), Game.Living->IsRunning());
	TestEqual(TEXT("the game is told once"), Listener->Worlds, 1);
	TestTrue(TEXT("the world has a past"), Game.Living->GetDay() > 0 && !Game.Living->TellHistory(10).IsEmpty());
	TestTrue(TEXT("the place is a region"), Harbour->GetRegion() != INDEX_NONE);
	TestEqual(TEXT("it is found by name"), Game.Living->FindRegion(TEXT("Harbour")), Harbour->GetRegion());
	TestEqual(TEXT("it is found by location"), Game.Living->GetRegionAt(FVector(4000, 300, 0)), Harbour->GetRegion());
	FLivingWorldPlace Place;
	TestTrue(TEXT("it can be asked about"), Game.Living->GetPlace(Harbour->GetRegion(), Place));
	TestTrue(TEXT("it is on the map"), Place.bOnMap && Place.Location.Equals(FVector(5000, 0, 0), 1.));
	TestEqual(TEXT("it knows its owner"), Harbour->GetOwnerFaction(), Place.Owner);

	const ULivingWorldRegionComponent* Late = Game.AddPlace(TEXT("Lighthouse"), FVector(90000, 0, 0));
	TestTrue(TEXT("a place that streams in later becomes another region"), Late->GetRegion() != INDEX_NONE && Late->GetRegion() != Harbour->GetRegion());
	TestEqual(TEXT("which takes its name"), Game.Living->FindRegion(TEXT("Lighthouse")), Late->GetRegion());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLivingWorldKnowledgeTest, "Reuse.LivingWorld.PlayersKnowWhatTheyHaveSeen", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FLivingWorldKnowledgeTest::RunTest(const FString& Parameters)
{
	FLivingWorldTestGame Game;
	ULivingWorldTestListener* Listener = NewObject<ULivingWorldTestListener>(Game.World);
	Game.Living->OnRegionEntered.AddDynamic(Listener, &ULivingWorldTestListener::HandleRegionEntered);
	Game.Living->OnNewsHeard.AddDynamic(Listener, &ULivingWorldTestListener::HandleNews);
	Game.Living->OnQuestOffered.AddDynamic(Listener, &ULivingWorldTestListener::HandleQuestOffered);
	Game.Living->OnQuestGone.AddDynamic(Listener, &ULivingWorldTestListener::HandleQuestGone);
	ULivingWorldRegionComponent* Harbour = Game.AddPlace(TEXT("Harbour"), FVector::ZeroVector);
	const ULivingWorldRegionComponent* Mill = Game.AddPlace(TEXT("Mill"), FVector(40000, 0, 0));
	Harbour->OnOwnerChanged.AddDynamic(Listener, &ULivingWorldTestListener::HandleOwnerChanged);
	Game.Living->StartWorld(FLivingWorldTestGame::MakeSetup());
	const int32 Wardens = Game.Living->FindFaction(TEXT("The Wardens"));
	APlayerController* Player = Game.Join(TEXT("Ann"), FVector(100, 0, 100));
	Game.Settle();

	TestEqual(TEXT("the place is told who holds it"), Listener->Owner, Wardens);
	const ALivingWorldView* View = Game.Living->GetView(Player);
	if (!TestNotNull(TEXT("the player has a view"), View))
	{
		return false;
	}
	TestTrue(TEXT("only its owner receives it"), View->GetIsReplicated() && View->bOnlyRelevantToOwner && View->GetPlayer() == Player);
	const FLivingWorldKnowledge& Known = View->GetKnowledge();
	TestEqual(TEXT("the player is in Harbour"), Known.Region, Harbour->GetRegion());
	TestTrue(TEXT("the player knows more than one place, but not all"), Known.Places.Num() > 1 && Known.Places.Num() < 12);
	FLivingWorldFaction Info;
	TestTrue(TEXT("the player knows who rules here"), View->GetFaction(Wardens, Info) && Info.Name == TEXT("The Wardens"));
	TestTrue(TEXT("the player was told of the arrival"), Listener->Entered.Num() == 1 && Listener->Entered[0] == TEXT("Harbour"));

	Player->GetPawn()->SetActorLocation(FVector(40100, 0, 100));
	Game.Living->SkipTime(60);
	Game.Settle();
	TestEqual(TEXT("the player is in Mill"), View->GetKnowledge().Region, Mill->GetRegion());
	TestTrue(TEXT("the player was told again"), Listener->Entered.Num() == 2 && Listener->Entered[1] == TEXT("Mill"));
	TestTrue(TEXT("news arrived"), Listener->Heard.Num() > 0);
	TestEqual(TEXT("every open quest was offered"), Listener->Open.Num(), View->GetKnowledge().Quests.Num());
	TestFalse(TEXT("only offered quests go away"), Listener->bUnknownQuestGone);

	const int32 News = Listener->Heard.Num();
	Game.Living->StartWorld(FLivingWorldTestGame::MakeSetup());
	Game.Living->Tick(0.1f);
	TestEqual(TEXT("in another world the player arrives again"), Listener->Entered.Num(), 3);
	TestEqual(TEXT("its past is no news"), Listener->Heard.Num(), News);
	TestEqual(TEXT("the quests of the world before are gone"), Listener->Open.Num(), View->GetKnowledge().Quests.Num());

	Player->Destroy();
	Game.Living->Tick(100.f);
	TestFalse(TEXT("the view goes with its player"), TActorIterator<ALivingWorldView>(Game.World) ? true : false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLivingWorldDeedTest, "Reuse.LivingWorld.DeedsAreRemembered", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FLivingWorldDeedTest::RunTest(const FString& Parameters)
{
	FLivingWorldTestGame Game;
	FLivingWorldDeed Gift;
	Gift.Amount = 2000;
	TestTrue(TEXT("no world, no deeds"), Game.Living->ReportDeed(nullptr, Gift).Result == ELivingWorldDeedResult::NotRunning);
	Game.AddPlace(TEXT("Harbour"), FVector::ZeroVector);
	Game.Living->StartWorld(FLivingWorldTestGame::MakeSetup());
	const int32 Wardens = Game.Living->FindFaction(TEXT("The Wardens"));
	APlayerController* Player = Game.Join(TEXT("Ann"), FVector(100, 0, 100));
	const APlayerController* Other = Game.Join(TEXT("Ben"), FVector(200, 0, 100));

	const FLivingWorldDeedReport Report = Game.Living->ReportDeed(Player, Gift);
	TestTrue(TEXT("a gift where the player stands is accepted"), Report.Result == ELivingWorldDeedResult::Done && Report.Amount == 2000);
	TestFalse(TEXT("it is part of history"), Game.Living->Explain(Report.Event).IsEmpty());
	Game.Living->SkipTime(3); // the news has to reach the council first
	Game.Settle();
	FLivingWorldFaction OfAnn, OfBen;
	TestTrue(TEXT("both can ask"), Game.Living->GetFaction(Wardens, Player, OfAnn) && Game.Living->GetFaction(Wardens, Other, OfBen));
	TestTrue(TEXT("the giver is liked better"), OfAnn.Opinion > 0 && OfAnn.Opinion > OfBen.Opinion);

	Gift.Amount = -5;
	TestTrue(TEXT("nonsense is refused"), Game.Living->ReportDeed(Player, Gift).Result == ELivingWorldDeedResult::BadAmount);
	Gift.Amount = 10;
	Gift.Region = 9999;
	TestTrue(TEXT("so are places that do not exist"), Game.Living->ReportDeed(Player, Gift).Result == ELivingWorldDeedResult::NoSuchTarget);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLivingWorldSaveTest, "Reuse.LivingWorld.SurvivesASaveSlot", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FLivingWorldSaveTest::RunTest(const FString& Parameters)
{
	const FString Slot = TEXT("LivingWorldAutomationTest");
	FString History;
	FLivingWorldKnowledge Before;
	int32 Region = INDEX_NONE;
	{
		FLivingWorldTestGame Game;
		const ULivingWorldRegionComponent* Harbour = Game.AddPlace(TEXT("Harbour"), FVector::ZeroVector);
		Game.Living->StartWorld(FLivingWorldTestGame::MakeSetup());
		const APlayerController* Player = Game.Join(TEXT("Ann"), FVector(100, 0, 100));
		Game.Living->SkipTime(100);
		Game.Settle();
		Region = Harbour->GetRegion();
		TestTrue(TEXT("saved"), Game.Living->SaveToSlot(Slot));
		History = Game.Living->TellHistory(50);
		if (const ALivingWorldView* View = Game.Living->GetView(Player))
		{
			Before = View->GetKnowledge();
		}
	}
	{
		FLivingWorldTestGame Game;
		const ULivingWorldRegionComponent* Harbour = Game.AddPlace(TEXT("Harbour"), FVector::ZeroVector);
		TestTrue(TEXT("loaded"), Game.Living->LoadFromSlot(Slot));
		TestEqual(TEXT("the same history"), Game.Living->TellHistory(50), History);
		TestEqual(TEXT("the same region"), Harbour->GetRegion(), Region);
		const APlayerController* Player = Game.Join(TEXT("Ann"), FVector(100, 0, 100));
		Game.Living->Tick(100.f);
		if (const ALivingWorldView* View = Game.Living->GetView(Player); TestNotNull(TEXT("the player is back"), View))
		{
			TestTrue(TEXT("the player remembers"), View->GetKnowledge().Places.Num() >= Before.Places.Num() && View->GetKnowledge().News.Num() >= Before.News.Num());
		}
		ULivingWorldSave* Broken = NewObject<ULivingWorldSave>();
		Broken->World.SetNumZeroed(100);
		TestFalse(TEXT("nonsense is not loaded"), Game.Living->ApplySave(Broken));
		TestTrue(TEXT("and does no harm"), Game.Living->IsRunning() && Game.Living->FindRegion(TEXT("Harbour")) == Region);
	}
	{
		ULivingWorldSave* Broken = NewObject<ULivingWorldSave>();
		Broken->World.SetNumZeroed(100);
		TestTrue(TEXT("a slot can be damaged"), UGameplayStatics::SaveGameToSlot(Broken, Slot, 0));
		FLivingWorldTestGame Game;
		TestTrue(TEXT("its copy is loaded instead"), Game.Living->LoadFromSlot(Slot));
		TestEqual(TEXT("with the same history"), Game.Living->TellHistory(50), History);
	}
	UGameplayStatics::DeleteGameInSlot(Slot, 0);
	{
		FLivingWorldTestGame Game;
		TestFalse(TEXT("a deleted slot stays deleted"), Game.Living->LoadFromSlot(Slot));
	}
	UGameplayStatics::DeleteGameInSlot(Slot + TEXT("_Copy"), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLivingWorldGenerateTest, "Reuse.LivingWorld.AssetHoldsAWholeWorld", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FLivingWorldGenerateTest::RunTest(const FString& Parameters)
{
	ULivingWorldSetup* Setup = NewObject<ULivingWorldSetup>();
	Setup->Seed = 5;
	Setup->Generate();
	TestEqual(TEXT("regions"), Setup->Regions.Num(), 16);
	TestEqual(TEXT("factions"), Setup->Factions.Num(), Setup->FactionCount);
	TestTrue(TEXT("roads"), Setup->Roads.Num() >= Setup->Regions.Num() - 1);
	Setup->Regions[3].Name = TEXT("Harbour");
	Setup->HistoryDays = 0;

	FLivingWorldTestGame Game;
	const ULivingWorldRegionComponent* Harbour = Game.AddPlace(TEXT("Harbour"), FVector::ZeroVector);
	Game.Living->StartWorld(Setup);
	TestEqual(TEXT("the place on the map is the region in the asset"), Harbour->GetRegion(), 3);
	for (int32 Region = 0; Region < Setup->Regions.Num(); ++Region)
	{
		FLivingWorldPlace Place;
		TestTrue(TEXT("every region exists"), Game.Living->GetPlace(Region, Place));
		TestEqual(TEXT("name"), Place.Name, Setup->Regions[Region].Name);
		TestEqual(TEXT("owner"), Place.OwnerName, Setup->Regions[Region].Owner);
	}
	TestFalse(TEXT("nothing was added"), Game.Living->FindRegion(Setup->Regions[0].Name) == INDEX_NONE || Setup->MoreRegions != 0);
	return true;
}

#endif
