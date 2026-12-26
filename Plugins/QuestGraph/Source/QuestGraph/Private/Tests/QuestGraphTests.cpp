#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/AutomationTest.h"
#include "QuestGraphComponent.h"
#include "QuestGraphPlayerComponent.h"
#include "QuestGraphSettings.h"
#include "QuestGraphSubsystem.h"
#include "QuestGraphTestListener.h"
#include "QuestGraphTriggerComponent.h"

void UQuestGraphTestListener::HearQuest(const FQuestGraphQuest& Quest)
{
	const TCHAR* const Words[] = {TEXT("active"), TEXT("completed"), TEXT("failed")};
	Heard.Add(Quest.Quest.ToString() + TEXT(" ") + Words[uint8(Quest.Status)]);
	if (ToSave && Quest.Status == EQuestGraphStatus::Completed)
	{
		Save = ToSave->SaveQuests();
	}
}

void UQuestGraphTestListener::HearStep(const FQuestGraphStep& Step)
{
	const TCHAR* const Words[] = {TEXT("running"), TEXT("done"), TEXT("gone")};
	Heard.Add(Step.Step.ToString() + TEXT(" ") + Words[uint8(Step.Status)]);
}

void UQuestGraphTestListener::HearFailure(FName Quest, FName Step) { Heard.Add(Step.ToString() + TEXT(" failed")); }

void UQuestGraphTestListener::HearReward(FName Reward, int32 Amount, APlayerState* Player, FName Quest)
{
	Heard.Add(FString::Printf(TEXT("%s %d %s"), *Reward.ToString(), Amount, *Player->GetPlayerName()));
}

int32 UQuestGraphTestListener::Count(const FString& What) const
{
	int32 Number = 0;
	for (const FString& Mine : Heard)
	{
		Number += Mine == What;
	}
	return Number;
}

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
const TCHAR* const TestQuests = TEXT(R"(players 1..4
world fact power: bool
world player fact zone: outside | altar
player fact holds: nothing | fuse
secret fact code: red | green = green
event take_fuse
event pull_lever
event pull_wrong_lever from code
rule on take_fuse do player.holds = fuse

quest night "The night"
  start when power

  step find_fuse "Find the fuse"
    on take_fuse
    reward points 500 to player

  step pull "Pull the lever"
    after find_fuse
    hidden
    on pull_lever if player.zone == altar
    fail on pull_wrong_lever
    failure retry

  step hold "Hold out"
    after pull
    wait 2s
    reward trophy to everyone
)");

/** An empty game world with quests, that lasts for one test. */
struct FQuestTestWorld
{
	FQuestTestWorld()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		for (TActorIterator<AWorldSettings> It(World); It && !World->HasBegunPlay(); ++It)
		{
			It->NotifyBeginPlay(); // without a game mode nobody else starts the actors
		}
		GameState = World->SpawnActor<AQuestGraphTestState>();
		Quests = AddQuests();
		Listener = NewObject<UQuestGraphTestListener>(GameState);
		Quests->OnQuestChanged.AddDynamic(Listener, &UQuestGraphTestListener::HearQuest);
		Quests->OnStepChanged.AddDynamic(Listener, &UQuestGraphTestListener::HearStep);
		Quests->OnStepFailed.AddDynamic(Listener, &UQuestGraphTestListener::HearFailure);
		Quests->OnReward.AddDynamic(Listener, &UQuestGraphTestListener::HearReward);
	}

	~FQuestTestWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	UQuestGraphComponent* AddQuests() const
	{
		UQuestGraphComponent* New = NewObject<UQuestGraphComponent>(GameState);
		New->StartText(TestQuests, TEXT("test")); // or it would look for a file with the name of the map
		New->RegisterComponent();
		return New;
	}

	APlayerState* AddPlayer(const FString& Name) const
	{
		APlayerController* Controller = World->SpawnActor<APlayerController>();
		APlayerState* State = Controller->PlayerState;
		State = State ? State : World->SpawnActor<APlayerState>();
		State->SetPlayerName(Name);
		State->SetOwner(Controller);
		Controller->PlayerState = State;
		GameState->PlayerArray.AddUnique(State);
		return State;
	}

	UQuestGraphTriggerComponent* AddTrigger(FName Event, bool bInteraction, FName Fact = NAME_None, FName Inside = TEXT("true"),
		const FVector& Where = FVector(0.0, 0.0, 0.0)) const
	{
		AActor* Owner = World->SpawnActor<AActor>();
		UQuestGraphTriggerComponent* Trigger = NewObject<UQuestGraphTriggerComponent>(Owner);
		Owner->SetRootComponent(Trigger);
		Trigger->SetBoxExtent(FVector(100.0));
		Trigger->Event = Event;
		Trigger->bInteraction = bInteraction;
		Trigger->Fact = Fact;
		Trigger->ValueInside = Inside;
		Trigger->ValueOutside = TEXT("outside");
		Trigger->RegisterComponent();
		Owner->SetActorLocation(Where);
		return Trigger;
	}

	/** Adds all triggers that the quests need. Without them warnings are logged after five seconds. */
	void FitMap() const
	{
		AddTrigger(TEXT("take_fuse"), true, TEXT("zone"), TEXT("altar"));
		AddTrigger(TEXT("pull_lever"), true);
	}

	void Wait(float Seconds) const
	{
		for (float Passed = 0; Passed < Seconds; Passed += 0.25f)
		{
			World->Tick(LEVELTICK_All, 0.25f);
		}
		Quests->UpdateQuests();
	}

	bool Shows(FName Step) const
	{
		return Quests->Steps.ContainsByPredicate([Step](const FQuestGraphStep& Mine) { return Mine.Step == Step; });
	}

	UWorld* World = nullptr;
	AQuestGraphTestState* GameState = nullptr;
	UQuestGraphComponent* Quests = nullptr;
	UQuestGraphTestListener* Listener = nullptr;
};
}

