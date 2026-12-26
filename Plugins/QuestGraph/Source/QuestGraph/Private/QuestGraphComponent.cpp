#include "QuestGraphComponent.h"

#include "Core/QuestChecker.h"
#include "Core/QuestMap.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/PlatformTime.h"
#include "Net/UnrealNetwork.h"
#include "QuestGraphPlayerComponent.h"
#include "QuestGraphSettings.h"
#include "QuestGraphSubsystem.h"
#include "QuestGraphText.h"
#include "QuestGraphTriggerComponent.h"

#include <bit>

namespace Core = reuse::questgraph;
using QuestGraph::ToCore;
using QuestGraph::ToFName;
using QuestGraph::ToFString;

static_assert(uint8(Core::Result::Applied) == uint8(EQuestGraphResult::Applied) &&
	uint8(Core::Result::NoEffect) == uint8(EQuestGraphResult::NoEffect) && uint8(Core::Result::NotNow) == uint8(EQuestGraphResult::NotNow) &&
	uint8(Core::Result::WrongWay) == uint8(EQuestGraphResult::WrongWay) &&
	uint8(Core::Result::NotWorldFact) == uint8(EQuestGraphResult::NotWorldFact) &&
	uint8(Core::Result::NoSuchPlayer) == uint8(EQuestGraphResult::NoSuchPlayer) &&
	uint8(Core::Result::Invalid) == uint8(EQuestGraphResult::Invalid));

namespace
{
constexpr double SecondsUntilMapCheck = 5.0; // so that everything on the map has begun play

UQuestGraphPlayerComponent* ComponentOf(const APlayerState* State)
{
	const APlayerController* Controller = State ? State->GetPlayerController() : nullptr;
	return Controller ? Controller->FindComponentByClass<UQuestGraphPlayerComponent>() : nullptr;
}

std::string TextOrNothing(FName Name) { return Name.IsNone() ? std::string() : ToCore(Name); }
}

UQuestGraphComponent::UQuestGraphComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	PrimaryComponentTick.TickInterval = 0.1f;
	SetIsReplicatedByDefault(true);
}

UQuestGraphComponent* UQuestGraphComponent::GetQuestGraph(const UObject* WorldContextObject)
{
	const UWorld* World = WorldContextObject ? WorldContextObject->GetWorld() : nullptr;
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	return GameState ? GameState->FindComponentByClass<UQuestGraphComponent>() : nullptr;
}

APlayerState* UQuestGraphComponent::FindPlayer(const AActor* Who)
{
	if (const APlayerState* State = Cast<APlayerState>(Who))
	{
		return const_cast<APlayerState*>(State);
	}
	if (const AController* Controller = Cast<AController>(Who))
	{
		return Controller->PlayerState;
	}
	const APawn* Pawn = Cast<APawn>(Who);
	Pawn = Pawn || !Who ? Pawn : Who->GetInstigator();
	return Pawn ? Pawn->GetPlayerState() : nullptr;
}

bool UQuestGraphComponent::IsServer() const { return GetOwner() && GetOwner()->HasAuthority(); }

const AGameStateBase* UQuestGraphComponent::GetGameState() const
{
	const AGameStateBase* Mine = GetOwner<AGameStateBase>();
	return Mine || !GetWorld() ? Mine : GetWorld()->GetGameState();
}

double UQuestGraphComponent::GetSeconds() const { return GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0; }

FString UQuestGraphComponent::GetPlayerKey(const APlayerState& Player) const
{
	return Player.GetUniqueId().IsValid() ? Player.GetUniqueId().ToString() : Player.GetPlayerName();
}

// ---------------------------------------------------------------------- starting

void UQuestGraphComponent::BeginPlay()
{
	Super::BeginPlay();
	StartOwnFile();
}

void UQuestGraphComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (IsServer())
	{
		ClearOwnFacts(); // a player who travels keeps the controller, and with it the component on it
	}
	Super::EndPlay(Reason);
}

void UQuestGraphComponent::StartOwnFile()
{
	if (IsServer() && !Program)
	{
		StartFile(QuestFile.IsEmpty() ? UWorld::RemovePIEPrefix(GetWorld()->GetMapName()) : QuestFile);
	}
}

bool UQuestGraphComponent::StartFile(const FString& Name)
{
	std::string Text;
	if (!IsServer())
	{
		return false;
	}
	if (!UQuestGraphSettings::ReadFile(Name, Text))
	{
		UE_LOG(LogQuestGraph, Warning, TEXT("There is no quest file %s"), *UQuestGraphSettings::PathOf(Name));
		return false;
	}
	if (!Adopt(Text, Name))
	{
		return false;
	}
	QuestFile = Name;
	UpdateQuests();
	return true;
}

