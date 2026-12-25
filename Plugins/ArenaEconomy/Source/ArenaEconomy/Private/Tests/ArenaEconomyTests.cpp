#include "ArenaEconomyComponent.h"
#include "ArenaEconomyConvert.h"
#include "ArenaEconomyData.h"
#include "ArenaEconomyTestListener.h"
#include "ArenaPlayerComponent.h"
#include "ArenaPurchasableComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
/** A game world with a game state. The test decides when the arena begins. */
struct FArenaTestGame
{
	struct FJoined
	{
		APlayerState* State = nullptr;
		APawn* Pawn = nullptr;
		UArenaPlayerComponent* Wallet = nullptr;
	};

	FArenaTestGame()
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
		GameState = World->SpawnActor<AGameStateBase>();
		Arena = NewObject<UArenaEconomyTestArena>(GameState);
		Arena->Seed = 7;
		Listener = NewObject<UArenaEconomyTestListener>(GameState);
		Arena->OnDoorChanged.AddDynamic(Listener, &UArenaEconomyTestListener::OnDoor);
		Arena->OnItemChanged.AddDynamic(Listener, &UArenaEconomyTestListener::OnItem);
	}

	~FArenaTestGame()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	FJoined Join(const FVector& Location)
	{
		FJoined New;
		APlayerController* Controller = World->SpawnActor<APlayerController>();
		if (!Controller->PlayerState)
		{
			Controller->PlayerState = World->SpawnActor<APlayerState>();
		}
		New.State = Controller->PlayerState;
		New.State->SetOwner(Controller);
		New.Pawn = World->SpawnActor<ACharacter>(Location, FRotator::ZeroRotator);
		Controller->Possess(New.Pawn);
		New.Wallet = Arena->AddPlayer(New.State);
		if (New.Wallet)
		{
			New.Wallet->OnAnswer.AddDynamic(Listener, &UArenaEconomyTestListener::OnAnswer);
		}
		return New;
	}

	/** A cube of one metre that sells something. */
	UArenaPurchasableComponent* AddSeller(const FVector& Location, const FArenaOffer& Offer, FName BoxPlace = FName())
	{
		AActor* Actor = World->SpawnActor<AActor>();
		UBoxComponent* Shape = NewObject<UBoxComponent>(Actor);
		Shape->InitBoxExtent(FVector(50.));
		Actor->SetRootComponent(Shape);
		Shape->RegisterComponent();
		Actor->SetActorLocation(Location);
		UArenaPurchasableComponent* Seller = NewObject<UArenaPurchasableComponent>(Actor);
		Seller->Offer = Offer;
		Seller->BoxPlace = BoxPlace;
		Seller->RegisterComponent();
		return Seller;
	}

	void Wait(double Seconds)
	{
		World->TimeSeconds += Seconds;
		Arena->TickComponent(float(Seconds), LEVELTICK_All, nullptr);
	}

	EArenaRefusal LastAnswer() const { return Listener->Answers.IsEmpty() ? EArenaRefusal::BadRequest : Listener->Answers.Last().Why; }

	UWorld* World = nullptr;
	AGameStateBase* GameState = nullptr;
	UArenaEconomyTestArena* Arena = nullptr;
	UArenaEconomyTestListener* Listener = nullptr;
};