#define QUEST_TEST(Class, Name) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(Class, Name, EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter) \
	bool Class::RunTest(const FString& Parameters)

// The test that games want in their own test runs: nobody can get stuck in any quest file of the project.
QUEST_TEST(FQuestGraphProjectFilesTest, "Reuse.QuestGraph.ProjectQuestFiles")
{
	for (const FString& Name : UQuestGraphSettings::FindFiles())
	{
		FString Text;
		if (!UQuestGraphSubsystem::CheckFile(Name, Text))
		{
			AddError(Text);
		}
	}
	return true;
}

QUEST_TEST(FQuestGraphProgressTest, "Reuse.QuestGraph.EveryoneSeesTheProgress")
{
	FQuestTestWorld Test;
	UQuestGraphComponent& Quests = *Test.Quests;
	TestTrue(TEXT("the component replicates"), Quests.GetIsReplicated());
	TestTrue(TEXT("it is found from the world"), UQuestGraphComponent::GetQuestGraph(Test.World) == &Quests);
	TestTrue(TEXT("the quests start"), Quests.StartText(TestQuests, TEXT("test")));
	TestTrue(TEXT("nothing runs without players"), Quests.SetFact(TEXT("power"), TEXT("true")) == EQuestGraphResult::NotRunning);

	APlayerState* Ada = Test.AddPlayer(TEXT("Ada"));
	APlayerState* Bob = Test.AddPlayer(TEXT("Bob"));
	Quests.UpdateQuests();
	TestTrue(TEXT("the fact that was set early counts"), Test.Shows(TEXT("find_fuse")));
	TestTrue(TEXT("the pawnless game state is no player"), Quests.RaiseEvent(TEXT("take_fuse"), Test.GameState) == EQuestGraphResult::NoSuchPlayer);
	TestTrue(TEXT("the event counts"), Quests.RaiseEvent(TEXT("take_fuse"), Ada) == EQuestGraphResult::Applied);
	TestEqual(TEXT("one player is rewarded once"), Test.Listener->Count(TEXT("points 500 Ada")), 1);
	TestEqual(TEXT("the step is announced"), Test.Listener->Count(TEXT("find_fuse done")), 1);
	TestFalse(TEXT("a hidden step is not shown"), Test.Shows(TEXT("pull")));

	TestTrue(TEXT("not at the altar"), Quests.RaiseEvent(TEXT("pull_lever"), Bob) == EQuestGraphResult::NoEffect);
	Quests.SetFact(TEXT("zone"), TEXT("altar"), Bob);
	TestTrue(TEXT("at the altar"), Quests.RaiseEvent(TEXT("pull_lever"), Bob) == EQuestGraphResult::Applied);
	TestTrue(TEXT("a hidden step is shown when it is done"), Test.Shows(TEXT("pull")));

	TestEqual(TEXT("the reward waits for the timer"), Test.Listener->Count(TEXT("trophy 1 Bob")), 0);
	Test.Wait(3.f);
	TestEqual(TEXT("everyone is rewarded, 1"), Test.Listener->Count(TEXT("trophy 1 Ada")), 1);
	TestEqual(TEXT("everyone is rewarded, 2"), Test.Listener->Count(TEXT("trophy 1 Bob")), 1);
	TestEqual(TEXT("the quest is complete"), Test.Listener->Count(TEXT("night completed")), 1);
	return true;
}