bool UQuestGraphComponent::StartText(const FString& Text, const FString& Name)
{
	if (!IsServer() || !Adopt(std::string(TCHAR_TO_UTF8(*Text)), Name))
	{
		return false;
	}
	UpdateQuests();
	return true;
}

/** Leaves everything as it is if the text has mistakes. */
bool UQuestGraphComponent::Adopt(const std::string& Text, const FString& Name)
{
	const Core::ParseResult Parsed = Core::Parse(Text);
	for (const Core::ParseError& Mistake : Parsed.Errors)
	{
		UE_LOG(LogQuestGraph, Error, TEXT("%s.quest:%d:%d: error: %s"), *Name, Mistake.Line, Mistake.Column, *ToFString(Mistake.Message));
	}
	if (!Parsed.Quests)
	{
		return false;
	}
	ClearOwnFacts();
	Program = Parsed.Quests;
	Machine = Core::Machine();
	RunningName = Name;
	Members.Reset();
	EarlyFacts.Reset();
	Failures.Reset();
	Ready.Reset();
	Reported.Reset();
	Complained.Reset();
	bToldFull = bToldFew = bToldUnbound = false;
	bViewsStale = true;
	CheckMapSoon();
	SetComponentTickEnabled(true);
	return true;
}

bool UQuestGraphComponent::ReloadFile()
{
	const FString Save = SaveQuests();
	std::string Text;
	if (Save.IsEmpty())
	{
		return StartFile(QuestFile);
	}
	return UQuestGraphSettings::ReadFile(QuestFile, Text) && Adopt(Text, QuestFile) && LoadQuests(Save);
}

FString UQuestGraphComponent::SaveQuests()
{
	if (!IsServer() || !IsRunning())
	{
		return FString();
	}
	PassTime();
	Publish();
	// Called by a listener, this comes before some rewards have been handed over. The save owes them, then.
	Collect();
	Core::Machine Now = Machine;
	for (const FReadyReward& Mine : Ready)
	{
		Now.Keep(std::string(TCHAR_TO_UTF8(*Mine.Key)), Mine.Reward);
	}
	return ToFString(Now.Save());
}

bool UQuestGraphComponent::LoadQuests(const FString& Save)
{
	if (!IsServer() || !Program)
	{
		return false;
	}
	Core::Machine Loaded(Program, FPlatformTime::Cycles64());
	std::vector<std::string> Notes;
	if (!Loaded.Load(std::string(TCHAR_TO_UTF8(*Save)), Notes))
	{
		UE_LOG(LogQuestGraph, Warning, TEXT("This is not a save of quests"));
		return false;
	}
	for (const std::string& Note : Notes)
	{
		UE_LOG(LogQuestGraph, Warning, TEXT("%s, loading a save: %s"), *RunningName, *ToFString(Note));
	}
	Machine = MoveTemp(Loaded);
	SecondsAtZero = GetSeconds() - double(Machine.Get().NowMs) / 1000.0;
	EarlyFacts.Reset();
	Failures.Reset();
	Ready.Reset();
	Members.Reset();
	const UQuestGraphSettings* Settings = GetDefault<UQuestGraphSettings>();
	for (int32 Slot = 0; Slot < Core::MaxPlayers; ++Slot)
	{
		if (Machine.IsPresent(Slot) && Machine.KeyOf(Slot).empty())
		{
			Machine.RemovePlayer(Slot); // Nobody can prove to be this player.
		}
		else if (Machine.IsPresent(Slot))
		{
			FMember& Absent = Members.AddDefaulted_GetRef();
			Absent.Key = ToFString(Machine.KeyOf(Slot));
			Absent.Slot = Slot;
			Absent.LeavesAt = GetSeconds() + FMath::Max(Settings->ReconnectSeconds, Settings->SecondsAfterLoading);
		}
	}
	bViewsStale = true;
	UpdateQuests();
	return true;
}

// ---------------------------------------------------------------------- players