FArenaOffer MakeOffer(FName Id, const TCHAR* Price, EArenaEffect Kind, FName Target = FName())
{
	FArenaOffer Offer;
	Offer.Id = Id;
	Offer.Price = Price;
	FArenaEffect& Effect = Offer.Effects.AddDefaulted_GetRef();
	Effect.Kind = Kind;
	Effect.Target = Target;
	return Offer;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyDoorTest, "Reuse.ArenaEconomy.ADoorIsBoughtAndOpens",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyDoorTest::RunTest(const FString& Parameters)
{
	for (const bool bArenaFirst : {true, false})
	{
		FArenaTestGame Game;
		if (bArenaFirst)
		{
			Game.Arena->RegisterComponent();
		}
		// Nothing but a price and "open the door": the actor gives the names.
		UArenaPurchasableComponent* Door = Game.AddSeller(FVector(300., 0., 0.), MakeOffer(FName(), TEXT("750"), EArenaEffect::OpenDoor));
		if (!bArenaFirst)
		{
			Game.Arena->RegisterComponent();
		}
		const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);
		if (!TestNotNull(TEXT("the player got a component"), Player.Wallet))
		{
			return false;
		}
		TestEqual(TEXT("points at the start"), Player.Wallet->GetPoints(), 500);

		TestTrue(TEXT("the request was sent"), Door->Interact(Player.Pawn));
		TestEqual(TEXT("500 points are not enough"), int32(Game.LastAnswer()), int32(EArenaRefusal::NotEnoughPoints));
		Game.Arena->GivePoints(Player.Pawn, 500, TEXT("test"));
		FArenaQuote Quote;
		TestTrue(TEXT("the price is known"), Door->GetQuote(Player.Pawn, Quote) && Quote.Price == 750 && Quote.Why == EArenaRefusal::None);
		Door->Interact(Player.Pawn);
		TestEqual(TEXT("it is bought"), int32(Game.LastAnswer()), int32(EArenaRefusal::None));
		TestEqual(TEXT("it is paid"), Player.Wallet->GetPoints(), 250);
		TestTrue(TEXT("the door is open"), Door->IsDoorOpen() && Game.Arena->IsDoorOpen(Door->GetOffer().Id));
		TestTrue(TEXT("nobody can see or touch it"), Door->GetOwner()->IsHidden() && !Door->GetOwner()->GetActorEnableCollision());
		TestEqual(TEXT("the game was told once"), Game.Listener->Heard.Num(), 1);

		Door->Interact(Player.Pawn);
		TestEqual(TEXT("it cannot be bought again"), int32(Game.LastAnswer()), int32(EArenaRefusal::AlreadyOpen));
		TestEqual(TEXT("and costs nothing"), Player.Wallet->GetPoints(), 250);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyDistanceTest, "Reuse.ArenaEconomy.TheServerChecksTheDistance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyDistanceTest::RunTest(const FString& Parameters)
{
	FArenaTestGame Game;
	Game.Arena->RegisterComponent();
	const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);
	UArenaPurchasableComponent* Wall = Game.AddSeller(FVector(1000., 0., 0.), MakeOffer(TEXT("wall_pistol"), TEXT("100"), EArenaEffect::GiveItem, TEXT("pistol")));

	Wall->Interact(Player.Pawn);
	TestEqual(TEXT("it is too far away"), int32(Game.LastAnswer()), int32(EArenaRefusal::TooFar));
	TestEqual(TEXT("nothing was paid"), Player.Wallet->GetPoints(), 500);
	Player.Pawn->SetActorLocation(FVector(800., 0., 0.));
	Wall->Interact(Player.Pawn);
	TestEqual(TEXT("it is close enough"), int32(Game.LastAnswer()), int32(EArenaRefusal::None));
	TestEqual(TEXT("the pistol is there"), Player.Wallet->GetItemCount(TEXT("pistol")), 1);
	TestFalse(TEXT("nothing else is for sale"), Player.Wallet->Buy(FName()));
	Player.Wallet->Buy(TEXT("nonsense"));
	TestEqual(TEXT("an unknown offer is refused"), int32(Game.LastAnswer()), int32(EArenaRefusal::UnknownOffer));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyRequestTest, "Reuse.ArenaEconomy.ARequestIsCarriedOutOnce",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyRequestTest::RunTest(const FString& Parameters)
{
	FArenaTestGame Game;
	Game.Arena->RegisterComponent();
	const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);
	FArenaOffer Offer = MakeOffer(TEXT("ammo"), TEXT("100"), EArenaEffect::AddVariable, TEXT("sold"));
	Offer.bAnywhere = true;
	Game.AddSeller(FVector(100000., 0., 0.), Offer);

	Player.Wallet->ServerAsk(EArenaAsk::Buy, TEXT("ammo"), 100, 1);
	Player.Wallet->ServerAsk(EArenaAsk::Buy, TEXT("ammo"), 100, 1);
	TestEqual(TEXT("the repeated request got the first answer"), int32(Game.LastAnswer()), int32(EArenaRefusal::None));
	TestEqual(TEXT("and was paid once"), Player.Wallet->GetPoints(), 400);
	Player.Wallet->ServerAsk(EArenaAsk::Buy, TEXT("ammo"), 100, 0);
	TestEqual(TEXT("a request needs a number"), int32(Game.LastAnswer()), int32(EArenaRefusal::BadRequest));
	Player.Wallet->ServerAsk(EArenaAsk::Buy, TEXT("ammo"), 50, 2);
	TestEqual(TEXT("the price has risen"), int32(Game.LastAnswer()), int32(EArenaRefusal::PriceChanged));
	for (int32 Request = 3; Request < 50; ++Request)
	{
		Player.Wallet->ServerAsk(EArenaAsk::Withdraw, TEXT("ammo"), 0, Request);
	}
	TestEqual(TEXT("a flood is refused"), int32(Game.LastAnswer()), int32(EArenaRefusal::TooFast));
	TestEqual(TEXT("one was sold"), Game.Arena->GetVariable(TEXT("sold")), 1.);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyItemsTest, "Reuse.ArenaEconomy.TheGameIsToldAboutItems",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyItemsTest::RunTest(const FString& Parameters)
{
	FArenaTestGame Game;
	Game.Arena->Data = NewObject<UArenaEconomyData>(Game.GameState);
	FArenaItem& Shotgun = Game.Arena->Data->Items.AddDefaulted_GetRef();
	Shotgun.Id = TEXT("shotgun");
	Shotgun.bRefill = true;
	Game.Arena->Data->Offers.Add(MakeOffer(TEXT("wall_shotgun"), TEXT("owned(shotgun) ? 50 : 100"), EArenaEffect::GiveItem, TEXT("shotgun")));
	Game.Arena->RegisterComponent();
	FArenaOffer OnlyTheName;
	OnlyTheName.Id = TEXT("wall_shotgun");
	UArenaPurchasableComponent* Wall = Game.AddSeller(FVector(100., 0., 0.), OnlyTheName);
	const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);

	Wall->Interact(Player.Pawn);
	Wall->Interact(Player.Pawn);
	TestEqual(TEXT("the second one was cheaper"), Player.Wallet->GetPoints(), 350);
	const TArray<uint8> Saved = Game.Arena->Save();
	Game.Arena->TakeItem(Player.Pawn, TEXT("shotgun"));
	TestTrue(TEXT("the save is accepted"), Game.Arena->Load(Saved));
	const TArray<FString> Expected = {
		FString::Printf(TEXT("shotgun %d 1"), int32(EArenaItemChange::Given)), FString::Printf(TEXT("shotgun %d 1"), int32(EArenaItemChange::Refilled)),
		FString::Printf(TEXT("shotgun %d 1"), int32(EArenaItemChange::Removed)), FString::Printf(TEXT("shotgun %d 1"), int32(EArenaItemChange::Given))};
	TestTrue(TEXT("bought, refilled, lost, and back from the save"), Game.Listener->Heard == Expected);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyReconnectTest, "Reuse.ArenaEconomy.APlayerComesBack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyReconnectTest::RunTest(const FString& Parameters)
{
	FArenaTestGame Game;
	Game.Arena->RegisterComponent();
	Game.AddSeller(FVector(100., 0., 0.), MakeOffer(TEXT("wall_pistol"), TEXT("100"), EArenaEffect::GiveItem, TEXT("pistol")));
	Game.Arena->NextKey = TEXT("anna");
	const FArenaTestGame::FJoined First = Game.Join(FVector::ZeroVector);
	First.Wallet->Buy(TEXT("wall_pistol"));

	First.State->Destroy();
	const FArenaTestGame::FJoined Second = Game.Join(FVector::ZeroVector);
	TestTrue(TEXT("everything is back"), Second.Wallet->GetPoints() == 400 && Second.Wallet->GetItemCount(TEXT("pistol")) == 1);
	TestEqual(TEXT("the game was told to give the pistol again"), Game.Listener->Heard.Num(), 2);

	const FArenaTestGame::FJoined Third = Game.Join(FVector::ZeroVector); // the second connection has not timed out yet
	Game.Wait(1.);
	TestEqual(TEXT("the newest connection has the points"), Third.Wallet->GetPoints(), 400);
	TestTrue(TEXT("the old one shows nothing any more"), Second.Wallet->GetPoints() == 0 && Second.Wallet->GetItems().IsEmpty());
	Second.Wallet->Buy(TEXT("wall_pistol"));
	TestEqual(TEXT("the old one cannot use them"), int32(Game.LastAnswer()), int32(EArenaRefusal::UnknownPlayer));

	Game.Arena->NextKey.Reset();
	const FArenaTestGame::FJoined Nobody = Game.Join(FVector::ZeroVector), Else = Game.Join(FVector::ZeroVector);
	TestTrue(TEXT("players without a key have their own points"), Nobody.Wallet->GetPoints() == 500 && Else.Wallet->GetPoints() == 500);
	Nobody.Wallet->Buy(TEXT("wall_pistol"));
	Game.Arena->GivePoints(Nobody.Pawn, 9000, TEXT("test"));
	Nobody.State->Destroy();
	const FArenaTestGame::FJoined Stranger = Game.Join(FVector::ZeroVector);
	TestTrue(TEXT("a stranger does not get what a player without a key had"), Stranger.Wallet->GetPoints() == 500 && Stranger.Wallet->GetItems().IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomySharedTest, "Reuse.ArenaEconomy.PartsComeBackWhenNothingSellsTheOffer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomySharedTest::RunTest(const FString& Parameters)
{
	FArenaTestGame Game;
	Game.Arena->RegisterComponent();
	FArenaOffer Offer = MakeOffer(TEXT("gate"), TEXT("1000"), EArenaEffect::OpenDoor);
	Offer.bShared = true;
	UArenaPurchasableComponent* Front = Game.AddSeller(FVector(100., 0., 0.), Offer);
	UArenaPurchasableComponent* Back = Game.AddSeller(FVector(-100., 0., 0.), Offer);
	const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);

	Front->Interact(Player.Pawn, 300);
	TestEqual(TEXT("a part is paid"), Player.Wallet->GetPoints(), 200);
	Front->GetOwner()->Destroy();
	Game.Wait(0.1);
	TestEqual(TEXT("the other side still sells it"), Player.Wallet->GetPoints(), 200);
	Back->GetOwner()->Destroy();
	Game.Wait(0.1);
	TestEqual(TEXT("nobody can complete it, so the part is back"), Player.Wallet->GetPoints(), 500);
	Player.Wallet->Buy(TEXT("gate"));
	TestEqual(TEXT("and it cannot be bought"), int32(Game.LastAnswer()), int32(EArenaRefusal::TooFar));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyLevelsTest, "Reuse.ArenaEconomy.LevelsAreLoadedInAnyOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyLevelsTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("in the main level"), ArenaEconomy::NameOfActor(TEXT("/Game/Maps/UEDPIE_0_Arena.Arena:PersistentLevel.Door_1"), true), FName(TEXT("Door_1")));
	TestEqual(TEXT("in another level"), ArenaEconomy::NameOfActor(TEXT("/Game/Maps/UEDPIE_0_Cellar.Cellar:PersistentLevel.Door_1"), false), FName(TEXT("Cellar.Door_1")));
	TestEqual(TEXT("without the editor"), ArenaEconomy::NameOfActor(TEXT("/Game/Maps/Cellar.Cellar:PersistentLevel.Door_1"), false), FName(TEXT("Cellar.Door_1")));
	TestEqual(TEXT("in World Partition"), ArenaEconomy::NameOfActor(TEXT("/Game/Maps/Arena/_Generated_/2B7D.Arena:PersistentLevel.Door_1"), false), FName(TEXT("Door_1")));

	AddExpectedError(TEXT("sells nothing"), EAutomationExpectedErrorFlags::Contains, 0);
	FArenaTestGame Game;
	Game.Arena->RegisterComponent();
	const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);
	FArenaOffer Vault = MakeOffer(TEXT("vault"), TEXT("100"), EArenaEffect::OpenDoor);
	Vault.Condition = TEXT("open(cellar)");
	Game.AddSeller(FVector(100., 0., 0.), Vault);
	Player.Wallet->Buy(TEXT("vault"));
	TestEqual(TEXT("nothing is known about the cellar"), int32(Game.LastAnswer()), int32(EArenaRefusal::UnknownOffer));
	Game.AddSeller(FVector(-100., 0., 0.), MakeOffer(TEXT("cellar"), TEXT("100"), EArenaEffect::OpenDoor));
	Player.Wallet->Buy(TEXT("vault"));
	TestEqual(TEXT("now it is"), int32(Game.LastAnswer()), int32(EArenaRefusal::ConditionNotMet));
	Player.Wallet->Buy(TEXT("cellar"));
	Player.Wallet->Buy(TEXT("vault"));
	TestTrue(TEXT("both are open"), Game.Arena->IsDoorOpen(TEXT("cellar")) && Game.Arena->IsDoorOpen(TEXT("vault")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyBoxTest, "Reuse.ArenaEconomy.ABoxGivesItsItemToTheBuyer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyBoxTest::RunTest(const FString& Parameters)
{
	FArenaTestGame Game;
	Game.Arena->Data = NewObject<UArenaEconomyData>(Game.GameState);
	FArenaBox& Box = Game.Arena->Data->Boxes.AddDefaulted_GetRef();
	Box.Id = TEXT("box");
	Box.Entries.AddDefaulted_GetRef().Item = TEXT("ray_gun");
	Box.Places.AddDefaulted_GetRef().Id = TEXT("here");
	Box.Places.AddDefaulted_GetRef().Id = TEXT("there");
	Game.Arena->RegisterComponent();
	const FArenaOffer Roll = MakeOffer(TEXT("roll"), TEXT("100"), EArenaEffect::RollBox, TEXT("box"));
	UArenaPurchasableComponent* There = Game.AddSeller(FVector(-100., 0., 0.), Roll, TEXT("there"));
	UArenaPurchasableComponent* Here = Game.AddSeller(FVector(2000., 0., 0.), Roll, TEXT("here"));
	const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);

	There->Interact(Player.Pawn);
	TestEqual(TEXT("the box is somewhere else"), int32(Game.LastAnswer()), int32(EArenaRefusal::TooFar));
	Player.Pawn->SetActorLocation(FVector(1900., 0., 0.));
	Here->Interact(Player.Pawn);
	FArenaBoxState State;
	TestTrue(TEXT("the item is rolled"), Game.Arena->GetBox(TEXT("box"), State) && State.Phase == EArenaBoxPhase::Rolled && State.Item == FName(TEXT("ray_gun")) && State.Player == Player.State);
	Here->Interact(Player.Pawn);
	TestEqual(TEXT("it still spins"), int32(Game.LastAnswer()), int32(EArenaRefusal::BoxNotReady));
	Game.Wait(Box.SpinSeconds + 0.5);
	Here->Interact(Player.Pawn);
	TestEqual(TEXT("the item is taken"), Player.Wallet->GetItemCount(TEXT("ray_gun")), 1);
	TestEqual(TEXT("one roll was paid"), Player.Wallet->GetPoints(), 400);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FArenaEconomyClientTest, "Reuse.ArenaEconomy.AClientDecidesNothing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FArenaEconomyClientTest::RunTest(const FString& Parameters)
{
	AddExpectedError(TEXT("does nothing on a client"), EAutomationExpectedErrorFlags::Contains, 0);
	FArenaTestGame Game;
	Game.Arena->RegisterComponent();
	const FArenaTestGame::FJoined Player = Game.Join(FVector::ZeroVector);
	const UArenaPurchasableComponent* Door = Game.AddSeller(FVector(100., 0., 0.), MakeOffer(FName(), TEXT("750"), EArenaEffect::OpenDoor));
	TestTrue(TEXT("all components replicate"), Game.Arena->GetIsReplicated() && Player.Wallet->GetIsReplicated() && Door->GetIsReplicated());

	Game.GameState->SetRole(ROLE_SimulatedProxy);
	TestEqual(TEXT("a client gives no points"), Game.Arena->GivePoints(Player.Pawn, 100, TEXT("test")), 0);
	TestFalse(TEXT("a client opens no doors"), Game.Arena->OpenDoor(TEXT("door")));
	TestEqual(TEXT("the points are the same"), Player.Wallet->GetPoints(), 500);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