QUEST_TEST(FQuestGraphSecretsTest, "Reuse.QuestGraph.SecretsStaySecret")
{
	FQuestTestWorld Test;
	APlayerState* Ada = Test.AddPlayer(TEXT("Ada"));
	APlayerState* Bob = Test.AddPlayer(TEXT("Bob"));
	Test.Quests->StartText(TestQuests, TEXT("test"));
	Test.Quests->SetFact(TEXT("power"), TEXT("true"));
	Test.Quests->RaiseEvent(TEXT("take_fuse"), Ada);

	const auto ShowsFact = [](const TArray<FQuestGraphFact>& Facts, FName Fact, FName Value)
	{ return Facts.ContainsByPredicate([=](const FQuestGraphFact& Mine) { return Mine.Fact == Fact && Mine.Value == Value; }); };
	TestTrue(TEXT("shared facts are shown"), ShowsFact(Test.Quests->Facts, TEXT("power"), TEXT("true")));
	TestEqual(TEXT("and nothing else"), Test.Quests->Facts.Num(), 1);
	const UQuestGraphPlayerComponent* OfAda = Ada->GetPlayerController()->FindComponentByClass<UQuestGraphPlayerComponent>();
	const UQuestGraphPlayerComponent* OfBob = Bob->GetPlayerController()->FindComponentByClass<UQuestGraphPlayerComponent>();
	if (!TestTrue(TEXT("players are given their component"), OfAda && OfBob))
	{
		return false;
	}
	TestTrue(TEXT("Ada sees the fuse"), ShowsFact(OfAda->Facts, TEXT("holds"), TEXT("fuse")));
	TestTrue(TEXT("Bob has none"), ShowsFact(OfBob->Facts, TEXT("holds"), TEXT("nothing")));
	return true;
}

QUEST_TEST(FQuestGraphClientTest, "Reuse.QuestGraph.ClientsAreRefused")
{
	FQuestTestWorld Test;
	APlayerState* Ada = Test.AddPlayer(TEXT("Ada"));
	Test.Quests->StartText(TestQuests, TEXT("test"));
	Test.GameState->BecomeClient();
	TestFalse(TEXT("start"), Test.Quests->StartText(TestQuests, TEXT("test")));
	TestTrue(TEXT("fact"), Test.Quests->SetFact(TEXT("power"), TEXT("true")) == EQuestGraphResult::NotServer);
	TestTrue(TEXT("event"), Test.Quests->RaiseEvent(TEXT("take_fuse"), Ada) == EQuestGraphResult::NotServer);
	TestFalse(TEXT("load"), Test.Quests->LoadQuests(TEXT("questgraph-save 1")));
	return true;
}