void UQuestGraphComponent::SyncPlayers()
{
	const AGameStateBase* GameState = GetGameState();
	if (!GameState || !Program)
	{
		return;
	}
	TArray<APlayerState*, TInlineAllocator<Core::MaxPlayers>> Here;
	for (APlayerState* State : GameState->PlayerArray)
	{
		if (IsValid(State) && !State->IsInactive() && !State->IsOnlyASpectator() &&
			(!State->IsABot() || GetDefault<UQuestGraphSettings>()->bCountBots))
		{
			Here.Add(State);
		}
	}
	const bool bBegins = !IsRunning();
	if (bBegins)
	{
		if (Here.Num() < Program->MinPlayers)
		{
			return;
		}
		Machine = Core::Machine(Program, FPlatformTime::Cycles64());
		SecondsAtZero = GetSeconds();
	}
	const double Now = GetSeconds();
	for (FMember& Mine : Members)
	{
		const bool bHere = Here.Contains(Mine.State.Get());
		Mine.LeavesAt = Mine.bHere && !bHere ? Now + GetDefault<UQuestGraphSettings>()->ReconnectSeconds : Mine.LeavesAt;
		bViewsStale |= Mine.bHere != bHere; // the clock may have stood still, and with it the times that clients see
		Mine.bHere = bHere;
	}
	for (APlayerState* State : Here)
	{
		if (!Members.ContainsByPredicate([State](const FMember& Mine) { return Mine.State.Get() == State; }))
		{
			Join(*State);
		}
		APlayerController* Controller = State->GetPlayerController();
		if (Controller && !Controller->FindComponentByClass<UQuestGraphPlayerComponent>())
		{
			NewObject<UQuestGraphPlayerComponent>(Controller)->RegisterComponent();
			bViewsStale = true;
		}
	}
	for (int32 I = Members.Num() - 1; I >= 0; --I)
	{
		if (!Members[I].bHere && Now >= Members[I].LeavesAt)
		{
			Leave(I);
		}
	}
	for (int32 I = 0; I < Members.Num() && Machine.NumKept() > 0; ++I)
	{
		const FMember& Mine = Members[I];
		for (const int Reward : Mine.bHere ? Machine.TakeKept(std::string(TCHAR_TO_UTF8(*Mine.Key))) : std::vector<int>())
		{
			Ready.Add(FReadyReward{Mine.State, Mine.Key, Reward});
			bViewsStale = true;
		}
	}
	if (bBegins)
	{
		const TArray<FEarlyFact> Early = MoveTemp(EarlyFacts);
		EarlyFacts.Reset();
		for (const FEarlyFact& Mine : Early)
		{
			if (!Mine.bNeedsPlayer || Mine.Player.IsValid())
			{
				SetFactNumber(Mine.Fact, Mine.Number, Mine.Player.Get());
			}
		}
	}

	// Triggers need to know who is behind a pawn, which is not yet decided when a pawn appears inside one.
	using FPawn = TWeakObjectPtr<APawn>;
	TArray<TPair<FPawn, FPawn>> Swaps;
	for (FMember& Mine : Members)
	{
		APawn* Pawn = Mine.bHere ? Mine.State->GetPawn() : nullptr;
		if (Pawn != Mine.Pawn.Get())
		{
			Swaps.Add(TPair<FPawn, FPawn>(Mine.Pawn, Pawn));
			Mine.Pawn = Pawn;
		}
	}
	for (const TPair<FPawn, FPawn>& Swap : Swaps)
	{
		UQuestGraphTriggerComponent::PawnTaken(Swap.Key.Get(), Swap.Value.Get());
	}
}

void UQuestGraphComponent::Join(APlayerState& State)
{
	const std::string Identity(TCHAR_TO_UTF8(*GetPlayerKey(State)));
	FString Key = ToFString(Core::Machine::CleanKey(Identity));
	const auto IsMine = [&Key](const FMember& Other) { return !Key.IsEmpty() && Other.Key.Equals(Key); };
	// Two players on one machine can have the same identity.
	for (int32 N = 2; Members.ContainsByPredicate([&](const FMember& Other) { return Other.bHere && IsMine(Other); }); ++N)
	{
		Key = ToFString(Core::Machine::CleanKey(Identity, N));
	}
	FMember* Mine = Members.FindByPredicate(IsMine);
	if (!Mine)
	{
		const int32 Slot = Machine.AddPlayer(std::string(TCHAR_TO_UTF8(*Key)));
		if (Slot == Core::None)
		{
			UE_CLOG(!bToldFull, LogQuestGraph, Error, TEXT("Quests have room for %d players. Further players do not take part."),
				Core::MaxPlayers);
			bToldFull = true;
			return;
		}
		Mine = &Members.AddDefaulted_GetRef();
		Mine->Key = Key;
		Mine->Slot = Slot;
		if (Members.Num() > Program->MaxParty)
		{
			UE_LOG(LogQuestGraph, Warning, TEXT("%s is made for up to %d players, and %d are here. The checker has not tried that."),
				*RunningName, Program->MaxParty, Members.Num());
		}
	}
	Mine->State = &State;
	Mine->Pawn = nullptr;
	Mine->bHere = true;
	bViewsStale = true; // also for someone who is back: the new connection has seen nothing yet
}

