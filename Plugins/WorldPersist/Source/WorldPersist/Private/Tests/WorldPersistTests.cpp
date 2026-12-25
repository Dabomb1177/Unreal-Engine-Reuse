#include "WorldPersistSubsystem.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "WorldPersistComponent.h"
#include "WorldPersistSettings.h"
#include "WorldPersistTestActors.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
/** An empty saves folder. Sessions in it continue from each other. */
struct FWorldPersistTestFolder
{
	FWorldPersistTestFolder()
	{
		Clean();
		GetMutableDefault<UWorldPersistSettings>()->bLoadAtStartInEditor = true;
	}
	~FWorldPersistTestFolder()
	{
		GetMutableDefault<UWorldPersistSettings>()->bLoadAtStartInEditor = bLoadBefore;
		Clean();
	}
	static void Clean()
	{
		FPlatformFileManager::Get().GetPlatformFile().DeleteDirectoryRecursively(*(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()) / Name));
	}
	static constexpr const TCHAR* Name = TEXT("WorldPersist/AutomationTest");
	const bool bLoadBefore = GetDefault<UWorldPersistSettings>()->bLoadAtStartInEditor;
};

/** One run of a game, from start to quit. Every run plays the same map. */
struct FWorldPersistTestSession
{
	explicit FWorldPersistTestSession(const TCHAR* WorldName)
	{
		Game = NewObject<UGameInstance>(GEngine);
		Game->AddToRoot();
		Game->InitializeStandalone(WorldName, CreatePackage(TEXT("/Temp/WorldPersistTestMap")));
		World = Game->GetWorld();
		Persist = Game->GetSubsystem<UWorldPersistSubsystem>();
		Persist->SetFolder(FWorldPersistTestFolder::Name);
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

	~FWorldPersistTestSession()
	{
		Game->Shutdown();
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
		Game->RemoveFromRoot();
	}

	/** A chest that the map brings along, as far as the plugin is concerned. */
	AWorldPersistTestChest* PlaceChest(FName StableName, const FVector& Location = FVector::ZeroVector)
	{
		const FTransform Transform(Location);
		AWorldPersistTestChest* Chest = World->SpawnActorDeferred<AWorldPersistTestChest>(AWorldPersistTestChest::StaticClass(), Transform);
		Chest->Persist->StableName = StableName;
		Chest->FinishSpawning(Transform);
		return Chest;
	}

	AWorldPersistTestPawn* Join(APlayerState* State, int32 Gold)
	{
		AWorldPersistTestPawn* Pawn = World->SpawnActor<AWorldPersistTestPawn>();
		Pawn->Gold = Gold;
		APlayerController* Controller = World->SpawnActor<APlayerController>();
		Controller->PlayerState = State;
		State->SetOwner(Controller);
		Controller->Possess(Pawn);
		Persist->Tick(0.f);
		return Pawn;
	}

	/** Runs frames until everything that was asked for is done. */
	bool Settle()
	{
		const double End = FPlatformTime::Seconds() + 10.;
		do
		{
			Persist->Tick(0.f);
		} while (Persist->IsBusy() && FPlatformTime::Seconds() < End);
		return !Persist->IsBusy();
	}

	UGameInstance* Game = nullptr;
	UWorld* World = nullptr;
	UWorldPersistSubsystem* Persist = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWorldPersistEverythingTest, "Reuse.WorldPersist.EverythingComesBackAfterARestart",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWorldPersistEverythingTest::RunTest(const FString& Parameters)
{
	const FWorldPersistTestFolder Folder;
	{
		FWorldPersistTestSession First(TEXT("First"));
		TestFalse(TEXT("the map is new"), First.Persist->WasMapPlayedBefore());
		AWorldPersistTestChest* Placed = First.PlaceChest(TEXT("Placed"));
		AWorldPersistTestChest* Broken = First.PlaceChest(TEXT("Broken"));
		AWorldPersistTestChest* Spawned = First.World->SpawnActor<AWorldPersistTestChest>(FVector(100., 200., 300.), FRotator(0., 90., 0.));
		TestEqual(TEXT("tracked"), First.Persist->GetTrackedCount(), 3);
		TestFalse(TEXT("nothing to restore"), Placed->Persist->WasRestored());

		Broken->Destroy();
		Placed->Gold = 77;
		Placed->Partner = Spawned;
		Placed->Others.Add(Spawned->Persist);
		Placed->SetActorLocation(FVector(1., 2., 3.));
		Spawned->Gold = 0;
		Spawned->bOpen = true;
		Spawned->Weight = -2.25;
		Spawned->Serial = 0xFFFFFFFFFFFFFFF0ull;
		Spawned->Label = TEXT("Zo\u00eb's chest");
		Spawned->Kind = TEXT("Rare");
		Spawned->Title = FText::FromString(TEXT("Loot"));
		Spawned->Mode = EWorldPersistScope::PlayerProfile;
		Spawned->Spot = FVector(4., 5., 6.);
		Spawned->Stats.Kills = 9;
		Spawned->Stats.Medals = {TEXT("Bronze"), TEXT("Gold")};
		Spawned->Items.Add(TEXT("Key"), 2);
		Spawned->Items.Add(TEXT("Ammo"), 60);
		Spawned->Slots[2] = 8;
		Spawned->Partner = Placed;
		Spawned->Content = APawn::StaticClass();
		Spawned->NotSaved = 5;
		Spawned->Custom = 0.5;
	}

	FWorldPersistTestSession Second(TEXT("Second"));
	TestTrue(TEXT("the save was found"), Second.Persist->GetLastLoad().bSucceeded);
	TestFalse(TEXT("nothing was lost"), Second.Persist->GetLastLoad().bLostSomething);
	TestTrue(TEXT("the map was played before"), Second.Persist->WasMapPlayedBefore());
	TArray<AWorldPersistTestChest*> Found;
	for (TActorIterator<AWorldPersistTestChest> It(Second.World); It; ++It)
	{
		Found.Add(*It);
	}
	if (!TestEqual(TEXT("the spawned chest was made again"), Found.Num(), 1))
	{
		return false;
	}
	AWorldPersistTestChest* Spawned = Found[0];
	TestTrue(TEXT("restored"), Spawned->Persist->WasRestored());
	TestTrue(TEXT("location"), Spawned->GetActorLocation() == FVector(100., 200., 300.));
	TestEqual(TEXT("yaw"), Spawned->GetActorRotation().Yaw, 90., 0.001);
	TestEqual(TEXT("whole number"), Spawned->Gold, 0);
	TestTrue(TEXT("bool"), Spawned->bOpen);
	TestEqual(TEXT("double"), Spawned->Weight, -2.25, 0.);
	TestTrue(TEXT("unsigned number"), Spawned->Serial == 0xFFFFFFFFFFFFFFF0ull);
	TestEqual(TEXT("string"), Spawned->Label, FString(TEXT("Zo\u00eb's chest")));
	TestTrue(TEXT("name"), Spawned->Kind == FName(TEXT("Rare")));
	TestEqual(TEXT("text"), Spawned->Title.ToString(), FString(TEXT("Loot")));
	TestTrue(TEXT("enum"), Spawned->Mode == EWorldPersistScope::PlayerProfile);
	TestTrue(TEXT("engine struct"), Spawned->Spot == FVector(4., 5., 6.));
	TestEqual(TEXT("struct"), Spawned->Stats.Kills, 9);
	TestTrue(TEXT("array in struct"), Spawned->Stats.Medals.Num() == 2 && Spawned->Stats.Medals[1] == FString(TEXT("Gold")));
	TestTrue(TEXT("map"), Spawned->Items.Num() == 2 && Spawned->Items.FindRef(TEXT("Ammo")) == 60);
	TestEqual(TEXT("fixed array"), Spawned->Slots[2], 8);
	TestTrue(TEXT("class"), Spawned->Content.Get() == APawn::StaticClass());
	TestEqual(TEXT("custom data"), Spawned->Custom, 0.5, 0.);
	TestEqual(TEXT("not marked SaveGame"), Spawned->NotSaved, 1);
	TestNull(TEXT("the partner is not there yet"), Spawned->Partner.Get());

	AWorldPersistTestChest* Placed = Second.PlaceChest(TEXT("Placed"));
	AWorldPersistTestChest* Broken = Second.PlaceChest(TEXT("Broken"));
	TestEqual(TEXT("placed chest"), Placed->Gold, 77);
	TestTrue(TEXT("placed chest moved"), Placed->GetActorLocation() == FVector(1., 2., 3.));
	TestTrue(TEXT("a pointer to an earlier actor"), Placed->Partner.Get() == Spawned);
	TestTrue(TEXT("a pointer to a later actor"), Spawned->Partner.Get() == Placed);
	TestTrue(TEXT("a pointer to a component"), Placed->Others.Num() == 1 && Placed->Others[0].Get() == Spawned->Persist.Get());
	TestTrue(TEXT("what was destroyed stays destroyed"), !IsValid(Broken) || Broken->IsActorBeingDestroyed());
	TestFalse(TEXT("not announced yet"), Spawned->bLoadFinished);
	Second.Persist->Tick(0.f);
	TestTrue(TEXT("announced at the end of the frame"), Spawned->bLoadFinished && Placed->bLoadFinished);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWorldPersistSlotsTest, "Reuse.WorldPersist.SavesToSlotsInTheBackground",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWorldPersistSlotsTest::RunTest(const FString& Parameters)
{
	const FWorldPersistTestFolder Folder;
	{
		FWorldPersistTestSession Session(TEXT("Slots"));
		AWorldPersistTestChest* Chest = Session.PlaceChest(TEXT("Chest"));
		TestTrue(TEXT("a bad name is refused"), Session.Persist->SaveGame(TEXT("../oops"), FString()) == EWorldPersistRequest::BadSlotName);
		TestTrue(TEXT("a missing slot is refused"), Session.Persist->LoadGame(TEXT("nothing")) == EWorldPersistRequest::NoSuchSlot);

		TestTrue(TEXT("the save starts"), Session.Persist->SaveGame(TEXT("Mine"), TEXT("Before the boss")) == EWorldPersistRequest::Started);
		TestTrue(TEXT("busy"), Session.Persist->IsBusy());
		Chest->Gold = 5; // After the request, before the cut: part of the save.
		TestTrue(TEXT("the save ends"), Session.Settle());
		TestTrue(TEXT("another save, now"), Session.Persist->SaveGameNow(TEXT("Mine"), TEXT("Before the boss")));
		TestTrue(TEXT("one slot"), Session.Persist->GetSlots().Num() == 1);
		if (Session.Persist->GetSlots().Num() == 1)
		{
			const FWorldPersistSlot& Slot = Session.Persist->GetSlots()[0];
			TestEqual(TEXT("slot"), Slot.Slot, FString(TEXT("mine")));
			TestEqual(TEXT("title"), Slot.Title, FString(TEXT("Before the boss")));
			TestEqual(TEXT("map"), Slot.Map, FString(TEXT("/Temp/WorldPersistTestMap")));
			TestTrue(TEXT("time"), (FDateTime::UtcNow() - Slot.SavedAt).GetTotalSeconds() < 60.);
		}
		TestTrue(TEXT("a slot whose map is gone is refused"), Session.Persist->LoadGame(TEXT("Mine")) == EWorldPersistRequest::MapMissing);
	}
	FWorldPersistTestSession Next(TEXT("SlotsAgain"));
	TestEqual(TEXT("the newest slot is continued"), Next.Persist->GetLastLoad().Slot, FString(TEXT("mine")));
	TestEqual(TEXT("the change is in it"), Next.PlaceChest(TEXT("Chest"))->Gold, 5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWorldPersistPlayerTest, "Reuse.WorldPersist.PlayersFindTheirStateWhenTheyReturn",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWorldPersistPlayerTest::RunTest(const FString& Parameters)
{
	const FWorldPersistTestFolder Folder;
	FWorldPersistTestSession Session(TEXT("Players"));
	const auto NewPlayer = [&Session](const TCHAR* Key)
	{
		APlayerState* State = Session.World->SpawnActor<APlayerState>();
		Session.Persist->SetPlayerKey(State, Key);
		return State;
	};
	APlayerState* Ann = NewPlayer(TEXT("ann"));
	AWorldPersistTestPawn* Pawn = Session.Join(Ann, 0);
	TestTrue(TEXT("saved once the player is known"), Pawn->Persist->IsTracked());
	Pawn->Gold = 50;

	// Ann leaves: the engine destroys her controller, which destroys the pawn. Ben does not get her gold.
	Ann->GetOwner()->Destroy();
	TestFalse(TEXT("her pawn left with her"), IsValid(Pawn));
	TestEqual(TEXT("a stranger"), Session.Join(NewPlayer(TEXT("ben")), 7)->Gold, 7);

	// Ann returns, and picked up 5 before her state arrived.
	APlayerState* AnnAgain = NewPlayer(TEXT("ann"));
	AWorldPersistTestPawn* Returned = Session.Join(AnnAgain, 5);
	TestEqual(TEXT("both amounts count"), Returned->Gold, 55);

	// Her pawn dies while she stays. The next one starts afresh.
	Returned->Destroy();
	TestEqual(TEXT("a new life"), Session.Join(AnnAgain, 0)->Gold, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWorldPersistTravelTest, "Reuse.WorldPersist.ActorsThatTravelAlongStayPersistent",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWorldPersistTravelTest::RunTest(const FString& Parameters)
{
	const FWorldPersistTestFolder Folder;
	FWorldPersistTestSession Session(TEXT("Travel"));
	AWorldPersistTestChest* Chest = Session.PlaceChest(TEXT("Chest"));
	APlayerState* Ann = Session.World->SpawnActor<APlayerState>();
	Session.Persist->SetPlayerKey(Ann, TEXT("ann"));
	AWorldPersistTestPawn* Pawn = Session.Join(Ann, 0);
	Chest->Gold = 77;
	Pawn->Gold = 50;

	// What a seamless travel does to actors that come along: the next world starts, and they do not begin play again.
	Session.Persist->StartWorld(*Session.World);
	Session.Persist->Tick(0.f);
	TestTrue(TEXT("still saved"), Chest->Persist->IsTracked() && Pawn->Persist->IsTracked());
	TestEqual(TEXT("the chest keeps its gold"), Chest->Gold, 77);
	TestEqual(TEXT("money is not counted twice"), Pawn->Gold, 50);

	Chest->Gold = 10; // Its default. Compared with 77 this would be a change.
	Session.Persist->StartWorld(*Session.World);
	TestEqual(TEXT("the default value counts too"), Chest->Gold, 10);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
