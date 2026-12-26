#include "Core/RoundDirectorCore.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace reuse::rounddirector
{
namespace
{
/** Longer frames count as this long, so a hitch cannot skip an intermission. */
constexpr double LongestStep = 1;
constexpr double RetrySeconds = 0.5;
constexpr int SpawnsPerTick = 16;
constexpr double TouchDistance = 200;
constexpr double ProgressSeconds = 10;
constexpr double ProgressDistance = 200;
constexpr std::size_t RememberedPlayers = 64;
constexpr double GoldenFraction = 0.6180339887498949;
constexpr double FarAway = 1e12;

double Fraction01(double Value)
{
	return std::isfinite(Value) ? std::clamp(Value, 0.0, 1.0) : 0;
}

bool IsPresent(PlayerCondition Condition)
{
	return Condition != PlayerCondition::Absent;
}

bool TakesPart(PlayerCondition Condition)
{
	return Condition == PlayerCondition::Fighting || Condition == PlayerCondition::Down ||
		Condition == PlayerCondition::Dead;
}
}

double PseudoRandomStep(double Chance)
{
	if (Chance <= 0 || Chance >= 1)
	{
		return Chance <= 0 ? 0 : 1;
	}
	if (Chance < 0.01)
	{
		return Chance * Chance * 1.5707963267948966;
	}
	double Low = 0, High = Chance;
	for (int i = 0; i < 50; ++i)
	{
		const double Step = (Low + High) / 2;
		double Expected = 0, Missed = 1;
		for (int Roll = 1; Missed > 1e-12; ++Roll)
		{
			Expected += Missed;
			Missed *= 1 - std::min(1.0, Step * Roll);
		}
		(1 / Expected < Chance ? Low : High) = Step;
	}
	return (Low + High) / 2;
}

// ---------------------------------------------------------------- setup

std::vector<std::string> Director::Configure(const Tuning& Values)
{
	Rules = Values;
	std::vector<std::string> Repairs = Sanitize(Rules);
	DropStep = PseudoRandomStep(Rules.Drops.ChancePerKill);
	ResetMatch();
	Phase = RoundPhase::Idle;
	return Repairs;
}

void Director::ClearRound()
{
	std::erase_if(Events, [](const Event& E) { return E.Type == EventType::SpawnEnemy; });
	for (const Enemy& Foe : Enemies)
	{
		PushRemoval(Foe);
	}
	Enemies.clear();
	Ledger = RoundLedger();
	for (KindState& Kind : Kinds)
	{
		const double Credit = Kind.Credit;
		Kind = KindState();
		Kind.Credit = Credit;
	}
}

void Director::ResetMatch()
{
	std::erase_if(Events, [](const Event& E) { return E.Type != EventType::RemoveEnemy; });
	ClearRound();
	Ending = MatchEnd::None;
	Now = TimeLeft = NobodySeconds = EmptySeconds = StarvedSeconds = 0;
	Round = LastSpecialRound = 0;
	Special = NextSpecial = -1;
	Share = 0;
	RoundShare = 1;
	BudgetPoints = LetGo = 0;
	bRepeat = false;
	SpeedSpread = 0;

	ScheduleRandom = RandomStream(MatchSeed, 0);
	SpawnRandom = RandomStream(MatchSeed, 1);
	DropRandom = RandomStream(MatchSeed, 2);
	SpecialDue.clear();
	for (const SpecialRound& Kind : Rules.Specials)
	{
		SpecialDue.push_back(Kind.FirstRound + ScheduleRandom.Below(Kind.MaxGap - Kind.MinGap + 1));
	}
	Kinds.assign(Rules.Archetypes.size(), KindState());
	for (KindState& Kind : Kinds)
	{
		Kind.Credit = ScheduleRandom.Unit();
	}
	DropMisses = DropsDue = DropsThisRound = 0;
	NextDropAt = 0;
	DropBag.clear();
	DropKindCounts.assign(Rules.Drops.Kinds.size(), 0);

	std::erase_if(Players, [](const Player& P) { return !IsPresent(P.Condition); });
	for (Player& P : Players)
	{
		Player Fresh;
		Fresh.Id = P.Id;
		Fresh.Condition = P.Condition;
		Fresh.bExpected = P.bExpected;
		Fresh.Slot = P.Slot;
		Fresh.bHasView = P.bHasView;
		Fresh.View = P.View;
		Fresh.Ammo = P.Ammo;
		P = Fresh;
	}
	Selector.ResetMemory();
	Selector.SetClosedZones(Rules.ClosedZones);
	CountPlayers();
}

void Director::Start(std::uint64_t Seed)
{
	MatchSeed = Seed;
	ResetMatch();
	BeginBreak(RoundPhase::Warmup, Rules.Flow.WarmupSeconds);
}

void Director::Stop()
{
	ResetMatch();
	Phase = RoundPhase::Idle;
}

bool Director::SkipToRound(int Wanted)
{
	if (Phase == RoundPhase::Idle || Phase == RoundPhase::GameOver)
	{
		return false;
	}
	ClearRound();
	bRepeat = false;
	Round = std::clamp(Wanted, 1, MaxRound) - 1;
	BeginBreak(RoundPhase::Intermission, 0);
	return true;
}

// ---------------------------------------------------------------- players

Director::Player* Director::FindPlayer(PlayerId Id)
{
	const auto At = std::find_if(Players.begin(), Players.end(), [Id](const Player& P) { return P.Id == Id; });
	return At != Players.end() ? &*At : nullptr;
}

void Director::CountPlayers()
{
	Participants = Fighting = 0;
	for (const Player& P : Players)
	{
		Participants += TakesPart(P.Condition);
		Fighting += P.Condition == PlayerCondition::Fighting;
	}
}

bool Director::SetPlayer(PlayerId Id, PlayerCondition Condition)
{
	Player* Found = FindPlayer(Id);
	const PlayerCondition Before = Found ? Found->Condition : PlayerCondition::Absent;
	if (Before == Condition)
	{
		return Found != nullptr || Condition == PlayerCondition::Absent;
	}
	if (!Found && Players.size() >= RememberedPlayers)
	{
		Players.erase(std::min_element(Players.begin(), Players.end(), [](const Player& A, const Player& B)
		{
			const bool bOutA = !TakesPart(A.Condition), bOutB = !TakesPart(B.Condition);
			return bOutA != bOutB ? bOutA : A.LeftAt < B.LeftAt;
		}));
	}
	int Slot = Found ? Found->Slot : -1;
	if (TakesPart(Condition) && !TakesPart(Before))
	{
		std::uint32_t Taken = 0;
		for (const Player& P : Players)
		{
			Taken |= P.Slot >= 0 ? 1u << P.Slot : 0;
		}
		Slot = 0;
		while (Slot < MaxPlayers && (Taken >> Slot & 1))
		{
			++Slot;
		}
		if (Slot == MaxPlayers)
		{
			return false;
		}
		Selector.ForgetPaths(Slot); // They led to whoever had the slot before.
	}
	if (!Found)
	{
		Players.emplace_back().Id = Id;
		Found = &Players.back();
	}
	Found->Slot = TakesPart(Condition) ? Slot : -1;
	Found->bHasView &= IsPresent(Before);

	if (Condition == PlayerCondition::Fighting && Before != PlayerCondition::Down)
	{
		// Start level with the others, neither first in line for every spawn nor last.
		double Total = 0;
		for (const Player& P : Players)
		{
			Total += P.Condition == PlayerCondition::Fighting ? P.Served : 0;
		}
		Found->Served = std::max(Found->Served, Fighting > 0 ? Total / Fighting : 0);
		Found->BlockedSince = -1;
		Found->PathEpoch = 0;
		if (Before == PlayerCondition::Dead)
		{
			Found->Pace.Harm = Found->Pace.Pressure = 0;
		}
	}
	if (Condition == PlayerCondition::Down && Before == PlayerCondition::Fighting)
	{
		AddHarm(Found->Pace, 1);
		for (Player& P : Players)
		{
			if (P.Id != Id && P.Condition == PlayerCondition::Fighting)
			{
				AddHarm(P.Pace, Rules.Pacing.HarmPerTeammateDown);
			}
		}
	}
	if (!TakesPart(Condition))
	{
		Found->LeftAt = Now;
	}
	Found->bExpected = Condition != PlayerCondition::Fighting && (Found->bExpected || !IsPresent(Before));
	Found->Condition = Condition;

	const int OldParticipants = Participants;
	CountPlayers();
	if (Phase == RoundPhase::Active && Participants != OldParticipants && Participants > 0)
	{
		FitToPlayers();
	}
	return true;
}

bool Director::SetPlayerView(PlayerId Id, const PlayerView& View)
{
	Player* P = FindPlayer(Id);
	if (!P || !IsPresent(P->Condition) || !IsUsable(View.Position) || !IsUsable(View.Eye) || !IsUsable(View.Forward) ||
		!IsUsable(View.Velocity))
	{
		return false;
	}
	P->Travelled += P->bHasView ? Distance(P->View.Position, View.Position) : 0;
	P->View = View;
	const Vec3 F = View.Forward;
	const double Length = std::sqrt(F.X * F.X + F.Y * F.Y + F.Z * F.Z);
	P->View.Forward = Length > 1e-6 && std::isfinite(Length) ? Vec3{F.X / Length, F.Y / Length, F.Z / Length} : Vec3();
	P->bHasView = true;
	return true;
}

bool Director::SetPlayerAmmo(PlayerId Id, double Fraction)
{
	Player* P = FindPlayer(Id);
	if (!P || !std::isfinite(Fraction))
	{
		return false;
	}
	P->Ammo = Fraction01(Fraction);
	return true;
}

bool Director::ReportDamage(PlayerId Id, double Fraction)
{
	Player* P = FindPlayer(Id);
	if (!P || P->Condition != PlayerCondition::Fighting || !(Fraction > 0))
	{
		return false;
	}
	AddHarm(P->Pace, std::min(Fraction, 1.0) * Rules.Pacing.HarmPerHealthBar);
	return true;
}

bool Director::ReportNearMiss(PlayerId Id)
{
	Player* P = FindPlayer(Id);
	if (!P || P->Condition != PlayerCondition::Fighting)
	{
		return false;
	}
	AddPressure(P->Pace, Rules.Pacing.PressurePerNearMiss);
	return true;
}

Director::PlayerReport Director::GetPlayer(PlayerId Id) const
{
	PlayerReport Report;
	for (const Player& P : Players)
	{
		if (P.Id == Id)
		{
			Report.Condition = P.Condition;
			Report.Intensity = Intensity(P.Pace, Rules.Pacing);
			Report.Pace = P.Pace.Phase;
			Report.SpawnRate = SpawnRate(P.Pace, Rules.Pacing);
			Report.Enemies = P.Enemies;
			Report.Spawned = P.Spawned;
			Report.BlockedSeconds = P.BlockedSince >= 0 ? Now - P.BlockedSince : 0;
		}
	}
	return Report;
}

void Director::SetZoneOpen(ZoneId Zone, bool bOpen)
{
	Selector.SetZoneOpen(Zone, bOpen);
	Selector.ForgetPaths(); // A door changes paths, not only zones.
}

// ---------------------------------------------------------------- rounds

Event& Director::Push(EventType Type)
{
	Event& Added = Events.emplace_back();
	Added.Type = Type;
	Added.Round = Round;
	return Added;
}

void Director::PushRemoval(const Enemy& Foe)
{
	Event& Gone = Push(EventType::RemoveEnemy);
	Gone.Enemy = Foe.Id;
	Gone.Archetype = Foe.Archetype;
	Gone.Position = Foe.Position;
}

bool Director::PopEvent(Event& Result)
{
	if (Events.empty())
	{
		return false;
	}
	Result = Events.front();
	Events.erase(Events.begin());
	return true;
}

void Director::EndMatch(MatchEnd Reason)
{
	Phase = RoundPhase::GameOver;
	Ending = Reason;
	TimeLeft = Rules.Flow.AutoRestartSeconds;
	Push(EventType::GameOver);
}

void Director::BeginBreak(RoundPhase NewPhase, double Seconds)
{
	Phase = NewPhase;
	TimeLeft = Seconds;
	NobodySeconds = 0;
	Special = -1;
	// A round that is played again is an ordinary one, so a boss that fits nowhere cannot hold up the match.
	NextSpecial = bRepeat ? -1 : ChooseSpecial(Round + 1);
}

int Director::ChooseSpecial(int ForRound)
{
	if (LastSpecialRound > 0 && ForRound - LastSpecialRound <= Rules.MinRoundsBetweenSpecials && ForRound > LastSpecialRound)
	{
		return -1;
	}
	int Chosen = -1;
	for (int i = 0; i < int(SpecialDue.size()); ++i)
	{
		if (SpecialDue[i] <= ForRound && (Chosen < 0 || SpecialDue[i] < SpecialDue[Chosen]))
		{
			Chosen = i;
		}
	}
	if (Chosen >= 0)
	{
		const SpecialRound& Kind = Rules.Specials[Chosen];
		SpecialDue[Chosen] = ForRound + Kind.MinGap + ScheduleRandom.Below(Kind.MaxGap - Kind.MinGap + 1);
		LastSpecialRound = ForRound;
	}
	return Chosen;
}

void Director::StartRound()
{
	std::vector<bool> Blocked;
	for (const KindState& Kind : Kinds)
	{
		Blocked.push_back(bRepeat && Kind.bBlocked);
	}
	// Only what was let go comes again, and with no new drops, or half a round could be farmed for ever.
	RoundShare = bRepeat ? RoundShare * std::min(1.0, double(LetGo) / std::max(1, Ledger.Total)) : 1;
	if (!bRepeat)
	{
		++Round;
		DropsThisRound = 0;
		std::fill(DropKindCounts.begin(), DropKindCounts.end(), 0);
	}
	bRepeat = false;
	Special = NextSpecial;
	NextSpecial = -1;
	Phase = RoundPhase::Active;
	TimeLeft = NobodySeconds = StarvedSeconds = 0;
	LetGo = 0;
	ClearRound();
	// What could not spawn the last time is left out from the start, as long as anything else is left.
	for (int i = 0; i < int(Kinds.size()); ++i)
	{
		Kinds[i].bBlocked = Blocked[i];
	}
	if (!AnyPurchase())
	{
		for (KindState& Kind : Kinds)
		{
			Kind.bBlocked = false;
		}
	}
	Share = RoundShare;
	SpeedSpread = SpawnRandom.Unit();
	for (Player& P : Players)
	{
		P.Charge = SpawnRandom.Unit();
		P.BlockedSince = -1;
		P.RetryAt = 0;
	}

	if (Special >= 0 && Rules.Specials[Special].BossArchetype >= 0)
	{
		const SpecialRound& Kind = Rules.Specials[Special];
		const int Bosses = int(std::round(Kind.BossCount * (1 + Kind.BossPerExtraPlayer * (std::max(1, Participants) - 1))));
		for (int i = 0; i < Bosses; ++i)
		{
			Buy(Kind.BossArchetype, true);
		}
	}
	FitToPlayers();
	if (Ledger.Total == 0)
	{
		int Cheapest = -1;
		for (int i = 0; i < int(Kinds.size()); ++i)
		{
			if (PurchaseWeight(i, std::numeric_limits<int>::max()) > 0 &&
				(Cheapest < 0 || Rules.Archetypes[i].Cost < Rules.Archetypes[Cheapest].Cost))
			{
				Cheapest = i;
			}
		}
		Buy(Cheapest, true);
	}
	Event& Started = Push(EventType::RoundStarted);
	Started.Index = Special;
}

double Director::PurchaseWeight(int Index, int Affordable) const
{
	const Archetype& Kind = Rules.Archetypes[Index];
	const KindState& State = Kinds[Index];
	if (Kind.Cost > Affordable || State.bBlocked || (Kind.MaxPerRound > 0 && State.Bought >= Kind.MaxPerRound))
	{
		return 0;
	}
	if (Special >= 0 && !Rules.Specials[Special].Archetypes.empty())
	{
		const std::vector<int>& Listed = Rules.Specials[Special].Archetypes;
		const bool bListed = std::find(Listed.begin(), Listed.end(), Index) != Listed.end();
		return !bListed ? 0 : Kind.Weight > 0 ? Kind.Weight : 1;
	}
	return Kind.UnlockRound <= Round ? Kind.Weight : 0;
}

bool Director::AnyPurchase() const
{
	for (int i = 0; i < int(Kinds.size()); ++i)
	{
		if (PurchaseWeight(i, std::numeric_limits<int>::max()) > 0)
		{
			return true;
		}
	}
	return false;
}

void Director::Buy(int Index, bool bReserved)
{
	KindState& Kind = Kinds[Index];
	++Kind.Owed;
	++Kind.Bought;
	Kind.Reserved += bReserved;
	++Ledger.Owed;
	++Ledger.Total;
}

/** Buys or gives back enemies until those still owed match the undelivered share of the budget. */
void Director::FitToPlayers()
{
	BudgetPoints = BudgetFor(Rules, Round, std::max(1, Participants), Special);
	const int Target = int(std::floor(std::max(0.0, Share) * BudgetPoints + 1e-6));
	int Points = 0;
	for (int i = 0; i < int(Kinds.size()); ++i)
	{
		Points += (Kinds[i].Owed - Kinds[i].Reserved) * Rules.Archetypes[i].Cost;
	}
	// Each purchase shares one credit among the candidates and charges it to the winner, so the mix
	// tracks the weights closely, over the whole match, instead of depending on lucky rolls.
	while (Points > Target)
	{
		int Chosen = -1;
		double Sum = 0;
		for (int i = 0; i < int(Kinds.size()); ++i)
		{
			Sum += PurchaseWeight(i, std::numeric_limits<int>::max());
			if (Kinds[i].Owed > Kinds[i].Reserved && (Chosen < 0 || Kinds[i].Credit < Kinds[Chosen].Credit))
			{
				Chosen = i;
			}
		}
		for (int i = 0; Sum > 0 && i < int(Kinds.size()); ++i)
		{
			Kinds[i].Credit -= PurchaseWeight(i, std::numeric_limits<int>::max()) / Sum;
		}
		Kinds[Chosen].Credit += Sum > 0;
		--Kinds[Chosen].Owed;
		--Kinds[Chosen].Bought;
		--Ledger.Owed;
		++Ledger.Refunded;
		Points -= Rules.Archetypes[Chosen].Cost;
	}
	for (;;)
	{
		double Sum = 0;
		for (int i = 0; i < int(Kinds.size()); ++i)
		{
			Sum += PurchaseWeight(i, Target - Points);
		}
		if (!(Sum > 0))
		{
			break;
		}
		int Chosen = -1;
		for (int i = 0; i < int(Kinds.size()); ++i)
		{
			const double Weight = PurchaseWeight(i, Target - Points);
			if (Weight > 0)
			{
				Kinds[i].Credit += Weight / Sum;
				if (Chosen < 0 || Kinds[i].Credit > Kinds[Chosen].Credit)
				{
					Chosen = i;
				}
			}
		}
		Kinds[Chosen].Credit -= 1;
		Buy(Chosen, false);
		Points += Rules.Archetypes[Chosen].Cost;
	}
}

void Director::CountLetGo(int Count, int Bosses)
{
	const bool bBossRound = Special >= 0 && Rules.Specials[Special].BossArchetype >= 0;
	LetGo = int(std::min<std::int64_t>(LetGo + Count + (bBossRound ? std::int64_t(Bosses) * Ledger.Total : 0), 1000000000));
}

void Director::WriteOff(int Index)
{
	KindState& Kind = Kinds[Index];
	CountLetGo(Kind.Owed, Kind.Reserved);
	Share -= double(Kind.Owed - Kind.Reserved) * Rules.Archetypes[Index].Cost / std::max(1, BudgetPoints);
	Ledger.Owed -= Kind.Owed;
	Ledger.Refunded += Kind.Owed;
	Kind.Owed = Kind.Reserved = 0;
}

int Director::GetConcurrentLimit() const
{
	return ConcurrentFor(Rules, std::max(1, Round), std::max(1, Fighting));
}

void Director::Tick(double DeltaSeconds, WorldQuery& Query)
{
	const double Dt = std::isfinite(DeltaSeconds) ? std::clamp(DeltaSeconds, 0.0, LongestStep) : 0;
	if (Phase == RoundPhase::Idle)
	{
		return;
	}
	Now += Dt;
	if (Phase == RoundPhase::GameOver)
	{
		if (Rules.Flow.AutoRestartSeconds > 0)
		{
			TimeLeft = std::max(0.0, TimeLeft - Dt);
			if (TimeLeft <= 0 && Participants > 0)
			{
				Start(RandomStream::Mix(MatchSeed));
			}
		}
		return;
	}
	if (Fighting == 0)
	{
		// With nobody to chase, enemies are neither stuck nor lost. Their clocks stand still.
		for (Enemy& Foe : Enemies)
		{
			Foe.AnchorAt += Dt;
			Foe.ActiveAt += Dt;
			Foe.EngagedAt += Dt;
			Foe.WindowAt += Dt;
		}
	}
	if (Participants == 0)
	{
		EmptySeconds += Dt;
		if (EmptySeconds >= Rules.Flow.AbandonSeconds)
		{
			EndMatch(MatchEnd::Abandoned);
		}
		return; // The match waits for somebody to come back.
	}
	EmptySeconds = 0;

	if (Phase != RoundPhase::Active)
	{
		AdvancePlayers(Dt);
		TimeLeft = std::max(0.0, TimeLeft - Dt);
		if (TimeLeft <= 0 && Fighting > 0)
		{
			StartRound();
		}
		else if (TimeLeft <= 0)
		{
			NobodySeconds += Dt;
			if (NobodySeconds >= Rules.Flow.NobodyReadySeconds)
			{
				EndMatch(MatchEnd::Defeated);
			}
		}
		return;
	}

	WatchEnemies(Dt, Query);
	AdvancePlayers(Dt);
	SpawnDue(Dt, Query);
	CheckStarved(Dt);
	if (Ledger.Remaining() == 0)
	{
		// Standing where no enemy can come must not win rounds, whatever let the enemies go.
		bRepeat = Rules.Watch.FreeShare < 1 && LetGo > std::max(1.0, Rules.Watch.FreeShare * Ledger.Total);
		Event& Ended = Push(EventType::RoundEnded);
		Ended.Index = Special;
		Ended.bWon = !bRepeat;
		if (!bRepeat && Rules.Flow.FinalRound > 0 && Round >= Rules.Flow.FinalRound)
		{
			EndMatch(MatchEnd::Completed);
		}
		else
		{
			BeginBreak(RoundPhase::Intermission, Rules.Flow.IntermissionSeconds);
		}
		return;
	}
	NobodySeconds = Fighting > 0 ? 0 : NobodySeconds + Dt;
	const bool bExpected = std::any_of(Players.begin(), Players.end(),
		[](const Player& P) { return P.bExpected && TakesPart(P.Condition); });
	const double Patience = bExpected ? std::max(Rules.Flow.GameOverDelay, Rules.Flow.NobodyReadySeconds) : Rules.Flow.GameOverDelay;
	if (Fighting == 0 && NobodySeconds >= Patience)
	{
		EndMatch(MatchEnd::Defeated);
	}
}

void Director::AdvancePlayers(double Dt)
{
	for (Player& P : Players)
	{
		// Time spent down or away earns nothing: the pace waits for the player.
		if (P.Condition == PlayerCondition::Fighting)
		{
			PaceInput Input;
			Input.CloseEnemies = Phase == RoundPhase::Active ? P.CloseEnemies : 0;
			Input.Ammo = P.Ammo;
			AdvancePace(P.Pace, Rules.Pacing, Input, Dt);
		}
	}
}

// ---------------------------------------------------------------- enemies

int Director::FindEnemy(EnemyId Id) const
{
	const auto At = std::lower_bound(Enemies.begin(), Enemies.end(), Id,
		[](const Enemy& Foe, EnemyId Wanted) { return Foe.Id < Wanted; });
	return At != Enemies.end() && At->Id == Id ? int(At - Enemies.begin()) : -1;
}

bool Director::ConfirmSpawn(EnemyId Id)
{
	const int Index = FindEnemy(Id);
	if (Index < 0 || !Enemies[Index].bPending)
	{
		return false;
	}
	Enemy& Foe = Enemies[Index];
	Foe.bPending = false;
	Foe.AnchorAt = Foe.ActiveAt = Foe.EngagedAt = Foe.WindowAt = Now;
	Foe.WindowDistance = 0;
	Kinds[Foe.Archetype].Failures = 0;
	--Ledger.Pending;
	++Ledger.Alive;
	++Ledger.Spawned;
	return true;
}

bool Director::SpawnFailed(EnemyId Id)
{
	const int Index = FindEnemy(Id);
	if (Index < 0 || !Enemies[Index].bPending)
	{
		return false;
	}
	RejectSpawn(Index);
	return true;
}

void Director::OweAgain(const Enemy& Foe)
{
	++Kinds[Foe.Archetype].Owed;
	++Ledger.Owed;
	Kinds[Foe.Archetype].Reserved += Foe.bReserved;
	Share += Foe.bReserved ? 0 : double(Rules.Archetypes[Foe.Archetype].Cost) / std::max(1, BudgetPoints);
}

void Director::RejectSpawn(int Index)
{
	const Enemy Foe = Enemies[Index];
	Enemies.erase(Enemies.begin() + Index);
	KindState& Kind = Kinds[Foe.Archetype];
	--Kind.Living;
	--Ledger.Pending;
	OweAgain(Foe);
	Selector.Delay(Foe.Point, Now + 2);
	if (Player* Target = FindPlayer(Foe.Target))
	{
		Target->RetryAt = Now + RetrySeconds;
		Target->Charge += 1;
		--Target->Spawned;
	}
	// With another enemy in the way there is nothing wrong with this one.
	const bool bCrowded = std::any_of(Enemies.begin(), Enemies.end(),
		[&Foe](const Enemy& Other) { return !Other.bPending && Distance(Other.Position, Foe.Position) <= TouchDistance; });
	Kind.Failures += !bCrowded;
	if (Kind.Failures >= Rules.Watch.SpawnFailuresBeforeSkip)
	{
		Kind.bBlocked = true;
		WriteOff(Foe.Archetype);
		Push(EventType::Starved).Archetype = Foe.Archetype;
	}
}

/** Takes an enemy out of the world and owes it again, unless that has happened too often this round. */
void Director::Requeue(int Index, bool bEmit)
{
	const Enemy Foe = Enemies[Index];
	Enemies.erase(Enemies.begin() + Index);
	KindState& Kind = Kinds[Foe.Archetype];
	--Kind.Living;
	--Ledger.Alive;
	++Ledger.Recycled;
	if (Kind.bBlocked || Ledger.Recycled > 10 + Rules.Watch.ReplacementsPerEnemy * Ledger.Total)
	{
		CountLetGo(1, Foe.bReserved);
		++Ledger.Refunded;
	}
	else
	{
		OweAgain(Foe);
	}
	if (bEmit)
	{
		PushRemoval(Foe);
	}
}

bool Director::SetEnemyPosition(EnemyId Id, const Vec3& Position)
{
	const int Index = FindEnemy(Id);
	if (Index < 0 || !IsUsable(Position))
	{
		return false;
	}
	Enemy& Foe = Enemies[Index];
	Foe.Position = Position;
	if (Distance(Foe.Anchor, Position) > Rules.Watch.StuckRadius)
	{
		Foe.Anchor = Position;
		Foe.AnchorAt = Now;
	}
	return true;
}

bool Director::ReportEnemyActivity(EnemyId Id)
{
	const int Index = FindEnemy(Id);
	if (Index >= 0)
	{
		Enemies[Index].ActiveAt = Enemies[Index].EngagedAt = Now;
	}
	return Index >= 0;
}

bool Director::SetStandReason(EnemyId Id, StandReason Reason)
{
	const int Index = FindEnemy(Id);
	if (Index >= 0)
	{
		Enemies[Index].Stands = Reason;
	}
	return Index >= 0;
}

StandReason ReasonFrom(const EnemySigns& Signs)
{
	if (Signs.bBeingFreed)
	{
		return StandReason::BeingFreed;
	}
	if (Signs.bSteered && !Signs.bWantsToMove)
	{
		return Signs.Remaining < 0 ? StandReason::Unknown : StandReason::Waits;
	}
	if (Signs.bGivenUp)
	{
		return StandReason::GivenUp;
	}
	// In a jam it is asked to move every now and then and hardly gets anywhere. Who frees it can tell that from being stuck.
	return Signs.bQueued ? StandReason::Waits : Signs.bSteered && Signs.bWatched ? StandReason::BeingFreed : StandReason::Unknown;
}

double Director::Hurry(StandReason Reason) const
{
	const double Patience = Rules.Watch.SeenPatience;
	switch (Reason)
	{
	case StandReason::Waits: return 1 / (4 * Patience); // Not for ever, or a mistake of others could hold up the round.
	case StandReason::BeingFreed: return 1 / Patience;
	case StandReason::GivenUp: return Patience;
	default: return 1;
	}
}

bool Director::EnemyLost(EnemyId Id)
{
	const int Index = FindEnemy(Id);
	if (Index < 0)
	{
		return false;
	}
	ConfirmSpawn(Id);
	Requeue(Index, false);
	return true;
}

void Director::ForgetWorld()
{
	std::erase_if(Events, [](const Event& E) { return E.Type == EventType::SpawnEnemy || E.Type == EventType::RemoveEnemy; });
	while (!Enemies.empty())
	{
		// Not the enemy's fault, so it does not use up a replacement.
		const Enemy Foe = Enemies.back();
		Enemies.pop_back();
		--Kinds[Foe.Archetype].Living;
		--(Foe.bPending ? Ledger.Pending : Ledger.Alive);
		Ledger.Spawned -= !Foe.bPending;
		OweAgain(Foe);
	}
	for (Player& P : Players)
	{
		SetPlayer(P.Id, PlayerCondition::Absent);
	}
}

bool Director::EnemyKilled(EnemyId Id, PlayerId Killer, const Vec3& Position, WorldQuery& Query)
{
	const int Index = FindEnemy(Id);
	if (Index < 0)
	{
		return false;
	}
	ConfirmSpawn(Id);
	const Enemy Foe = Enemies[Index];
	Enemies.erase(Enemies.begin() + Index);
	--Kinds[Foe.Archetype].Living;
	--Ledger.Alive;
	++Ledger.Killed;
	const Vec3 Place = IsUsable(Position) ? Position : Foe.Position;
	if (Player* P = FindPlayer(Killer); P && P->Condition == PlayerCondition::Fighting && P->bHasView &&
		Distance(P->View.Position, Place) <= Rules.Pacing.CloseRadius)
	{
		AddPressure(P->Pace, Rules.Pacing.PressurePerCloseKill);
	}
	if (Phase == RoundPhase::Active)
	{
		RollDrop(Foe.Archetype, Killer, Place, Query);
	}
	return true;
}

void Director::WatchEnemies(double Dt, WorldQuery& Query)
{
	Viewers.clear();
	for (Player& P : Players)
	{
		P.Enemies = P.CloseEnemies = 0;
		if (!P.bHasView || (P.Condition != PlayerCondition::Fighting && P.Condition != PlayerCondition::Down))
		{
			continue;
		}
		if (P.PathEpoch == 0 || Now - P.EpochAt >= Rules.Spawning.PathCacheSeconds ||
			Distance(P.EpochPosition, P.View.Position) >= Rules.Spawning.PathCacheDistance)
		{
			P.PathEpoch = NextEpoch++;
			NextEpoch += NextEpoch == 0;
			P.EpochAt = Now;
			P.EpochPosition = P.View.Position;
		}
		Viewers.push_back({P.Id, P.Slot, P.PathEpoch, P.View.Position, P.View.Eye, P.View.Forward, P.View.Velocity, P.Travelled});
	}

	for (int i = 0; i < int(Enemies.size());)
	{
		Enemy& Foe = Enemies[i];
		if (Foe.bPending && Now >= Foe.PendingUntil)
		{
			// The host never answered. If the enemy does exist, it must not live on uncounted.
			PushRemoval(Foe);
			RejectSpawn(i);
			continue;
		}
		Player* Closest = nullptr;
		Player* Target = nullptr;
		double Gap = 0, TargetGap = 0;
		for (Player& P : Players)
		{
			if (P.Condition != PlayerCondition::Fighting || !P.bHasView)
			{
				continue;
			}
			const double D = Distance(P.View.Position, Foe.Position);
			P.CloseEnemies += !Foe.bPending && D <= Rules.Pacing.CloseRadius;
			if (!Closest || D < Gap)
			{
				Closest = &P;
				Gap = D;
			}
			if (P.Id == Foe.Target)
			{
				Target = &P;
				TargetGap = D;
			}
		}
		if (Fighting > 0 && !Foe.bPending)
		{
			// An enemy counts against whoever it is really chasing, so a kiter carries the whole horde.
			if (Closest && (!Target || Gap < 0.7 * TargetGap))
			{
				Target = Closest;
				Foe.Target = Closest->Id;
			}
			if (Foe.Stands != StandReason::Unknown)
			{
				const double Shift = Dt * (1 - Hurry(Foe.Stands));
				Foe.AnchorAt = std::min(Now, std::max(Foe.AnchorAt, Foe.ActiveAt) + Shift);
				Foe.ActiveAt = Shift < 0 ? std::min(Foe.ActiveAt, Foe.AnchorAt) : Foe.ActiveAt;
				Foe.EngagedAt = std::min(Now, Foe.EngagedAt + std::max(Shift, 0.0));
			}
			if (IsHopeless(Foe, Closest ? Gap : FarAway, Query))
			{
				Requeue(i, true);
				continue;
			}
		}
		if (Target)
		{
			++Target->Enemies;
		}
		++i;
	}
}

double Director::StillSeconds(const Enemy& Foe) const
{
	return Rules.Archetypes[Foe.Archetype].bStandsStill ? 0 : Now - std::max(Foe.AnchorAt, Foe.ActiveAt);
}

double Director::GetStillSeconds(EnemyId Id) const
{
	const int Index = FindEnemy(Id);
	return Index < 0 || Enemies[Index].bPending ? 0 : StillSeconds(Enemies[Index]);
}

bool Director::IsHopeless(Enemy& Foe, double Gap, WorldQuery& Query) const
{
	const WatchTuning& Watch = Rules.Watch;
	const double Still = StillSeconds(Foe);
	if (Now - Foe.WindowAt >= ProgressSeconds)
	{
		// Close is not enough. One that fell through the floor follows the players from below for ever.
		Foe.bCutOff = Now - Foe.ActiveAt >= Watch.UnengagedSeconds && !HasWayToAnyoneNear(Foe, Query);
		if (Foe.WindowDistance - Gap >= ProgressDistance && !Foe.bCutOff)
		{
			Foe.EngagedAt = Now;
		}
		Foe.WindowAt = Now;
		Foe.WindowDistance = Gap;
	}
	if (Gap <= Watch.ContactRadius && Still < Watch.StuckSeconds && !Foe.bCutOff)
	{
		Foe.EngagedAt = Now;
	}
	const double Alone = Now - Foe.EngagedAt;
	if ((Still < Watch.StuckSeconds && Alone < Watch.UnengagedSeconds) || Now < Foe.CheckAt)
	{
		return false;
	}
	if (Still >= Watch.StuckSeconds * Watch.SeenPatience || Alone >= Watch.UnengagedSeconds * Watch.SeenPatience)
	{
		return true;
	}
	Foe.CheckAt = Now + 1;
	return Gap > TouchDistance && std::none_of(Viewers.begin(), Viewers.end(), [&](const Viewer& P)
		{ return InViewCone(P, Foe.Position, Rules.Spawning) && Query.HasLineOfSight(P.Id, Foe.Position); });
}

/** True as well when nobody is near, since that is judged by the distance alone. */
bool Director::HasWayToAnyoneNear(const Enemy& Foe, WorldQuery& Query) const
{
	SpawnPoint From;
	From.Position = Foe.Position;
	bool bAnyone = false;
	for (const Player& P : Players)
	{
		if (P.Condition == PlayerCondition::Fighting && P.bHasView &&
			Distance(P.View.Position, Foe.Position) <= Rules.Watch.ContactRadius)
		{
			bAnyone = true;
			if (Query.PathDistance(From, P.Id) >= 0)
			{
				return true;
			}
		}
	}
	return !bAnyone;
}

// ---------------------------------------------------------------- spawning

void Director::SpawnDue(double Dt, WorldQuery& Query)
{
	if (Fighting == 0 || Ledger.Owed == 0)
	{
		return;
	}
	const double Interval = SpawnIntervalFor(Rules, Round, Fighting) * Fighting;
	const int Limit = GetConcurrentLimit();
	for (Player& P : Players)
	{
		if (P.Condition != PlayerCondition::Fighting)
		{
			continue;
		}
		// Each has their own, or one whom nothing can reach would use up everybody's.
		P.Searches = std::max(1, Rules.Spawning.PathQueriesPerTick / Fighting);
		const double Gain = Dt * SpawnRate(P.Pace, Rules.Pacing) / Interval;
		P.Charge = std::min(P.Charge + Gain, 1 + Gain);
		if (!P.bHasView && P.BlockedSince < 0)
		{
			P.BlockedSince = Now;
		}
	}
	// Every player has their own stream of enemies. Someone who hides or cannot be reached leaves
	// their stream blocked; it is never poured onto the others.
	bool bReady = false;
	for (int Spawned = 0; Spawned < SpawnsPerTick && Ledger.Owed > 0 && Ledger.Pending + Ledger.Alive < Limit;)
	{
		Player* Next = nullptr;
		for (Player& P : Players)
		{
			if (P.Condition == PlayerCondition::Fighting && P.bHasView && P.Charge >= 1 && Now >= P.RetryAt &&
				P.Enemies < std::ceil(Limit * CrowdShare(P.Pace, Rules.Pacing) / Fighting) &&
				(!Next || P.Served < Next->Served))
			{
				Next = &P;
			}
		}
		if (!Next)
		{
			break;
		}
		if (!bReady)
		{
			EnemyPositions.clear();
			for (const Enemy& Foe : Enemies)
			{
				EnemyPositions.push_back(Foe.Position);
			}
			Selector.CountCrowds(EnemyPositions, Rules.Spawning);
			bReady = true;
		}
		const int ViewerIndex = int(std::find_if(Viewers.begin(), Viewers.end(),
			[&](const auto& V) { return V.Id == Next->Id; }) - Viewers.begin());
		bool bNothingReady = false;
		Selector.SetSearches(Next->Searches);
		const bool bSpawned = SpawnFor(*Next, ViewerIndex, Query, bNothingReady);
		Next->Searches = Selector.SearchesLeft();
		if (bSpawned)
		{
			++Spawned;
			continue;
		}
		if (bNothingReady)
		{
			Next->BlockedSince = -1; // Cooldowns and caps pass by themselves.
			break;
		}
		if (Next->BlockedSince < 0)
		{
			Next->BlockedSince = Now;
		}
		// Out of path queries is no answer yet: go on next tick, with what was learned.
		Next->RetryAt = Now + (Next->Searches > 0 ? RetrySeconds : 1e-6);
	}
}

bool Director::SpawnFor(Player& Target, int ViewerIndex, WorldQuery& Query, bool& bNothingReady)
{
	// A random order, each archetype as likely to come first as its share of what is owed.
	int Order[MaxArchetypes];
	int Count = 0, Sum = 0;
	for (int i = 0; i < int(Kinds.size()); ++i)
	{
		const int MaxAlive = Rules.Archetypes[i].MaxAlive;
		if (Kinds[i].Owed > 0 && Now >= Kinds[i].ReadyAt && (MaxAlive == 0 || Kinds[i].Living < MaxAlive))
		{
			Order[Count++] = i;
			Sum += Kinds[i].Owed;
		}
	}
	bNothingReady = Count == 0;
	for (int i = 0; i < Count; ++i)
	{
		int Roll = SpawnRandom.Below(Sum);
		int Pick = i;
		while (Roll >= Kinds[Order[Pick]].Owed)
		{
			Roll -= Kinds[Order[Pick++]].Owed;
		}
		std::swap(Order[i], Order[Pick]);
		Sum -= Kinds[Order[i]].Owed;
	}

	SpawnSelector::Request Wanted;
	Wanted.Viewers = Viewers;
	Wanted.Target = ViewerIndex;
	Wanted.Now = Now;
	Wanted.Noise = SpawnRandom.Next();
	const double Blocked = Target.BlockedSince >= 0 ? Now - Target.BlockedSince : -1;
	const SpawnTier Last = Blocked < Rules.Spawning.VisibleAfterSeconds ? SpawnTier::Relaxed
		: Blocked < 2 * Rules.Spawning.VisibleAfterSeconds ? SpawnTier::Visible : SpawnTier::Exposed;
	for (int Tier = 0; Tier <= int(Last); ++Tier)
	{
		Wanted.Tier = SpawnTier(Tier);
		for (int i = 0; i < Count; ++i)
		{
			Wanted.Archetype = Order[i];
			const int Point = Selector.Select(Wanted, Rules.Spawning, Query);
			if (Point < 0)
			{
				continue;
			}
			const int Index = Order[i];
			const Archetype& Kind = Rules.Archetypes[Index];
			KindState& State = Kinds[Index];
			Selector.MarkUsed(Point, Now, Rules.Spawning.ReuseSeconds);

			Enemy& Foe = Enemies.emplace_back();
			Foe.Id = NextEnemy++;
			Foe.Archetype = Index;
			Foe.bReserved = State.Reserved > 0;
			Foe.Target = Target.Id;
			Foe.Point = Selector.Get(Point).Id;
			Foe.Position = Foe.Anchor = Selector.Get(Point).Position;
			Foe.PendingUntil = Now + Rules.Watch.SpawnConfirmSeconds;

			State.Reserved -= Foe.bReserved;
			Share -= Foe.bReserved ? 0 : double(Kind.Cost) / std::max(1, BudgetPoints);
			--State.Owed;
			++State.Living;
			State.ReadyAt = Now + Kind.CooldownSeconds;
			--Ledger.Owed;
			++Ledger.Pending;

			Target.Charge -= 1;
			Target.Served += 1 / SpawnRate(Target.Pace, Rules.Pacing);
			Target.BlockedSince = -1;
			++Target.Spawned;
			++Target.Enemies;

			// Steps of the golden ratio spread the round's speeds evenly instead of by luck.
			SpeedSpread += GoldenFraction;
			SpeedSpread -= std::floor(SpeedSpread);
			Event& Ordered = Push(EventType::SpawnEnemy);
			Ordered.Enemy = Foe.Id;
			Ordered.Archetype = Index;
			Ordered.Index = Special;
			Ordered.Point = Foe.Point;
			Ordered.Tier = Wanted.Tier;
			Ordered.Player = Target.Id;
			Ordered.Position = Foe.Position;
			Ordered.Health = HealthFor(Rules, Round, std::max(1, Participants), Special, Index);
			Ordered.Speed = SpeedFor(Rules, Round, SpeedSpread) * Kind.SpeedScale *
				(Special >= 0 ? Rules.Specials[Special].SpeedScale : 1);
			return true;
		}
	}
	return false;
}

void Director::CheckStarved(double Dt)
{
	const bool bStarved = Fighting > 0 && Ledger.Owed > 0 && Ledger.Pending + Ledger.Alive == 0 &&
		std::all_of(Players.begin(), Players.end(),
			[](const Player& P) { return P.Condition != PlayerCondition::Fighting || P.BlockedSince >= 0; });
	StarvedSeconds = bStarved ? StarvedSeconds + Dt : 0;
	if (StarvedSeconds >= Rules.Watch.StarveSeconds)
	{
		for (int i = 0; i < int(Kinds.size()); ++i)
		{
			WriteOff(i);
		}
		Push(EventType::Starved);
	}
}

// ---------------------------------------------------------------- drops

void Director::RollDrop(int Index, PlayerId Killer, const Vec3& Position, WorldQuery& Query)
{
	if (Rules.Drops.Kinds.empty())
	{
		return;
	}
	if (Rules.Archetypes[Index].bGuaranteedDrop)
	{
		++DropsDue;
	}
	else if (DropsThisRound + DropsDue < Rules.Drops.MaxPerRound && Now >= NextDropAt &&
		DropRandom.Unit() < DropStep * ++DropMisses)
	{
		DropMisses = 0;
		++DropsDue;
	}
	// A drop nobody could reach waits for the next kill in a better place.
	if (DropsDue > 0 && Query.CanCollect(Killer, Position))
	{
		const int Kind = DrawDrop();
		if (Kind < 0)
		{
			DropsDue = 0;
			return;
		}
		--DropsDue;
		++DropsThisRound;
		++DropKindCounts[Kind];
		NextDropAt = Now + Rules.Drops.MinSecondsBetween;
		Event& Dropped = Push(EventType::Drop);
		Dropped.Index = Kind;
		Dropped.Player = Killer;
		Dropped.Position = Position;
	}
}

/** Draws from a shuffled bag, so every kind turns up before any repeats beyond its tickets. */
int Director::DrawDrop()
{
	const auto IsAllowed = [this](int i)
	{
		const DropKind& Kind = Rules.Drops.Kinds[i];
		return Kind.Tickets > 0 && Kind.UnlockRound <= Round &&
			(Kind.MaxPerRound == 0 || DropKindCounts[i] < Kind.MaxPerRound);
	};
	for (int Attempt = 0; Attempt < 2; ++Attempt)
	{
		const auto Found = std::find_if(DropBag.rbegin(), DropBag.rend(), IsAllowed);
		if (Found != DropBag.rend())
		{
			const int Kind = *Found;
			DropBag.erase(std::next(Found).base());
			return Kind;
		}
		std::vector<int> Bag;
		for (int i = 0; i < int(Rules.Drops.Kinds.size()); ++i)
		{
			if (IsAllowed(i))
			{
				Bag.insert(Bag.end(), Rules.Drops.Kinds[i].Tickets, i);
			}
		}
		for (int i = int(Bag.size()) - 1; i > 0; --i)
		{
			std::swap(Bag[i], Bag[DropRandom.Below(i + 1)]);
		}
		DropBag = std::move(Bag);
	}
	return -1;
}
}