void UQuestGraphComponent::Leave(int32 Member)
{
	const int32 Slot = Members[Member].Slot;
	Machine.RemovePlayer(Slot);
	Collect(); // while it is still known who had this slot
	Members.RemoveAt(Member);
	bViewsStale = true;
	if (!bToldFew && !Members.IsEmpty() && Members.Num() < Program->MinPlayers)
	{
		UE_LOG(LogQuestGraph, Warning, TEXT("%s is made for %d players or more, and only %d are left. The checker has not tried that."),
			*RunningName, Program->MinPlayers, Members.Num());
		bToldFew = true;
	}
}

void UQuestGraphComponent::ClearOwnFacts()
{
	for (const FMember& Mine : Members)
	{
		if (UQuestGraphPlayerComponent* Component = ComponentOf(Mine.State.Get()))
		{
			Component->ShowFacts({});
		}
	}
}

int32 UQuestGraphComponent::FindSlot(const AActor* Who)
{
	const APlayerState* State = FindPlayer(Who);
	if (!State)
	{
		return Core::None;
	}
	const auto IsMine = [State](const FMember& Mine) { return Mine.State.Get() == State; };
	if (!Members.ContainsByPredicate(IsMine))
	{
		SyncPlayers();
	}
	const FMember* Mine = Members.FindByPredicate(IsMine);
	return Mine ? Mine->Slot : int32(Core::None);
}

// ---------------------------------------------------------------------- what the game reports

void UQuestGraphComponent::PassTime()
{
	if (!Members.ContainsByPredicate([](const FMember& Mine) { return Mine.bHere; }))
	{
		// Time stands still while nobody is here, for example while the players of a save are still loading the map.
		SecondsAtZero = GetSeconds() - double(IsRunning() ? Machine.Get().NowMs : 0) / 1000.0;
	}
	const int64 Now = int64((GetSeconds() - SecondsAtZero) * 1000.0);
	if (IsRunning() && !Machine.Advance(Now))
	{
		UE_LOG(LogQuestGraph, Error, TEXT("%s: timers run out faster than time passes"), *RunningName);
	}
	bViewsStale |= Machine.Changed();
}

void UQuestGraphComponent::UpdateQuests()
{
	if (IsServer())
	{
		PassTime();
		SyncPlayers();
		Publish();
		WarnAboutMap();
	}
}

void UQuestGraphComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	UpdateQuests();
}

EQuestGraphResult UQuestGraphComponent::Finish(Core::Result Result)
{
	bViewsStale |= Machine.Changed();
	Publish();
	return EQuestGraphResult(Result);
}

EQuestGraphResult UQuestGraphComponent::RaiseEvent(FName Event, AActor* Who)
{
	if (!IsServer())
	{
		return EQuestGraphResult::NotServer;
	}
	if (!Program)
	{
		return EQuestGraphResult::NotRunning;
	}
	const int32 Index = Program->FindEvent(ToCore(Event));
	if (Index == Core::None)
	{
		if (!Complained.Contains(Event.ToString()))
		{
			Complained.Add(Event.ToString());
			UE_LOG(LogQuestGraph, Warning, TEXT("%s has no event %s"), *RunningName, *Event.ToString());
		}
		return EQuestGraphResult::Invalid;
	}
	Reported.Add(Event);
	PassTime();
	const int32 Slot = Program->Events[Index].bWorld ? int32(Core::None) : FindSlot(Who);
	return IsRunning() ? Finish(Machine.Raise(Index, Slot)) : EQuestGraphResult::NotRunning;
}

EQuestGraphResult UQuestGraphComponent::SetFact(FName Fact, FName Value, AActor* Who)
{
	const int32 Index = IsServer() && Program ? Program->FindFact(ToCore(Fact)) : int32(Core::None);
	int32 Number = 0;
	if (Index != Core::None && !Program->ParseValue(Index, ToCore(Value), Number))
	{
		UE_LOG(LogQuestGraph, Warning, TEXT("%s: fact %s cannot be %s"), *RunningName, *Fact.ToString(), *Value.ToString());
		return EQuestGraphResult::Invalid;
	}
	return Write(Fact, Index, Number, Who);
}

EQuestGraphResult UQuestGraphComponent::SetFactNumber(FName Fact, int32 Number, AActor* Who)
{
	return Write(Fact, IsServer() && Program ? Program->FindFact(ToCore(Fact)) : int32(Core::None), Number, Who);
}

