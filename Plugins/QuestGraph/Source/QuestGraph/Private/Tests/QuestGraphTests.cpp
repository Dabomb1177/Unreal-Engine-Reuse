#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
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
event pull_wrong_lever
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
		GameState = World->SpawnActor<AGameStateBase>();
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
	AGameStateBase* GameState = nullptr;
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
	Test.GameState->SetRole(ROLE_SimulatedProxy);
	TestFalse(TEXT("start"), Test.Quests->StartText(TestQuests, TEXT("test")));
	TestTrue(TEXT("fact"), Test.Quests->SetFact(TEXT("power"), TEXT("true")) == EQuestGraphResult::NotServer);
	TestTrue(TEXT("event"), Test.Quests->RaiseEvent(TEXT("take_fuse"), Ada) == EQuestGraphResult::NotServer);
	TestFalse(TEXT("load"), Test.Quests->LoadQuests(TEXT("questgraph-save 1")));
	return true;
}

QUEST_TEST(FQuestGraphReturnTest, "Reuse.QuestGraph.PlayersComeBackToTheirPlace")
{
	FQuestTestWorld Test;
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
	const APlayerState* AdaAgain = Test.AddPlayer(TEXT("Ada"));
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

	AActor* Shelf = Test.World->SpawnActor<AActor>();
	UQuestGraphTriggerComponent* Trigger = NewObject<UQuestGraphTriggerComponent>(Shelf);
	Shelf->SetRootComponent(Trigger);
	Trigger->SetBoxExtent(FVector(100.0));
	Trigger->Event = TEXT("take_fuse");
	Trigger->RegisterComponent();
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
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