QUEST_TEST(FQuestGraphReturnTest, "Reuse.QuestGraph.PlayersComeBackToTheirPlace")
{
	FQuestTestWorld Test;
	Test.FitMap();
	APlayerState* Ada = Test.AddPlayer(TEXT("Ada"));
	Test.AddPlayer(TEXT("Bob"));
	Test.Quests->StartText(TestQuests, TEXT("test"));
	Test.Quests->SetFact(TEXT("power"), TEXT("true"));
	Test.Quests->RaiseEvent(TEXT("take_fuse"), Ada);
	const auto Holds = [&Test](const APlayerState* Who)
	{
		FQuestGraphFact Fact;
		return Test.Quests->GetFact(TEXT("holds"), Who, Fact) ? Fact.Value : FName();
	};

	Test.GameState->PlayerArray.Remove(Ada);
	Test.Quests->UpdateQuests();
	APlayerState* AdaAgain = Test.AddPlayer(TEXT("Ada"));
	Test.Quests->UpdateQuests();
	TestTrue(TEXT("a new connection finds the fuse"), Holds(AdaAgain) == FName(TEXT("fuse")));
	const UQuestGraphPlayerComponent* New = AdaAgain->GetPlayerController()->FindComponentByClass<UQuestGraphPlayerComponent>();
	TestTrue(TEXT("and is shown it"), New && New->Facts.ContainsByPredicate([](const FQuestGraphFact& Mine)
		{ return Mine.Value == FName(TEXT("fuse")); }));

	const FString Save = Test.Quests->SaveQuests();
	Test.Quests->StartText(TestQuests, TEXT("test"));
	TestTrue(TEXT("a fresh start"), Holds(AdaAgain) == FName(TEXT("nothing")));
	TestTrue(TEXT("the save loads"), Test.Quests->LoadQuests(Save));
	TestTrue(TEXT("the fuse is back"), Holds(AdaAgain) == FName(TEXT("fuse")));
	AddExpectedError(TEXT("This is not a save of quests"));
	Test.Quests->SetFact(TEXT("zone"), TEXT("altar"), AdaAgain);
	Test.Quests->RaiseEvent(TEXT("pull_lever"), AdaAgain);
	Test.Wait(1.f);
	const FString Holding = Test.Quests->SaveQuests(); // a second before the end
	const TArray<TObjectPtr<APlayerState>> All = Test.GameState->PlayerArray;
	Test.GameState->PlayerArray.Reset();
	TestTrue(TEXT("a save loads while nobody is here"), Test.Quests->LoadQuests(Holding));
	Test.Wait(20.f);
	TestEqual(TEXT("time stands still"), Test.Listener->Count(TEXT("night completed")), 0);
	Test.GameState->PlayerArray = All;
	Test.Quests->UpdateQuests();
	TestTrue(TEXT("and everyone is still known"), Holds(AdaAgain) == FName(TEXT("fuse")));
	Test.Wait(2.f);
	TestEqual(TEXT("then it goes on"), Test.Listener->Count(TEXT("night completed")), 1);

	TestFalse(TEXT("something else does not load"), Test.Quests->LoadQuests(TEXT("something else")));
	TestEqual(TEXT("the reward was given once"), Test.Listener->Count(TEXT("points 500 Ada")), 1);
	return true;
}

QUEST_TEST(FQuestGraphTriggerTest, "Reuse.QuestGraph.TriggersRaiseEvents")
{
	FQuestTestWorld Test;
	APlayerState* Ada = Test.AddPlayer(TEXT("Ada"));
	Test.Quests->StartText(TestQuests, TEXT("test"));
	Test.Quests->SetFact(TEXT("power"), TEXT("true"));

	UQuestGraphTriggerComponent* Trigger = Test.AddTrigger(TEXT("take_fuse"), false);
	TestTrue(TEXT("a trigger to walk into cannot be used"), Trigger->Use(Ada) == EQuestGraphResult::Invalid);
	Trigger->bInteraction = true;
	Trigger->Reach = 50.f;
	TestTrue(TEXT("using it raises the event"), Trigger->Use(Ada) == EQuestGraphResult::Applied);

	AActor* Visitor = Test.World->SpawnActor<AActor>();
	USceneComponent* Root = NewObject<USceneComponent>(Visitor);
	Visitor->SetRootComponent(Root);
	Root->RegisterComponent();
	Visitor->SetActorLocation(FVector(140.0, 0.0, 0.0));
	TestTrue(TEXT("40 cm from the box is near enough"), Trigger->IsInReach(Visitor));
	Visitor->SetActorLocation(FVector(140.0, 140.0, 0.0));
	TestFalse(TEXT("57 cm from its corner is not"), Trigger->IsInReach(Visitor));

	// A client names an event and a place. The server takes only what the player can reach, whatever the place is.
	UQuestGraphTriggerComponent* Next = Test.AddTrigger(TEXT("take_fuse"), true, NAME_None, NAME_None, FVector(300.0, 0.0, 0.0));
	Next->Reach = 50.f;
	Test.AddTrigger(TEXT("take_fuse"), true, NAME_None, NAME_None, FVector(9000.0, 0.0, 0.0));
	const auto Find = [Visitor](FName Event, double X) { return UQuestGraphTriggerComponent::FindToUse(Event, FVector(X, 0.0, 0.0), Visitor); };
	Visitor->SetActorLocation(FVector(150.0, 0.0, 0.0));
	TestTrue(TEXT("the one that was used"), Find(TEXT("take_fuse"), 0.0) == Trigger && Find(TEXT("take_fuse"), 300.0) == Next);
	TestTrue(TEXT("one out of reach is never found"), Find(TEXT("take_fuse"), 9000.0) == Next);
	TestTrue(TEXT("nor one for something else"), Find(TEXT("pull_lever"), 0.0) == nullptr && Find(NAME_None, 0.0) == nullptr);
	Visitor->SetActorLocation(FVector(0.0, 5000.0, 0.0));
	TestTrue(TEXT("nor any from far away"), Find(TEXT("take_fuse"), 0.0) == nullptr);
	return true;
}