EQuestGraphResult UQuestGraphComponent::Write(FName Fact, int32 Index, int32 Number, AActor* Who)
{
	if (!IsServer())
	{
		return EQuestGraphResult::NotServer;
	}
	if (!Program)
	{
		return EQuestGraphResult::NotRunning;
	}
	if (Index == Core::None)
	{
		if (!Complained.Contains(Fact.ToString()))
		{
			Complained.Add(Fact.ToString());
			UE_LOG(LogQuestGraph, Warning, TEXT("%s has no fact %s"), *RunningName, *Fact.ToString());
		}
		return EQuestGraphResult::Invalid;
	}
	const bool bPlayer = Program->Facts[Index].bPlayer;
	Reported.Add(Fact);
	PassTime();
	const int32 Slot = bPlayer ? FindSlot(Who) : int32(Core::None);
	if (IsRunning())
	{
		return Finish(Machine.SetFact(Index, Slot, Number));
	}
	// A door may open or the power come on while the first players are still loading.
	const TWeakObjectPtr<APlayerState> Player = bPlayer ? FindPlayer(Who) : nullptr;
	FEarlyFact* Early = EarlyFacts.FindByPredicate([&](const FEarlyFact& Mine) { return Mine.Fact == Fact && Mine.Player == Player; });
	Early = Early ? Early : &EarlyFacts.AddDefaulted_GetRef();
	Early->Fact = Fact;
	Early->Number = Number;
	Early->bNeedsPlayer = bPlayer;
	Early->Player = Player;
	return EQuestGraphResult::NotRunning;
}

// ---------------------------------------------------------------------- what everyone sees

/** Takes what the quests have done since last time out of the machine. */
void UQuestGraphComponent::Collect()
{
	for (const Core::Output& Mine : Machine.TakeOutputs())
	{
		if (Mine.Kind == Core::Output::What::StepFailed)
		{
			const Core::Step& Step = Program->Steps[Mine.Index];
			if (!Step.bHidden)
			{
				Failures.Add(FFailure{ToFName(Program->Quests[Step.Quest].Name), ToFName(Step.Name)});
			}
		}
		else if (Mine.Kind == Core::Output::What::Endless)
		{
			UE_LOG(LogQuestGraph, Error, TEXT("%s: quest %s and others keep changing each other. Run the checker on it."), *RunningName,
				*ToFString(Program->Quests[Mine.Index].Name));
		}
		else if (Mine.Kind == Core::Output::What::Reward)
		{
			const FMember* To = Members.FindByPredicate([&Mine](const FMember& Other) { return Other.Slot == Mine.Slot; });
			if (To && To->bHere)
			{
				Ready.Add(FReadyReward{To->State, To->Key, Mine.Index});
			}
			else if (To)
			{
				Machine.Keep(std::string(TCHAR_TO_UTF8(*To->Key)), Mine.Index);
			}
		}
	}
}

void UQuestGraphComponent::Publish()
{
	// A listener may raise the next event. That is applied at once and told after what is being told now.
	if (bPublishing || !Program)
	{
		return;
	}
	bPublishing = true;
	for (int32 Round = 0; Round < 100 && bViewsStale; ++Round)
	{
		bViewsStale = false;
		Collect();
		const TArray<FFailure> Failed = MoveTemp(Failures);
		Failures.Reset();
		UpdateViews();
		for (const FFailure& Mine : Failed)
		{
			MulticastStepFailed(Mine.Quest, Mine.Step);
		}
		HandOver();
	}
	bPublishing = false;
}

void UQuestGraphComponent::HandOver()
{
	// One at a time, because a listener may save, and what is still in Ready then belongs in the save.
	while (!Ready.IsEmpty())
	{
		const FReadyReward Mine = Ready[0];
		Ready.RemoveAt(0);
		const Core::Reward& Reward = Program->Rewards[Mine.Reward];
		const FName Name = ToFName(Reward.Name), Quest = ToFName(Program->Quests[Reward.Quest].Name);
		const int32 Amount = Reward.Amount == 0 ? 1 : Reward.Amount;
		if (!Mine.To.IsValid())
		{
			Machine.Keep(std::string(TCHAR_TO_UTF8(*Mine.Key)), Mine.Reward);
			continue;
		}
		if (!OnReward.IsBound() && !bToldUnbound)
		{
			UE_LOG(LogQuestGraph, Warning, TEXT("%s gives %s to %s, but nothing is bound to OnReward, so nobody gets anything."), *RunningName,
				*Name.ToString(), *Mine.To->GetPlayerName());
			bToldUnbound = true;
		}
		if (UQuestGraphPlayerComponent* Component = ComponentOf(Mine.To.Get()))
		{
			Component->ClientReward(Name, Amount, Quest);
		}
		OnReward.Broadcast(Name, Amount, Mine.To.Get(), Quest);
	}
}

FQuestGraphFact UQuestGraphComponent::ViewOf(int32 Fact, int32 Slot) const
{
	const Core::Fact& Mine = Program->Facts[Fact];
	FQuestGraphFact View;
	View.Fact = ToFName(Mine.Name);
	View.Label = ToFString(Mine.Label);
	View.Number = Machine.Value(Fact, Slot);
	View.Value = ToFName(Program->ValueText(Fact, View.Number));
	return View;
}

