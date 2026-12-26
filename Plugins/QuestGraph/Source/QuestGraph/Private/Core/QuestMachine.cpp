#include "Core/QuestMachine.h"

#include <algorithm>
#include <bit>

namespace reuse::questgraph
{
namespace
{
constexpr std::size_t MaxKeyBytes = 128;
constexpr std::size_t MaxKept = 1024;

std::size_t At(int Index) { return std::size_t(Index); }

bool Compare(std::int64_t A, Cmp How, std::int64_t B)
{
	switch (How)
	{
	case Cmp::Eq: return A == B;
	case Cmp::Ne: return A != B;
	case Cmp::Lt: return A < B;
	case Cmp::Le: return A <= B;
	case Cmp::Gt: return A > B;
	default: return A >= B;
	}
}

/** Every number this way of counting visits comes exactly once in 2^64 steps (SplitMix64). */
std::uint64_t NextRandom(std::uint64_t& Seed)
{
	std::uint64_t Z = Seed += 0x9E3779B97F4A7C15ULL;
	Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBULL;
	return Z ^ (Z >> 31);
}

std::string Spoken(const std::string& Label, std::string Name)
{
	std::replace(Name.begin(), Name.end(), '_', ' ');
	return Label.empty() ? Name : Label;
}

std::string Seconds(std::int64_t Ms) { return std::to_string((Ms + 999) / 1000) + " s"; }
}

Machine::Machine(std::shared_ptr<const Program> Quests, std::uint64_t Seed) : P(std::move(Quests))
{
	if (P)
	{
		S = Fresh(*P);
		S.Random = Seed;
		Marked.assign(P->Units.size() / 64 + 1, 0);
		Restart();
	}
}

State Machine::Fresh(const Program& Quests)
{
	State New;
	for (const int F : Quests.SharedFacts)
	{
		New.Shared.push_back(Quests.Facts[At(F)].Default);
	}
	for (int Slot = 0; Slot < MaxPlayers; ++Slot)
	{
		for (const int F : Quests.PrivateFacts)
		{
			New.Private.push_back(Quests.Facts[At(F)].Default);
		}
	}
	New.Quests.assign(Quests.Quests.size(), QuestStatus::Waiting);
	New.Runs.assign(Quests.Quests.size(), 0);
	New.Steps.assign(Quests.Steps.size(), StepStatus::Open);
	New.Counts.assign(Quests.Steps.size(), 0);
	New.Crowds.assign(Quests.Steps.size(), 0);
	New.Deadlines.assign(Quests.Steps.size() * 2, TimerOff);
	New.Given.assign(Quests.Rewards.size(), 0);
	return New;
}

void Machine::Restart()
{
	Begin();
	for (int U = 0; U < int(P->Units.size()); ++U)
	{
		Mark(U);
	}
	Settle();
}

// ---------------------------------------------------------------------- what the game calls

void Machine::Begin()
{
	bChanged = bEndless = false;
	HeldBackRewards.clear();
}

std::string Machine::CleanKey(std::string_view RawKey, int Number)
{
	const std::string Ending = Number > 1 ? "#" + std::to_string(Number) : "";
	const std::size_t Most = MaxKeyBytes - Ending.size();
	std::string Key;
	for (const char C : RawKey)
	{
		// A character of several bytes is left out as a whole when it does not fit.
		const bool bStarts = (C & 0xC0) != 0x80;
		const std::size_t Bytes = (C & 0x80) == 0 ? 1 : (C & 0xE0) == 0xC0 ? 2 : (C & 0xF0) == 0xE0 ? 3 : 4;
		if (bStarts && Key.size() + Bytes > Most)
		{
			break;
		}
		if (static_cast<unsigned char>(C) >= ' ' && C != '"' && C != '\\' && Key.size() < Most)
		{
			Key += C;
		}
	}
	return Key + Ending;
}

void Machine::Keep(std::string_view RawKey, int Reward)
{
	const std::string Key = CleanKey(RawKey);
	if (P && !Key.empty() && Reward >= 0 && Reward < int(P->Rewards.size()))
	{
		if (KeptRewards.size() >= MaxKept)
		{
			KeptRewards.erase(KeptRewards.begin());
		}
		KeptRewards.push_back({Key, Reward});
	}
}

std::vector<int> Machine::TakeKept(std::string_view RawKey)
{
	std::vector<int> Taken;
	if (KeptRewards.empty())
	{
		return Taken;
	}
	const std::string Key = CleanKey(RawKey);
	for (const Kept& Mine : KeptRewards)
	{
		if (Mine.Key == Key)
		{
			Taken.push_back(Mine.Reward);
		}
	}
	std::erase_if(KeptRewards, [&](const Kept& Mine) { return Mine.Key == Key; });
	return Taken;
}

int Machine::AddPlayer(std::string_view RawKey)
{
	const std::string Key = CleanKey(RawKey);
	int Slot = None;
	for (int I = MaxPlayers - 1; I >= 0; --I)
	{
		if (!IsPresent(I))
		{
			Slot = I;
		}
		else if (!Key.empty() && Keys[At(I)] == Key)
		{
			return I;
		}
	}
	if (!P || Slot == None)
	{
		return None;
	}
	Begin();
	bChanged = true;
	Keys[At(Slot)] = Key;
	S.Present |= 1u << Slot;
	const auto Known = std::find_if(Left.begin(), Left.end(), [&](const Absent& A) { return !Key.empty() && A.Key == Key; });
	if (Known != Left.end())
	{
		for (const int Reward : Known->Given)
		{
			S.Given[At(Reward)] |= 1u << Slot;
		}
		Left.erase(Known);
	}
	Mark(P->PlayerReaders);
	RaiseUnguarded(P->EventJoined, Slot);
	Settle();
	return Slot;
}

bool Machine::RemovePlayer(int Slot)
{
	if (!P || !IsPresent(Slot))
	{
		return false;
	}
	Begin();
	bChanged = true;
	RaiseUnguarded(P->EventLeft, Slot);
	Settle();
	const bool bWasEndless = bEndless;

	const std::uint32_t Bit = 1u << Slot;
	Absent Memory{Keys[At(Slot)], {}};
	for (std::size_t R = 0; R < S.Given.size(); ++R)
	{
		if (S.Given[R] & Bit)
		{
			Memory.Given.push_back(int(R));
			S.Given[R] &= ~Bit;
		}
	}
	if (!Memory.Key.empty() && !Memory.Given.empty())
	{
		if (Left.size() >= MaxRemembered)
		{
			Left.erase(Left.begin());
		}
		Left.push_back(std::move(Memory));
	}
	Keys[At(Slot)].clear();
	S.Present &= ~Bit;
	for (const int F : P->PrivateFacts)
	{
		S.Private[At(Slot * P->NumPrivate + P->Facts[At(F)].Index)] = P->Facts[At(F)].Default;
	}
	for (std::size_t I = 0; I < S.Crowds.size(); ++I)
	{
		if (S.Crowds[I] & Bit)
		{
			S.Crowds[I] &= ~Bit;
			if (S.Crowds[I] == 0)
			{
				S.Deadlines[I * 2 + 1] = TimerOff;
			}
			Emit(Output::What::Step, int(I));
		}
	}
	Mark(P->PlayerReaders);
	Settle();
	bEndless |= bWasEndless;
	return true;
}

Result Machine::Raise(int Event, int Slot)
{
	if (!P || Event < 0 || Event >= int(P->Events.size()) || P->Events[At(Event)].bBuiltIn)
	{
		return Result::Invalid;
	}
	const questgraph::Event& E = P->Events[At(Event)];
	if (!E.bWorld && !IsPresent(Slot))
	{
		return Result::NoSuchPlayer;
	}
	Begin();
	const int Actor = E.bWorld ? None : Slot;
	if (!Evaluate(E.If, Actor))
	{
		return Result::NotNow;
	}
	RaiseUnguarded(Event, Actor);
	Settle();
	return bChanged ? Result::Applied : Result::NoEffect;
}

Result Machine::SetFact(int Fact, int Slot, std::int32_t NewValue)
{
	if (!P || Fact < 0 || Fact >= int(P->Facts.size()))
	{
		return Result::Invalid;
	}
	const questgraph::Fact& F = P->Facts[At(Fact)];
	if (!F.bWorld)
	{
		return Result::NotWorldFact;
	}
	if (F.bPlayer && !IsPresent(Slot))
	{
		return Result::NoSuchPlayer;
	}
	if (F.Type != FactType::Int && (NewValue < F.Low || NewValue > F.High))
	{
		return Result::Invalid;
	}
	Begin();
	NewValue = std::clamp(NewValue, F.Low, F.High);
	const std::int32_t OldValue = Value(Fact, Slot);
	if (OldValue != Unknown && ((F.Direction > 0 && NewValue < OldValue) || (F.Direction < 0 && NewValue > OldValue)))
	{
		return Result::WrongWay;
	}
	Write(Fact, Slot, NewValue);
	Settle();
	return bChanged ? Result::Applied : Result::NoEffect;
}

bool Machine::Advance(std::int64_t NewNowMs, int MaxTimers)
{
	Begin();
	for (;;)
	{
		int First = None;
		for (std::size_t T = 0; T < S.Deadlines.size(); ++T)
		{
			if (S.Deadlines[T] != TimerOff && S.Deadlines[T] <= NewNowMs &&
				(First == None || S.Deadlines[T] < S.Deadlines[At(First)]))
			{
				First = int(T);
			}
		}
		if (First == None)
		{
			S.NowMs = std::max(S.NowMs, NewNowMs);
			return true;
		}
		if (MaxTimers-- <= 0)
		{
			return false;
		}
		const bool bChangedBefore = bChanged, bEndlessBefore = bEndless;
		std::vector<int> HeldBackBefore = std::move(HeldBackRewards);
		S.NowMs = std::max(S.NowMs, S.Deadlines[At(First)]);
		Expire(First);
		bChanged |= bChangedBefore;
		bEndless |= bEndlessBefore;
		HeldBackBefore.insert(HeldBackBefore.end(), HeldBackRewards.begin(), HeldBackRewards.end());
		HeldBackRewards = std::move(HeldBackBefore);
	}
}

void Machine::Expire(int Timer)
{
	Begin();
	const int Index = Timer / 2;
	const Step& Mine = P->Steps[At(Index)];
	S.Deadlines[At(Timer)] = TimerOff;
	bChanged = true;
	if (Timer % 2 == 1)
	{
		S.Crowds[At(Index)] = 0;
		Emit(Output::What::Step, Index);
	}
	else if (Mine.Done == Trigger::Wait)
	{
		Resolve(Index, StepStatus::Done, None);
	}
	else
	{
		FailStep(Index);
	}
	Mark(P->UnitOfStep[At(Index)]);
	Settle();
}

std::vector<Output> Machine::TakeOutputs()
{
	std::vector<Output> Taken = std::move(Outputs);
	Outputs.clear();
	return Taken;
}

// ---------------------------------------------------------------------- reading and writing

std::int32_t Machine::Value(int Fact, int Slot) const
{
	const questgraph::Fact& F = P->Facts[At(Fact)];
	return F.bPlayer ? S.Private[At(Slot * P->NumPrivate + F.Index)] : S.Shared[At(F.Index)];
}

std::int32_t Machine::Read(int Fact, int Slot) const
{
	const questgraph::Fact& F = P->Facts[At(Fact)];
	std::int32_t& Cell = F.bPlayer ? S.Private[At(Slot * P->NumPrivate + F.Index)] : S.Shared[At(F.Index)];
	if (Cell == Unknown)
	{
		Cell = Chance ? Chance->Reveal(Fact, F.bPlayer ? Slot : None) : F.Default;
	}
	return Cell;
}

void Machine::Write(int Fact, int Slot, std::int32_t NewValue)
{
	const questgraph::Fact& F = P->Facts[At(Fact)];
	std::int32_t& Cell = F.bPlayer ? S.Private[At(Slot * P->NumPrivate + F.Index)] : S.Shared[At(F.Index)];
	if (Cell != NewValue)
	{
		Cell = NewValue;
		bChanged = true;
		Mark(P->FactReaders[At(Fact)]);
		Emit(Output::What::Fact, Fact, F.bPlayer ? Slot : None);
	}
}

std::int32_t Machine::Roll(int Fact, int Slot)
{
	const questgraph::Fact& F = P->Facts[At(Fact)];
	return Chance ? Chance->Roll(Fact, Slot) : F.Low + std::int32_t(NextRandom(S.Random) % std::uint64_t(F.High - F.Low + 1));
}

void Machine::Apply(const std::vector<Effect>& Effects, int Actor)
{
	for (const Effect& E : Effects)
	{
		const Fact& F = P->Facts[At(E.Fact)];
		for (int Slot = 0; Slot < MaxPlayers; ++Slot)
		{
			if (E.Who == Target::Shared ? Slot == 0 : IsPresent(Slot) && (E.Who == Target::Everyone || Slot == Actor))
			{
				const std::int32_t NewValue = E.How == Change::Random ? Roll(E.Fact, F.bPlayer ? Slot : None) :
					E.How == Change::Add ? std::clamp(Read(E.Fact, Slot) + E.Number, F.Low, F.High) : E.Number;
				Write(E.Fact, Slot, NewValue);
			}
		}
	}
}

bool Machine::Holds(int Condition, int Actor) const { return EvaluateNode(Condition, Actor); }

bool Machine::Evaluate(int Root, int Actor) const
{
	if (Root == None)
	{
		return true;
	}
	++NumEvaluations;
	const bool bHolds = EvaluateNode(Root, Actor);
	if (Log)
	{
		Log->Conditions[At(Root)] |= bHolds ? 2 : 1;
	}
	return bHolds;
}

bool Machine::EvaluateNode(int Root, int Actor) const
{
	if (Root == None)
	{
		return true;
	}
	const Node& N = P->Nodes[At(Root)];
	switch (N.Kind)
	{
	case Op::Const: return N.Number != 0;
	case Op::Not: return !EvaluateNode(N.Left, Actor);
	case Op::And: return EvaluateNode(N.Left, Actor) && EvaluateNode(N.Right, Actor);
	case Op::Or: return EvaluateNode(N.Left, Actor) || EvaluateNode(N.Right, Actor);
	case Op::Value: return Compare(Read(N.A, Actor), N.Compare, N.Number);
	case Op::Pair:
	{
		const std::int32_t First = Read(N.A, Actor);
		return Compare(First, N.Compare, Read(N.B, Actor));
	}
	case Op::PlayerCount: return Compare(std::popcount(S.Present), N.Compare, N.Number);
	case Op::StepDone: return S.Steps[At(N.A)] == StepStatus::Done;
	case Op::StepActive: return S.Steps[At(N.A)] == StepStatus::Running;
	case Op::QuestDone: return S.Quests[At(N.A)] == QuestStatus::Completed;
	case Op::QuestActive: return S.Quests[At(N.A)] == QuestStatus::Active;
	case Op::QuestFailed: return S.Quests[At(N.A)] == QuestStatus::Failed;
	default: break;
	}
	const int Players = std::popcount(S.Present);
	int Fitting = 0;
	for (int Slot = 0; Slot < MaxPlayers; ++Slot)
	{
		if (IsPresent(Slot))
		{
			const bool bFits = EvaluateNode(N.Left, Slot);
			Fitting += bFits;
			if (N.Kind != Op::Count && bFits == (N.Kind == Op::Any))
			{
				return bFits;
			}
		}
	}
	// In an empty game nothing holds for "all players": a server without players must not finish quests.
	return N.Kind == Op::Count ? Compare(Fitting, N.Compare, N.bAgainstAll ? Players : N.Number) :
		N.Kind == Op::All && Players > 0;
}

// ---------------------------------------------------------------------- coming to rest

void Machine::Mark(int Unit)
{
	const std::size_t Word = At(Unit) / 64;
	Marked[Word] |= 1ULL << (Unit % 64);
	FirstMarked = std::min(FirstMarked, Word);
}

void Machine::Mark(const std::vector<int>& Units)
{
	for (const int Unit : Units)
	{
		Mark(Unit);
	}
}

int Machine::TakeMarked()
{
	for (; FirstMarked < Marked.size(); ++FirstMarked)
	{
		if (std::uint64_t& Word = Marked[FirstMarked]; Word != 0)
		{
			const int Unit = int(FirstMarked * 64) + std::countr_zero(Word);
			Word &= Word - 1;
			return Unit;
		}
	}
	return None;
}

/**
 * Looks at marked units, lowest first, until none has anything left to do. A unit that is not marked has nothing
 * to do, so this equals looking at every unit from the first one after every change, without the work.
 */
void Machine::Settle()
{
	std::size_t Budget = 1000 + 8 * P->Units.size();
	for (int Unit = TakeMarked(); Unit != None; Unit = TakeMarked())
	{
		if (!Review(Unit))
		{
			continue;
		}
		bChanged = true;
		Mark(Unit);
		if (--Budget == 0)
		{
			bEndless = true;
			std::fill(Marked.begin(), Marked.end(), 0);
			FirstMarked = Marked.size();
			Emit(Output::What::Endless, P->Units[At(Unit)].Quest);
			return;
		}
	}
}

bool Machine::Review(int Unit)
{
	const questgraph::Unit& Mine = P->Units[At(Unit)];
	return Mine.Step == None ? ReviewQuest(Mine.Quest) : ReviewStep(Mine.Step);
}

Path PathTo(const Step& Step, const std::vector<StepStatus>& Steps)
{
	Path Result = Path::Ready;
	for (const std::vector<int>& AnyOf : Step.After)
	{
		bool bPassed = false, bOpen = false;
		for (const int Other : AnyOf)
		{
			const StepStatus Status = Steps[At(Other)];
			bPassed |= Status == StepStatus::Done || Status == StepStatus::Skipped;
			bOpen |= !IsResolved(Status);
		}
		if (!bPassed && !bOpen)
		{
			return Path::Never;
		}
		Result = bPassed ? Result : Path::Blocked;
	}
	return Result;
}

int Machine::CrowdNeeded(int Index) const
{
	const Step& Mine = P->Steps[At(Index)];
	int Players = Mine.bCrowdAtMostAll ? 0 : MaxPlayers;
	for (int Slot = 0; Slot < MaxPlayers && Mine.bCrowdAtMostAll; ++Slot)
	{
		Players += IsPresent(Slot) && ((S.Crowds[At(Index)] >> Slot & 1) != 0 || Mine.Except == None || !EvaluateNode(Mine.Except, Slot));
	}
	return std::min(Mine.Crowd, Players);
}

bool Machine::ReviewStep(int Index)
{
	const Step& Mine = P->Steps[At(Index)];
	const StepStatus Status = S.Steps[At(Index)];
	if (S.Quests[At(Mine.Quest)] != QuestStatus::Active || IsResolved(Status))
	{
		return false;
	}
	if (Mine.SkipWhen != None && Evaluate(Mine.SkipWhen, None))
	{
		Resolve(Index, StepStatus::Skipped, None);
		return true;
	}
	const Path Way = PathTo(Mine, S.Steps);
	if (Way == Path::Never)
	{
		Resolve(Index, StepStatus::Closed, None);
		return true;
	}
	const bool bReady = Way == Path::Ready && Evaluate(Mine.OnlyIf, None);
	if (Status == StepStatus::Open)
	{
		if (!bReady || (Mine.FailWhen != None && Evaluate(Mine.FailWhen, None)))
		{
			return false;
		}
		SetStep(Index, StepStatus::Running);
		const std::int64_t Duration = Mine.Done == Trigger::Wait ? Mine.WaitMs : Mine.LimitMs;
		S.Deadlines[At(Index * 2)] = Duration > 0 ? S.NowMs + Duration : TimerOff;
		return true;
	}
	if (!bReady)
	{
		ClearProgress(Index);
		SetStep(Index, StepStatus::Open);
		return true;
	}
	const int Needed = Mine.Crowd > 0 ? CrowdNeeded(Index) : 0;
	if ((Mine.Done == Trigger::When && Evaluate(Mine.When, None)) ||
		(Needed > 0 && std::popcount(S.Crowds[At(Index)]) >= Needed))
	{
		Resolve(Index, StepStatus::Done, None);
		return true;
	}
	if (Mine.FailWhen != None && Evaluate(Mine.FailWhen, None))
	{
		FailStep(Index);
		return true;
	}
	return false;
}

bool Machine::ReviewQuest(int Index)
{
	const Quest& Mine = P->Quests[At(Index)];
	const QuestStatus Status = S.Quests[At(Index)];
	if (IsFinished(Status))
	{
		return false;
	}
	if (Status == QuestStatus::Active)
	{
		bool bComplete = true;
		for (int I = Mine.FirstStep; I < Mine.FirstStep + Mine.NumSteps && bComplete; ++I)
		{
			bComplete = P->Steps[At(I)].bOptional || IsResolved(S.Steps[At(I)]);
		}
		if (bComplete)
		{
			FinishQuest(Index, QuestStatus::Completed);
			return true;
		}
	}
	if (Mine.FailWhen != None && Evaluate(Mine.FailWhen, None))
	{
		FinishQuest(Index, QuestStatus::Failed);
		return true;
	}
	if (Status == QuestStatus::Waiting &&
		(Mine.How == Start::AtOnce || (Mine.How == Start::When && Evaluate(Mine.StartWhen, None))))
	{
		StartQuest(Index);
		return true;
	}
	return false;
}

// ---------------------------------------------------------------------- events

/** Decides who reacts before anyone does, so one event cannot finish a step and also the one after it. */
void Machine::RaiseUnguarded(int Event, int Actor)
{
	Matched.clear();
	for (const Listener& L : P->Events[At(Event)].Listeners)
	{
		if (Matches(L, Actor))
		{
			Matched.push_back(L);
		}
	}
	for (const Listener& L : Matched)
	{
		// Asked again, so that two steps cannot both use up the same thing.
		if (Matches(L, Actor))
		{
			React(L, Actor);
		}
	}
}

bool Machine::Matches(const Listener& L, int Actor) const
{
	if (L.Kind == Reacts::QuestStart)
	{
		const QuestStatus Status = S.Quests[At(L.Index)];
		if (Status != QuestStatus::Waiting && !(IsFinished(Status) && P->Quests[At(L.Index)].bRepeatable))
		{
			return false;
		}
	}
	else if (L.Kind != Reacts::Rule)
	{
		const bool bHasDonePart = L.Kind == Reacts::StepDone && P->Steps[At(L.Index)].Crowd > 0 &&
			(S.Crowds[At(L.Index)] >> Actor & 1) != 0;
		if (S.Steps[At(L.Index)] != StepStatus::Running || bHasDonePart)
		{
			return false;
		}
	}
	return Evaluate(L.If, Actor);
}

void Machine::React(const Listener& L, int Actor)
{
	switch (L.Kind)
	{
	case Reacts::Rule: Apply(P->Rules[At(L.Index)].Effects, Actor); return;
	case Reacts::QuestStart: StartQuest(L.Index); return;
	case Reacts::StepFail: FailStep(L.Index); return;
	default: break;
	}
	const Step& Mine = P->Steps[At(L.Index)];
	bChanged = true;
	if (Mine.Crowd > 0)
	{
		if (S.Crowds[At(L.Index)] == 0 && Mine.WindowMs > 0)
		{
			S.Deadlines[At(L.Index * 2 + 1)] = S.NowMs + Mine.WindowMs;
		}
		S.Crowds[At(L.Index)] |= 1u << Actor;
		Mark(P->UnitOfStep[At(L.Index)]);
		Emit(Output::What::Step, L.Index);
	}
	else if (++S.Counts[At(L.Index)] >= Mine.Times)
	{
		Resolve(L.Index, StepStatus::Done, Actor);
	}
	else
	{
		Emit(Output::What::Step, L.Index);
	}
}

// ---------------------------------------------------------------------- steps and quests

void Machine::Emit(Output::What Kind, int Index, int Slot)
{
	if (bKeepOutputs)
	{
		Outputs.push_back({Kind, Index, Slot});
	}
}

void Machine::SetStep(int Index, StepStatus Status)
{
	if (S.Steps[At(Index)] == Status)
	{
		return;
	}
	const Step& Mine = P->Steps[At(Index)];
	S.Steps[At(Index)] = Status;
	bChanged = true;
	if (Log)
	{
		Log->Steps[At(Index)] |= std::uint8_t(1u << unsigned(Status));
	}
	Mark(P->UnitOfStep[At(Index)]);
	Mark(P->UnitOfQuest[At(Mine.Quest)]);
	Mark(P->StepReaders[At(Index)]);
	for (const int Follower : Mine.Followers)
	{
		Mark(P->UnitOfStep[At(Follower)]);
	}
	Emit(Output::What::Step, Index);
}

void Machine::ClearProgress(int Index)
{
	S.Counts[At(Index)] = 0;
	S.Crowds[At(Index)] = 0;
	S.Deadlines[At(Index * 2)] = S.Deadlines[At(Index * 2 + 1)] = TimerOff;
}

void Machine::Resolve(int Index, StepStatus Status, int Actor)
{
	const Step& Mine = P->Steps[At(Index)];
	ClearProgress(Index);
	SetStep(Index, Status);
	if (Status == StepStatus::Closed)
	{
		return;
	}
	for (const int Rival : Status == StepStatus::Done ? Mine.Rivals : Mine.Stand)
	{
		if (!IsResolved(S.Steps[At(Rival)]))
		{
			ClearProgress(Rival);
			SetStep(Rival, StepStatus::Closed);
		}
	}
	if (Status == StepStatus::Done)
	{
		Apply(Mine.Effects, Actor);
		Give(Mine.Rewards, Actor);
	}
}

void Machine::FailStep(int Index)
{
	const Step& Mine = P->Steps[At(Index)];
	Emit(Output::What::StepFailed, Index);
	bChanged = true;
	ClearProgress(Index);
	SetStep(Index, StepStatus::Open);
	Mark(P->UnitOfStep[At(Index)]);
	Apply(Mine.FailEffects, None);
	if (Mine.Failure == OnFail::RetryFrom)
	{
		for (const int Other : Mine.Resets)
		{
			ClearProgress(Other);
			SetStep(Other, StepStatus::Open);
		}
	}
	else if (Mine.Failure == OnFail::Skip)
	{
		Resolve(Index, StepStatus::Skipped, None);
	}
	else if (Mine.Failure == OnFail::EndQuest)
	{
		FinishQuest(Mine.Quest, QuestStatus::Failed);
	}
}

void Machine::StartQuest(int Index)
{
	const Quest& Mine = P->Quests[At(Index)];
	S.Quests[At(Index)] = QuestStatus::Active;
	S.Runs[At(Index)] = std::min(S.Runs[At(Index)] + 1, 1'000'000'000);
	bChanged = true;
	Mark(P->QuestReaders[At(Index)]);
	Mark(P->UnitOfQuest[At(Index)]);
	for (int I = Mine.FirstStep; I < Mine.FirstStep + Mine.NumSteps; ++I)
	{
		ClearProgress(I);
		SetStep(I, StepStatus::Open);
		Mark(P->UnitOfStep[At(I)]);
	}
	for (std::size_t F = 0; F < P->Facts.size(); ++F)
	{
		for (int Slot = 0; P->Facts[F].Quest == Index && Slot < (P->Facts[F].bPlayer ? MaxPlayers : 1); ++Slot)
		{
			Write(int(F), Slot, P->Facts[F].Default);
		}
	}
	for (std::size_t R = 0; R < P->Rewards.size(); ++R)
	{
		S.Given[R] = P->Rewards[R].Quest == Index ? 0 : S.Given[R];
	}
	for (Absent& Memory : Left)
	{
		std::erase_if(Memory.Given, [&](int R) { return P->Rewards[At(R)].Quest == Index; });
	}
	Emit(Output::What::Quest, Index);
}

void Machine::FinishQuest(int Index, QuestStatus Status)
{
	const Quest& Mine = P->Quests[At(Index)];
	S.Quests[At(Index)] = Status;
	bChanged = true;
	Mark(P->QuestReaders[At(Index)]);
	Mark(P->UnitOfQuest[At(Index)]);
	for (int I = Mine.FirstStep; I < Mine.FirstStep + Mine.NumSteps; ++I)
	{
		ClearProgress(I);
		if (S.Steps[At(I)] == StepStatus::Running)
		{
			SetStep(I, StepStatus::Open);
		}
	}
	Emit(Output::What::Quest, Index);
	if (Status == QuestStatus::Completed)
	{
		Give(Mine.Rewards, None);
	}
}

void Machine::Give(const std::vector<int>& Rewards, int Actor)
{
	for (const int Index : Rewards)
	{
		const Reward& Mine = P->Rewards[At(Index)];
		const std::uint32_t To = (Mine.bToActor ? 1u << Actor : S.Present) & ~S.Given[At(Index)];
		std::uint32_t Has = 0;
		for (std::size_t R = 0; R < P->Rewards.size() && Mine.Amount == 0; ++R)
		{
			const Reward& Other = P->Rewards[R];
			Has |= Other.Quest == Mine.Quest && Other.Amount == 0 && Other.Name == Mine.Name ? S.Given[R] : 0;
		}
		if ((To & Has) != 0)
		{
			HeldBackRewards.push_back(Index);
		}
		S.Given[At(Index)] |= To;
		for (int Slot = 0; Slot < MaxPlayers; ++Slot)
		{
			if (((To & ~Has) >> Slot & 1) != 0)
			{
				Emit(Output::What::Reward, Index, Slot);
			}
		}
	}
}

// ---------------------------------------------------------------------- explaining

/** Why the condition is not as wanted, naming only the parts that matter. */
std::string Machine::WhyNot(int Root, bool bWanted, int Actor) const
{
	if (Root == None)
	{
		return "";
	}
	const Node& N = P->Nodes[At(Root)];
	if (N.Kind == Op::Not)
	{
		return WhyNot(N.Left, !bWanted, Actor);
	}
	if (N.Kind == Op::And || N.Kind == Op::Or)
	{
		std::string Text;
		int Parts = 0;
		for (const int Child : {N.Left, N.Right})
		{
			if (EvaluateNode(Child, Actor) != bWanted)
			{
				const bool bBoth = (N.Kind == Op::And) == bWanted;
				Text += (Text.empty() ? "" : bBoth ? " and " : " or ") + WhyNot(Child, bWanted, Actor);
				++Parts;
			}
		}
		return Parts > 1 ? "(" + Text + ")" : Text;
	}
	std::string Text = P->ConditionText(Root);
	if (N.Kind == Op::Value || N.Kind == Op::Pair)
	{
		const Fact& F = P->Facts[At(N.A)];
		if (F.Type == FactType::Bool && N.Kind == Op::Value)
		{
			const bool bTrueNeeded = bWanted == ((N.Compare == Cmp::Eq) == (N.Number != 0));
			return (bTrueNeeded ? "" : "not ") + (F.Label.empty() ? (F.bPlayer ? "player." : "") + F.Name : F.Label);
		}
		if (!F.bSecret && (!F.bPlayer || Actor != None))
		{
			Text += " (now " + P->ValueText(N.A, Value(N.A, Actor)) + ")";
		}
	}
	else if (N.Kind == Op::Count)
	{
		int Fitting = 0;
		for (int Slot = 0; Slot < MaxPlayers; ++Slot)
		{
			Fitting += IsPresent(Slot) && EvaluateNode(N.Left, Slot);
		}
		Text += " (now " + std::to_string(Fitting) + ")";
	}
	else if (N.Kind == Op::PlayerCount)
	{
		Text += " (now " + std::to_string(std::popcount(S.Present)) + ")";
	}
	return bWanted ? Text : "not " + Text;
}

/** Why no player here meets the condition, taking the player who comes closest. Empty if one does. */
std::string Machine::WhyNobody(int Root) const
{
	std::string Best;
	for (int Slot = 0; Slot < MaxPlayers && Root != None; ++Slot)
	{
		if (IsPresent(Slot))
		{
			if (EvaluateNode(Root, Slot))
			{
				return "";
			}
			const std::string Text = WhyNot(Root, true, Slot);
			Best = Best.empty() || Text.size() < Best.size() ? Text : Best;
		}
	}
	return Best;
}

std::vector<std::string> Machine::Explain(int Index) const
{
	std::vector<std::string> Reasons;
	if (!P || Index < 0 || Index >= int(P->Steps.size()) || IsResolved(S.Steps[At(Index)]))
	{
		return Reasons;
	}
	const Step& Mine = P->Steps[At(Index)];
	const Quest& Its = P->Quests[At(Mine.Quest)];
	const auto EventsFor = [&](Reacts Kind, int Listening)
	{
		const auto Lacks = [&](int Condition, bool bWorld)
		{
			return Condition == None ? "" : !bWorld ? WhyNobody(Condition) :
				EvaluateNode(Condition, None) ? "" : WhyNot(Condition, true, None);
		};
		std::string Text, Missing;
		bool bPossible = false;
		for (const Event& E : P->Events)
		{
			for (const Listener& L : E.Listeners)
			{
				if (L.Kind == Kind && L.Index == Listening)
				{
					Text += (Text.empty() ? "" : " or ") + Spoken(E.Label, E.Name);
					std::string Why = Lacks(E.If, E.bWorld);
					Why = Why.empty() ? Lacks(L.If, E.bWorld) : Why;
					bPossible |= Why.empty();
					Missing = Missing.empty() ? Why : Missing;
				}
			}
		}
		return Text + (bPossible || Missing.empty() ? "" : ", which needs " + Missing);
	};
	switch (S.Quests[At(Mine.Quest)])
	{
	case QuestStatus::Waiting:
		return {"the quest has not started: it waits for " +
			(Its.How == Start::Event ? EventsFor(Reacts::QuestStart, Mine.Quest) : WhyNot(Its.StartWhen, true, None))};
	case QuestStatus::Completed:
	case QuestStatus::Failed: return {"the quest is over"};
	default: break;
	}
	for (const std::vector<int>& AnyOf : Mine.After)
	{
		std::string Names;
		bool bPassed = false;
		for (const int Other : AnyOf)
		{
			const StepStatus Status = S.Steps[At(Other)];
			bPassed |= Status == StepStatus::Done || Status == StepStatus::Skipped;
			Names += IsResolved(Status) ? "" : (Names.empty() ? "" : " or ") + Spoken(P->Steps[At(Other)].Title, P->Steps[At(Other)].Name);
		}
		if (!bPassed)
		{
			Reasons.push_back("comes after: " + Names);
		}
	}
	if (!Reasons.empty())
	{
		return Reasons;
	}
	if (Mine.OnlyIf != None && !EvaluateNode(Mine.OnlyIf, None))
	{
		return {"only possible with: " + WhyNot(Mine.OnlyIf, true, None)};
	}
	if (S.Steps[At(Index)] == StepStatus::Open)
	{
		return Mine.FailWhen != None && EvaluateNode(Mine.FailWhen, None) ?
			std::vector<std::string>{"cannot begin while this holds: " + P->ConditionText(Mine.FailWhen)} : Reasons;
	}
	if (Mine.Done == Trigger::Wait)
	{
		return {"takes " + Seconds(S.Deadlines[At(Index * 2)] - S.NowMs) + " more"};
	}
	if (Mine.Done == Trigger::When)
	{
		return {"needs: " + WhyNot(Mine.When, true, None)};
	}
	std::string Text = "waits for: " + EventsFor(Reacts::StepDone, Index);
	if (Mine.Times > 1)
	{
		Text += " (" + std::to_string(S.Counts[At(Index)]) + " of " + std::to_string(Mine.Times) + ")";
	}
	if (Mine.Crowd > 0)
	{
		Text += " (" + std::to_string(std::popcount(S.Crowds[At(Index)])) + " of " + std::to_string(CrowdNeeded(Index)) + " players)";
	}
	return {Text};
}
}