QUEST_TEST(FQuestGraphMapTest, "Reuse.QuestGraph.SaysWhatTheMapLacks")
{
	FQuestTestWorld Test;
	Test.Quests->StartText(TestQuests, TEXT("test"));
	const auto Mentions = [&Test](const TCHAR* Word)
	{ return Test.Quests->CheckMap().ContainsByPredicate([Word](const FString& Mine) { return Mine.Contains(Word); }); };
	TestTrue(TEXT("nothing is on the map"), Mentions(TEXT("take_fuse")) && Mentions(TEXT("pull_lever")) && Mentions(TEXT("altar")));
	TestFalse(TEXT("what code raises needs no trigger"), Mentions(TEXT("pull_wrong_lever")));
	Test.AddTrigger(TEXT("take_fuse"), true);
	UQuestGraphTriggerComponent* Altar = Test.AddTrigger(TEXT("pull_lever"), true, TEXT("zone"), TEXT("altar"));
	TestEqual(TEXT("everything is there"), Test.Quests->CheckMap().Num(), 0);
	Altar->ValueInside = TEXT("alter");
	TestTrue(TEXT("a value that the file does not have"), Mentions(TEXT("did you mean altar?")));
	Altar->ValueInside = TEXT("altar");
	Altar->GetOwner()->Destroy();
	TestTrue(TEXT("a trigger that is gone does not count"), Mentions(TEXT("pull_lever")));
	return true;
}

QUEST_TEST(FQuestGraphOwedTest, "Reuse.QuestGraph.RewardsWaitForAbsentPlayers")
{
	FQuestTestWorld Test;
	APlayerState* Ada = Test.AddPlayer(TEXT("Ada"));
	APlayerState* Bob = Test.AddPlayer(TEXT("Bob"));
	Test.Quests->StartText(TestQuests, TEXT("test"));
	Test.Listener->ToSave = Test.Quests;
	Test.FitMap();
	Test.Quests->SetFact(TEXT("power"), TEXT("true"));
	Test.Quests->RaiseEvent(TEXT("take_fuse"), Ada);
	Test.Quests->SetFact(TEXT("zone"), TEXT("altar"), Ada);
	Test.Quests->RaiseEvent(TEXT("pull_lever"), Ada);
	Test.GameState->PlayerArray.Remove(Bob); // the connection is lost two seconds before the end
	Test.Wait(3.f);
	TestEqual(TEXT("Ada is rewarded"), Test.Listener->Count(TEXT("trophy 1 Ada")), 1);
	TestEqual(TEXT("Bob is not here"), Test.Listener->Count(TEXT("trophy 1 Bob")), 0);
	const FString Save = Test.Quests->SaveQuests();

	Test.Wait(GetDefault<UQuestGraphSettings>()->ReconnectSeconds + 5.f);
	Test.AddPlayer(TEXT("Bob"));
	Test.Quests->UpdateQuests();
	TestEqual(TEXT("the trophy has waited, although the place has not"), Test.Listener->Count(TEXT("trophy 1 Bob")), 1);

	TestTrue(TEXT("the save loads"), Test.Quests->LoadQuests(Save));
	TestEqual(TEXT("it owes the trophy too"), Test.Listener->Count(TEXT("trophy 1 Bob")), 2);
	TestEqual(TEXT("and nothing that was handed over before"), Test.Listener->Count(TEXT("trophy 1 Ada")), 1);
	TestTrue(TEXT("a save from the moment of the end loads"), Test.Quests->LoadQuests(Test.Listener->Save));
	TestEqual(TEXT("it was made before anybody had the trophy, 1"), Test.Listener->Count(TEXT("trophy 1 Ada")), 2);
	TestEqual(TEXT("it was made before anybody had the trophy, 2"), Test.Listener->Count(TEXT("trophy 1 Bob")), 3);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