void UQuestGraphComponent::UpdateViews()
{
	TArray<FQuestGraphQuest> NewQuests;
	TArray<FQuestGraphFact> NewFacts;
	TArray<FQuestGraphStep> NewSteps;
	if (IsRunning())
	{
		const Core::State& Now = Machine.Get();
		for (int32 Q = 0; Q < int32(Program->Quests.size()); ++Q)
		{
			const Core::Quest& Quest = Program->Quests[Q];
			if (Now.Runs[Q] == 0)
			{
				continue;
			}
			FQuestGraphQuest& View = NewQuests.AddDefaulted_GetRef();
			View.Quest = ToFName(Quest.Name);
			View.Title = ToFString(Quest.Title);
			View.Runs = Now.Runs[Q];
			View.Status = Now.Quests[Q] == Core::QuestStatus::Completed ? EQuestGraphStatus::Completed :
				Now.Quests[Q] == Core::QuestStatus::Failed ? EQuestGraphStatus::Failed : EQuestGraphStatus::Active;

			for (int32 I = Quest.FirstStep; I < Quest.FirstStep + Quest.NumSteps; ++I)
			{
				const Core::Step& Step = Program->Steps[I];
				const bool bDone = Now.Steps[I] == Core::StepStatus::Done;
				if (!bDone && (Now.Steps[I] != Core::StepStatus::Running || Step.bHidden))
				{
					continue;
				}
				FQuestGraphStep& Item = NewSteps.AddDefaulted_GetRef();
				Item.Quest = View.Quest;
				Item.Step = ToFName(Step.Name);
				Item.Title = ToFString(Step.Title);
				Item.Status = bDone ? EQuestGraphStepStatus::Done : EQuestGraphStepStatus::Running;
				Item.bOptional = Step.bOptional;
				Item.Goal = Step.Crowd > 0 ? FMath::Max(1, Machine.CrowdNeeded(I)) : Step.Times;
				Item.Progress = bDone ? Item.Goal : Step.Crowd > 0 ? std::popcount(Now.Crowds[I]) : Now.Counts[I];
				const int64 Main = Machine.DeadlineOf(I, false), Window = Machine.DeadlineOf(I, true);
				const int64 Ends = Main == Core::TimerOff || (Window != Core::TimerOff && Window < Main) ? Window : Main;
				Item.EndTime = Ends == Core::TimerOff ? 0.0 : SecondsAtZero + double(Ends) / 1000.0;
			}
		}
		for (const int Fact : Program->SharedFacts)
		{
			if (!Program->Facts[Fact].bSecret)
			{
				NewFacts.Add(ViewOf(Fact, Core::None));
			}
		}
	}

	const TArray<FQuestGraphQuest> OldQuests = MoveTemp(Quests);
	const TArray<FQuestGraphFact> OldFacts = MoveTemp(Facts);
	const TArray<FQuestGraphStep> OldSteps = MoveTemp(Steps);
	Quests = MoveTemp(NewQuests);
	Facts = MoveTemp(NewFacts);
	Steps = MoveTemp(NewSteps);

	using FOwnFacts = TPair<TWeakObjectPtr<UQuestGraphPlayerComponent>, TArray<FQuestGraphFact>>;
	TArray<FOwnFacts> Own;
	for (const FMember& Mine : Members)
	{
		if (UQuestGraphPlayerComponent* Component = Mine.bHere ? ComponentOf(Mine.State.Get()) : nullptr)
		{
			FOwnFacts& New = Own.AddDefaulted_GetRef();
			New.Key = Component;
			for (const int Fact : Program->PrivateFacts)
			{
				if (!Program->Facts[Fact].bSecret)
				{
					New.Value.Add(ViewOf(Fact, Mine.Slot));
				}
			}
		}
	}

	// Listeners may do anything, so everything above is finished first.
	Announce(OldQuests);
	Announce(OldFacts);
	Announce(OldSteps);
	for (const FOwnFacts& Mine : Own)
	{
		if (Mine.Key.IsValid())
		{
			Mine.Key->ShowFacts(Mine.Value);
		}
	}
}

void UQuestGraphComponent::Announce(const TArray<FQuestGraphQuest>& Old)
{
	const TArray<FQuestGraphQuest> New = Quests;
	for (const FQuestGraphQuest& Mine : New)
	{
		if (!Old.Contains(Mine))
		{
			OnQuestChanged.Broadcast(Mine);
		}
	}
}

void UQuestGraphComponent::Announce(const TArray<FQuestGraphFact>& Old)
{
	const TArray<FQuestGraphFact> New = Facts;
	for (const FQuestGraphFact& Mine : New)
	{
		if (!Old.Contains(Mine))
		{
			OnFactChanged.Broadcast(Mine);
		}
	}
}

