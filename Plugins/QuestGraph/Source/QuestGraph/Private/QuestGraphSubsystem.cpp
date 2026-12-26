#include "QuestGraphSubsystem.h"

#include "Core/QuestChecker.h"
#include "Core/QuestMap.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "QuestGraphComponent.h"
#include "QuestGraphSettings.h"
#include "QuestGraphText.h"
#include "QuestGraphTriggerComponent.h"

bool UQuestGraphSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UQuestGraphSubsystem::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	AGameStateBase* GameState = World.GetGameState();
	if (!GameState || World.GetNetMode() == NM_Client)
	{
		return;
	}
	UQuestGraphComponent* Quests = GameState->FindComponentByClass<UQuestGraphComponent>();
	if (!Quests && GetDefault<UQuestGraphSettings>()->bStartAutomatically &&
		FPaths::FileExists(UQuestGraphSettings::PathOf(UWorld::RemovePIEPrefix(World.GetMapName()))))
	{
		Quests = NewObject<UQuestGraphComponent>(GameState);
		Quests->RegisterComponent();
	}
	if (Quests)
	{
		Quests->StartOwnFile(); // now, so that actors can report facts from their BeginPlay on
	}
}

TArray<UQuestGraphTriggerComponent*> UQuestGraphSubsystem::GetTriggers() const
{
	TArray<UQuestGraphTriggerComponent*> Found;
	for (const TWeakObjectPtr<UQuestGraphTriggerComponent>& Mine : Triggers)
	{
		if (Mine.IsValid())
		{
			Found.Add(Mine.Get());
		}
	}
	return Found;
}

void UQuestGraphSubsystem::AddTrigger(UQuestGraphTriggerComponent* Trigger)
{
	Triggers.AddUnique(Trigger);
	if (UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(this))
	{
		Quests->CheckMapSoon();
	}
}

void UQuestGraphSubsystem::RemoveTrigger(UQuestGraphTriggerComponent* Trigger)
{
	Triggers.RemoveAll([Trigger](const TWeakObjectPtr<UQuestGraphTriggerComponent>& Mine) { return !Mine.IsValid() || Mine.Get() == Trigger; });
}

bool UQuestGraphSubsystem::CheckFile(const FString& Name, FString& Text)
{
	namespace Core = reuse::questgraph;
	std::string Source;
	if (!UQuestGraphSettings::ReadFile(Name, Source))
	{
		Text = FString::Printf(TEXT("%s:1:1: error: cannot read this file\n"), *UQuestGraphSettings::PathOf(Name));
		return false;
	}
	const Core::ParseResult Parsed = Core::Parse(Source);
	if (!Parsed.Quests)
	{
		Text.Reset();
		for (const Core::ParseError& Mistake : Parsed.Errors)
		{
			Text += FString::Printf(TEXT("%s.quest:%d:%d: error: %s\n"), *Name, Mistake.Line, Mistake.Column, *QuestGraph::ToFString(Mistake.Message));
		}
		return false;
	}
	Core::CheckOptions Options;
	Options.MaxStates = GetDefault<UQuestGraphSettings>()->CheckerStates;
	const Core::CheckReport Report = Core::Check(Parsed.Quests, Options);
	Text = QuestGraph::ToFString(Report.Text(*Parsed.Quests, std::string(TCHAR_TO_UTF8(*(Name + TEXT(".quest"))))));
	if (Report.Passed())
	{
		Text += TEXT("It takes for granted that the map and the game have:\n");
		for (const std::string& Need : Core::NeedsOf(*Parsed.Quests))
		{
			Text += TEXT("    ") + QuestGraph::ToFString(Need) + TEXT("\n");
		}
	}
	return Report.Passed();
}

#if !UE_BUILD_SHIPPING
namespace
{
void LogLines(const FString& Text)
{
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines);
	for (const FString& Line : Lines)
	{
		UE_LOG(LogQuestGraph, Display, TEXT("%s"), *Line);
	}
}

/** Runs a command on the quests of this world, or says that there are none. */
template <class F> FConsoleCommandWithWorldAndArgsDelegate OnQuests(F Body)
{
	return FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([Body](const TArray<FString>& Arguments, UWorld* World)
	{
		UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(World);
		LogLines(Quests ? Body(*Quests, Arguments, World->GetFirstPlayerController()) : FString(TEXT("No quests are running here.")));
	});
}

FString Answer(EQuestGraphResult Result) { return StaticEnum<EQuestGraphResult>()->GetNameStringByValue(int64(Result)); }

FAutoConsoleCommandWithWorldAndArgs CheckCommand(TEXT("QuestGraph.Check"),
	TEXT("Checks one quest file, or all of them if no name is given."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Arguments, UWorld*)
	{
		const TArray<FString> Names = Arguments.IsEmpty() ? UQuestGraphSettings::FindFiles() : Arguments;
		if (Names.IsEmpty())
		{
			LogLines(FString::Printf(TEXT("There are no quest files: %s"), *UQuestGraphSettings::PathOf(TEXT("*"))));
		}
		for (const FString& Name : Names)
		{
			FString Text;
			UQuestGraphSubsystem::CheckFile(Name, Text);
			LogLines(Text);
		}
	}));

FAutoConsoleCommandWithWorldAndArgs ShowCommand(TEXT("QuestGraph.Show"),
	TEXT("Server: where all quests, steps and facts stand, and what each running step waits for."),
	OnQuests([](UQuestGraphComponent& Quests, const TArray<FString>&, APlayerController*) { return Quests.Describe(); }));

FAutoConsoleCommandWithWorldAndArgs MapCommand(TEXT("QuestGraph.Map"),
	TEXT("Server: compares the quest file with the triggers that are on the map now."),
	OnQuests([](UQuestGraphComponent& Quests, const TArray<FString>&, APlayerController*)
	{
		const TArray<FString> Problems = Quests.CheckMap();
		return Problems.IsEmpty() ? FString(TEXT("The quest file and the triggers on the map fit together.")) :
			FString::Join(Problems, TEXT("\n"));
	}));

FAutoConsoleCommandWithWorldAndArgs ReloadCommand(TEXT("QuestGraph.Reload"),
	TEXT("Server: reads the quest file again and goes on from where the players are."),
	OnQuests([](UQuestGraphComponent& Quests, const TArray<FString>&, APlayerController*)
	{ return FString(Quests.ReloadFile() ? TEXT("reloaded") : TEXT("not reloaded")); }));

FAutoConsoleCommandWithWorldAndArgs RaiseCommand(TEXT("QuestGraph.Raise"),
	TEXT("Server: QuestGraph.Raise <event> raises it for the first player."),
	OnQuests([](UQuestGraphComponent& Quests, const TArray<FString>& Arguments, APlayerController* Player)
	{ return Arguments.Num() == 1 ? Answer(Quests.RaiseEvent(FName(*Arguments[0]), Player)) : FString(TEXT("Which event?")); }));

FAutoConsoleCommandWithWorldAndArgs SetCommand(TEXT("QuestGraph.Set"),
	TEXT("Server: QuestGraph.Set <world fact> <value> sets it, for the first player if it is a player fact."),
	OnQuests([](UQuestGraphComponent& Quests, const TArray<FString>& Arguments, APlayerController* Player)
	{
		return Arguments.Num() == 2 ? Answer(Quests.SetFact(FName(*Arguments[0]), FName(*Arguments[1]), Player)) :
			FString(TEXT("Which fact and value?"));
	}));
}
#endif