void UQuestGraphComponent::Announce(const TArray<FQuestGraphStep>& Old)
{
	const TArray<FQuestGraphStep> New = Steps;
	for (FQuestGraphStep Before : Old)
	{
		if (!New.ContainsByPredicate([&](const FQuestGraphStep& Mine) { return Mine.Quest == Before.Quest && Mine.Step == Before.Step; }))
		{
			Before.Status = EQuestGraphStepStatus::Gone;
			Before.EndTime = 0;
			OnStepChanged.Broadcast(Before);
		}
	}
	for (const FQuestGraphStep& Mine : New)
	{
		if (!Old.Contains(Mine))
		{
			OnStepChanged.Broadcast(Mine);
		}
	}
}

void UQuestGraphComponent::MulticastStepFailed_Implementation(FName Quest, FName Step) { OnStepFailed.Broadcast(Quest, Step); }

double UQuestGraphComponent::GetSecondsLeft(const FQuestGraphStep& Step) const
{
	const AGameStateBase* GameState = GetGameState();
	return Step.EndTime > 0 && GameState ? FMath::Max(0.0, Step.EndTime - GameState->GetServerWorldTimeSeconds()) : 0.0;
}

bool UQuestGraphComponent::GetFact(FName Fact, const AActor* Who, FQuestGraphFact& Value) const
{
	const auto IsMine = [Fact](const FQuestGraphFact& Mine) { return Mine.Fact == Fact; };
	const APlayerState* Player = FindPlayer(Who);
	if (IsServer())
	{
		const int32 Index = IsRunning() ? Program->FindFact(ToCore(Fact)) : int32(Core::None);
		const FMember* Member = Members.FindByPredicate([Player](const FMember& Mine) { return Player && Mine.State.Get() == Player; });
		if (Index == Core::None || (Program->Facts[Index].bPlayer && !Member))
		{
			return false;
		}
		Value = ViewOf(Index, Program->Facts[Index].bPlayer ? Member->Slot : int32(Core::None));
		return true;
	}
	const FQuestGraphFact* Found = Facts.FindByPredicate(IsMine);
	const UQuestGraphPlayerComponent* Component = ComponentOf(Player);
	Found = Found || !Component ? Found : Component->Facts.FindByPredicate(IsMine);
	Value = Found ? *Found : FQuestGraphFact();
	return Found != nullptr;
}

// ---------------------------------------------------------------------- help

FString UQuestGraphComponent::GetHint(FName Quest, int32 Level)
{
	const int32 Index = IsServer() && IsRunning() ? Program->FindQuest(ToCore(Quest)) : int32(Core::None);
	if (Index == Core::None)
	{
		return FString();
	}
	PassTime();
	const FString Hint = ToFString(Core::MakeHint(Machine, Index, Level, GetDefault<UQuestGraphSettings>()->HintStates));
	Publish();
	return Hint;
}

TArray<FString> UQuestGraphComponent::Explain(FName Quest, FName Step)
{
	const int32 Parent = IsServer() && IsRunning() ? Program->FindQuest(ToCore(Quest)) : int32(Core::None);
	const int32 Index = Parent == Core::None ? int32(Core::None) : Program->FindStep(Parent, ToCore(Step));
	TArray<FString> Reasons;
	if (Index != Core::None)
	{
		for (const std::string& Reason : Machine.Explain(Index))
		{
			Reasons.Add(ToFString(Reason));
		}
	}
	return Reasons;
}

void UQuestGraphComponent::CheckMapSoon()
{
	bMapUnchecked = true;
	MapCheckAt = GetSeconds() + SecondsUntilMapCheck;
}

TArray<FString> UQuestGraphComponent::CheckMap() const
{
	TArray<FString> Problems;
	const UQuestGraphSubsystem* Subsystem = GetWorld() ? GetWorld()->GetSubsystem<UQuestGraphSubsystem>() : nullptr;
	if (!IsServer() || !Program || !Subsystem)
	{
		return Problems;
	}
	std::vector<Core::MapTrigger> Triggers;
	for (const UQuestGraphTriggerComponent* Mine : Subsystem->GetTriggers())
	{
		Core::MapTrigger New;
		New.Name = std::string(TCHAR_TO_UTF8(*(Mine->GetOwner() ? Mine->GetOwner()->GetActorNameOrLabel() : Mine->GetName())));
		New.Event = TextOrNothing(Mine->Event);
		New.Fact = TextOrNothing(Mine->Fact);
		New.Inside = TextOrNothing(Mine->ValueInside);
		New.Outside = TextOrNothing(Mine->ValueOutside);
		Triggers.push_back(New);
	}
	for (const std::string& Problem : Core::CompareMap(*Program, Triggers))
	{
		Problems.Add(ToFString(Problem));
	}
	return Problems;
}

void UQuestGraphComponent::WarnAboutMap()
{
	if (!bMapUnchecked || !Program || GetSeconds() < MapCheckAt)
	{
		return;
	}
	bMapUnchecked = false;
	bool bAny = false;
	for (const FString& Problem : CheckMap())
	{
		if (!Complained.Contains(Problem))
		{
			Complained.Add(Problem);
			UE_LOG(LogQuestGraph, Warning, TEXT("%s.quest does not fit the map: %s"), *RunningName, *Problem);
			bAny = true;
		}
	}
	UE_CLOG(bAny, LogQuestGraph, Warning,
		TEXT("The quests may be impossible to finish on this map, although the checker passes the file. If a part of the map was not loaded yet, enter QuestGraph.Map in the console when it is."));
}

FString UQuestGraphComponent::Describe()
{
	if (!IsServer())
	{
		return TEXT("Only the server knows where the quests stand.");
	}
	if (!Program)
	{
		return TEXT("No quest file is running.");
	}
	FString Text = FString::Printf(TEXT("%s.quest, %d players\n"), *RunningName, Members.Num());
	if (!IsRunning())
	{
		return Text + FString::Printf(TEXT("It begins when %d players are here.\n"), Program->MinPlayers);
	}
	static const TCHAR* const QuestWords[] = {TEXT("waiting"), TEXT("active"), TEXT("completed"), TEXT("failed")};
	static const TCHAR* const StepWords[] = {TEXT("open"), TEXT("running"), TEXT("done"), TEXT("skipped"), TEXT("closed")};
	const Core::State& Now = Machine.Get();
	for (int32 Q = 0; Q < int32(Program->Quests.size()); ++Q)
	{
		const Core::Quest& Quest = Program->Quests[Q];
		Text += FString::Printf(TEXT("quest %s: %s"), *ToFString(Quest.Name), QuestWords[uint8(Now.Quests[Q])]);
		if (Now.Quests[Q] == Core::QuestStatus::Active)
		{
			const Core::Outlook::Answer Answer = Core::LookAhead(Machine, Q, GetDefault<UQuestGraphSettings>()->HintStates).CanFinish;
			Text += Answer == Core::Outlook::Answer::Yes ? TEXT(", can be finished") :
				Answer == Core::Outlook::Answer::No ? TEXT(", CANNOT BE FINISHED ANY MORE") : TEXT(", too large to tell whether it can be finished");
		}
		Text += TEXT("\n");
		for (int32 I = Quest.FirstStep; I < Quest.FirstStep + Quest.NumSteps && Now.Runs[Q] > 0; ++I)
		{
			Text += FString::Printf(TEXT("  step %s: %s\n"), *ToFString(Program->Steps[I].Name), StepWords[uint8(Now.Steps[I])]);
			if (Now.Steps[I] == Core::StepStatus::Running)
			{
				for (const std::string& Reason : Machine.Explain(I))
				{
					Text += TEXT("    ") + ToFString(Reason) + TEXT("\n");
				}
			}
		}
	}
	const auto Add = [&](int32 Fact, int32 Slot, const FString& Owner)
	{
		const FQuestGraphFact View = ViewOf(Fact, Slot);
		Text += FString::Printf(TEXT("fact %s%s = %s\n"), *Owner, *View.Fact.ToString(), *View.Value.ToString());
	};
	for (const int Fact : Program->SharedFacts)
	{
		Add(Fact, Core::None, FString());
	}
	for (const FMember& Mine : Members)
	{
		const APlayerState* State = Mine.State.Get();
		for (const int Fact : Program->PrivateFacts)
		{
			Add(Fact, Mine.Slot, (State ? State->GetPlayerName() : FString(TEXT("absent player"))) + TEXT("."));
		}
	}
	TArray<FString> Silent;
	for (const Core::Event& Mine : Program->Events)
	{
		if (!Mine.bBuiltIn && !Mine.Listeners.empty() && !Reported.Contains(ToFName(Mine.Name)))
		{
			Silent.Add(ToFString(Mine.Name));
		}
	}
	for (const Core::Fact& Mine : Program->Facts)
	{
		if (Mine.bWorld && !Reported.Contains(ToFName(Mine.Name)))
		{
			Silent.Add(ToFString(Mine.Name));
		}
	}
	return Text + (Silent.IsEmpty() ? FString(TEXT("The game has used every event and world fact at least once.\n")) :
		TEXT("The game has not used these events and world facts yet: ") + FString::Join(Silent, TEXT(", ")) + TEXT("\n"));
}

void UQuestGraphComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UQuestGraphComponent, Quests);
	DOREPLIFETIME(UQuestGraphComponent, Facts);
	DOREPLIFETIME(UQuestGraphComponent, Steps);
}
