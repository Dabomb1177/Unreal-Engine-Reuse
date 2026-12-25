#include "Core/Detectors.h"

#include "Core/Statistics.h"

#include <algorithm>

namespace reuse::playtestbots
{
namespace
{
constexpr double EscapeRadius = 75;
constexpr double WalkTest = 0.4, JumpTest = 0.6, CrouchTest = 0.3;
constexpr double Tolerance = 1e-6;
constexpr double HaltRadius = 150;
constexpr double ArrivedSeconds = 3;
constexpr double MaxLuck = 0.001; // Share of flawless runs in which chance alone may look like a deadly place.

std::int64_t ZoneKey(const Vec3& Where, double Size)
{
	const auto Part = [](double Value) { return (std::int64_t(std::floor(Value)) + (1 << 20)) & 0x1fffff; };
	return Part(Where.X / Size) | Part(Where.Y / Size) << 21 | Part(Where.Z / 500) << 42;
}
}

// ---------------------------------------------------------------- stuck

bool StuckWatch::Update(const Observation& Seen, const Action& Applied, double Step, bool bCrowded)
{
	if (!Seen.bAlive || !Seen.bCanMove || !IsSane(Seen.Position))
	{
		Reset();
		return false;
	}
	// A jump on the spot or a short fall is no escape; standing on another level is.
	const double Climbed = std::fabs(Seen.Position.Z - Centre.Z);
	if (!bStarted || Distance2D(Seen.Position, Centre) > EscapeRadius || Climbed > (Seen.bGrounded ? 45 : 300))
	{
		Reset();
		Centre = Seen.Position;
		bStarted = true;
		return false;
	}
	if (Applied.Move == 0 || bCrowded)
	{
		return false;
	}
	const auto Sector = std::size_t(std::lround(Applied.MoveYaw() / 45)) % Sectors;
	auto& Tried = Applied.Buttons & ButtonCrouch ? Crouched : Applied.Buttons & ButtonJump ? Jumped : Walked;
	Tried[Sector] += Step;
	Effort += Step;
	for (std::size_t S = 0; S < Sectors; ++S)
	{
		if (Walked[S] < WalkTest - Tolerance || Jumped[S] < JumpTest - Tolerance || (S % 2 == 0 && Crouched[S] < CrouchTest - Tolerance))
		{
			return false;
		}
	}
	Reset();
	Centre = Seen.Position;
	return true;
}

Action StuckWatch::Test() const
{
	Action Result;
	const auto Try = [&](std::size_t Sector, std::uint8_t Buttons)
	{
		Result.MoveToward(double(Sector) * 45);
		Result.Look(double(Sector) * 45, 0);
		Result.Buttons = Buttons;
		return Result;
	};
	for (const std::size_t S : {0, 4, 2, 6, 1, 5, 3, 7})
	{
		if (Walked[S] < WalkTest - Tolerance) { return Try(S, 0); }
		if (Jumped[S] < JumpTest - Tolerance) { return Try(S, ButtonJump); }
	}
	for (const std::size_t S : {0, 2, 4, 6})
	{
		if (Crouched[S] < CrouchTest - Tolerance) { return Try(S, ButtonCrouch); }
	}
	return Result;
}

// ---------------------------------------------------------------- falling out

bool FallWatch::Update(const Observation& Seen, double Step)
{
	const bool bValid = Seen.bAlive && IsSane(Seen.Position);
	if (bValid && (Seen.bGrounded || !bHasGround))
	{
		Ground = Seen.Position;
		bHasGround = true;
		bReported = false;
		NothingBelow = 0;
		return false;
	}
	if (bValid)
	{
		NothingBelow = Seen.bFloorBelow ? 0 : NothingBelow + Step;
	}
	// Dying on the way down counts too: that is the level's kill height.
	const bool bGone = bValid ? Ground.Z - Seen.Position.Z > 300 : !Seen.bAlive;
	if (bReported || !bHasGround || NothingBelow <= Step || !bGone)
	{
		return false;
	}
	bReported = true;
	return true;
}

// ---------------------------------------------------------------- enemies

void AttentionWatch::Update(int Bot, const Observation& Seen, double Step)
{
	bAny |= !Seen.Threats.empty();
	if (Bot < 0 || Bot > 4096)
	{
		return;
	}
	if (Bot >= int(Bots.size()))
	{
		Bots.resize(std::size_t(Bot) + 1);
	}
	PerBot& Player = Bots[std::size_t(Bot)];
	const double Health = std::isfinite(Seen.Health) ? Seen.Health : 0;
	if (Health < Player.Health - 0.001)
	{
		++Player.Harm;
		++Losses;
	}
	Player.Health = Health;
	const bool bInReach = std::any_of(Seen.Threats.begin(), Seen.Threats.end(), [&](const Threat& Enemy) { return Enemy.bVisible && Distance(Enemy.Position, Seen.Position) <= Enemy.Reach; });
	Player.InReach += bInReach ? Step : 0;
}

void AttentionWatch::Killed(int Bot)
{
	++Deaths;
	if (Bot >= 0 && Bot < int(Bots.size()))
	{
		++Bots[std::size_t(Bot)].Harm;
		Bots[std::size_t(Bot)].Health = 0; // Whoever comes back starts afresh.
	}
}

void AttentionWatch::AddApproach(double Nearer, double Way, double Seconds)
{
	Approached += Nearer;
	Walked += Way;
	Far += Seconds;
}

double AttentionWatch::SecondsInReach() const
{
	double Sum = 0;
	for (const PerBot& Each : Bots) { Sum += Each.InReach; }
	return Sum;
}

bool AttentionWatch::AreAllIgnored() const
{
	// Hunters come nearer with nearly every step. Those who stroll about do now and then, and some just stand.
	const bool bNobodyComes = Far >= 120 && Approached < 0.25 * Walked + 10 * Far;
	return Losses == 0 && Deaths == 0 && (SecondsInReach() >= Enough || bNobodyComes);
}

std::vector<int> AttentionWatch::Ignored() const
{
	std::vector<int> Result;
	for (std::size_t I = 0; I < Bots.size() && Losses + Deaths >= 5; ++I)
	{
		if (Bots[I].Harm == 0 && Bots[I].InReach >= Enough) { Result.push_back(int(I)); }
	}
	return Result;
}

void ThreatTracker::See(const Threat& Seen, const Vec3& Player, double Time)
{
	if (!IsSane(Seen.Position) || !IsSane(Player))
	{
		return;
	}
	const auto [Found, bNew] = Tracks.try_emplace(Seen.Id);
	Track& Now = Found->second;
	if (bNew)
	{
		Order.push_back(Seen.Id);
		Now.HaltedAt = Now.Before = Seen.Position;
		Now.HaltedSince = Now.FirstSeen = Time;
	}
	else if (Now.LastSeen == Time)
	{
		if (Distance(Player, Now.Position) < Distance(Now.Player, Now.Position))
		{
			Now.Player = Player;
		}
	}
	else
	{
		Now.Travelled += std::min(Distance(Seen.Position, Now.Position), 200.0);
		Now.Before = Now.Position;
	}
	if (Now.LastSeen != Time)
	{
		Now.Player = Player;
	}
	Now.Position = Seen.Position;
	Now.LastSeen = Time;
	Now.Reach = std::isfinite(Seen.Reach) ? std::clamp(Seen.Reach, 0.0, 1e5) : 100;
	if (Distance(Seen.Position, Now.HaltedAt) > HaltRadius || Seen.bHunting != Now.bHunting)
	{
		Now.HaltedAt = Seen.Position;
		Now.HaltedSince = Time;
		Now.bReported = false;
	}
	Now.bHunting = Seen.bHunting;
	if (Distance2D(Seen.Position, Player) <= std::max(GatherRadius, Now.Reach))
	{
		Now.LastNear = Time;
	}
}

void ThreatTracker::EndStep(double Time, double Step, AttentionWatch& Attention)
{
	std::erase_if(Order, [&](std::uint32_t Id)
	{
		const auto Found = Tracks.find(Id);
		const Track& Each = Found->second;
		if (const double Gap = Distance(Each.Before, Each.Player); Time - Each.LastSeen < 1.5 * Step && Each.FirstSeen < Each.LastSeen && Gap > GatherRadius)
		{
			const double Walked = Distance(Each.Position, Each.Before);
			if (Walked < 200) { Attention.AddApproach(Gap - Distance(Each.Position, Each.Player), Walked, Step); }
		}
		if (Time - Found->second.LastSeen <= 2)
		{
			return false;
		}
		Tracks.erase(Found);
		return true;
	});
}

ThreatTracker::Surroundings ThreatTracker::Around(const Vec3& Player, double Time, double Since) const
{
	Surroundings Result;
	for (const std::uint32_t Id : Order)
	{
		const Track& Each = Tracks.at(Id);
		if (Each.bHunting)
		{
			const bool bArrived = Distance2D(Each.Position, Player) <= GatherRadius && Time - Each.HaltedSince >= ArrivedSeconds && Each.HaltedSince >= Since;
			Result.Halted += bArrived && std::none_of(Snags.begin(), Snags.end(), [&](const Vec3& Where) { return SameProblem(Problem::EnemyStuck, Where, Problem::EnemyStuck, Each.Position); });
			Result.bContact |= Distance(Each.Position, Player) <= Each.Reach;
		}
	}
	return Result;
}

std::vector<ThreatTracker::Halt> ThreatTracker::TakeHalted(double Time, double MinSeconds)
{
	std::vector<Halt> Result;
	for (const std::uint32_t Id : Order)
	{
		Track& Each = Tracks.at(Id);
		const double Gap = Distance2D(Each.Position, Each.Player);
		// Near a player it may simply have arrived. If it never got around, it may be meant to stand there.
		if (!Each.bHunting || Each.bReported || Time - std::max(Each.HaltedSince, Each.LastNear) < MinSeconds || Each.Travelled < 300)
		{
			continue;
		}
		const bool bQueueing = std::any_of(Order.begin(), Order.end(), [&](std::uint32_t OtherId)
		{
			const Track& Other = Tracks.at(OtherId);
			return OtherId != Id && Distance(Other.Position, Each.Position) < 130 && Distance2D(Other.Position, Other.Player) < Gap;
		});
		if (!bQueueing)
		{
			Each.bReported = true;
			Result.push_back({Each.Position, Time - Each.HaltedSince});
			if (std::none_of(Snags.begin(), Snags.end(), [&](const Vec3& Where) { return SameProblem(Problem::EnemyStuck, Where, Problem::EnemyStuck, Each.Position); }))
			{
				Snags.push_back(Each.Position);
			}
		}
	}
	return Result;
}

bool ThreatTracker::Straggler(int Few, Vec3& Where) const
{
	if (Order.empty() || int(Order.size()) > Few)
	{
		return false;
	}
	Where = Tracks.at(Order.front()).Position;
	return true;
}

bool SafeSpotWatch::Update(const Observation& Seen, const ThreatTracker& Threats, double Time, double Step, double MinSeconds, int MinEnemies)
{
	const bool bLeft = !Seen.bAlive || !IsSane(Seen.Position) || Distance(Seen.Position, Centre) > 150;
	if (bLeft)
	{
		bReported = false;
		Since = Time;
	}
	const ThreatTracker::Surroundings Enemies = Threats.Around(Seen.Position, Time, Since);
	if (bLeft || Enemies.bContact || Seen.Health < Health - 0.001)
	{
		Proof = Watched = 0;
		Most = 0;
	}
	Health = Seen.Health;
	if (Proof == 0)
	{
		Centre = Seen.Position;
	}
	// Enemies come and go, distracted by other players, so what counts is the time they spent here in vain altogether.
	Proof += Step * Enemies.Halted;
	Watched += Proof > 0 ? Step : 0;
	Most = std::max(Most, Enemies.Halted);
	if (bReported || Most < MinEnemies || Watched < MinSeconds || Proof < MinSeconds * MinEnemies)
	{
		return false;
	}
	bReported = true;
	return true;
}

// ---------------------------------------------------------------- progress

bool ProgressWatch::Update(double Progress, bool bPlaying, double Step, double MinSeconds)
{
	if (!std::isfinite(Progress) || Progress < 0)
	{
		return false;
	}
	if (Progress != Last)
	{
		if (Progress > Last && Last >= 0 && !bReported)
		{
			Longest = std::max(Longest, Pause);
		}
		Last = Progress;
		Pause = 0;
		bReported = false;
		return false;
	}
	Pause += bPlaying ? Step : 0;
	if (bReported || Pause < std::max(MinSeconds, 4 * Longest))
	{
		return false;
	}
	bReported = true;
	return true;
}

// ---------------------------------------------------------------- fights

void FightStats::Forget(int Bot)
{
	if (Bot >= 0 && Bot < int(Bots.size()))
	{
		Bots[std::size_t(Bot)] = {};
	}
}

bool FightStats::Update(int Bot, const Observation& Seen, int Stage, bool bUnderPressure, bool bWarned, double Step)
{
	if (Bot < 0 || Bot > 4096 || !(Step > 0))
	{
		return false;
	}
	if (Bot >= int(Bots.size()))
	{
		Bots.resize(std::size_t(Bot) + 1);
	}
	PerBot& Player = Bots[std::size_t(Bot)];
	const bool bValid = Seen.bAlive && IsSane(Seen.Position) && std::isfinite(Seen.Health);
	if (bValid)
	{
		Player.Position = Seen.Position;
		Player.SincePressure = bUnderPressure ? 0 : Player.SincePressure + Step;
		Player.WarnedFor = bWarned ? Player.WarnedFor + Step : 0;
	}
	else if (!Player.bWasAlive)
	{
		return false;
	}
	Stage = std::clamp(Stage, 0, 999);
	if (Stage >= int(Stages.size()))
	{
		Stages.resize(std::size_t(Stage) + 1);
	}
	Tally& Here = Zones[std::uint64_t(ZoneKey(Player.Position, ZoneSize))];
	Tally& Now = Stages[std::size_t(Stage)];
	if (bValid && bUnderPressure)
	{
		Here.Seconds += Step;
		Now.Seconds += Step;
		AllSeconds += Step;
	}
	const bool bDied = !bValid && Player.SincePressure < 3;
	const double Warning = Player.WarnedFor;
	if (bDied)
	{
		++AllDeaths;
		++Now.Deaths;
		++Here.Deaths;
		Here.Sum = Here.Sum + Player.Position;
	}

	// Health half a second ago against now.
	const int Window = std::clamp(int(std::lround(0.5 / Step)), 1, int(Player.Health.size()) - 1);
	const double Health = bValid ? std::clamp(Seen.Health, 0.0, 1.0) : 0;
	const std::size_t Size = Player.Health.size();
	const double Before = Player.Samples >= Window ? Player.Health[std::size_t(Player.Samples - Window) % Size] : 0;
	Player.Health[std::size_t(Player.Samples) % Size] = Health;
	++Player.Samples;
	Player.bWasAlive = bValid;
	if ((!bValid && !bDied) || Before < 0.8 || Before - Health < 0.7)
	{
		if (!bValid) { Player.Samples = 0; }
		return false;
	}
	Player.Samples = 0; // One burst counts once.
	return Warning < 1;
}

std::vector<FightStats::Outlier> FightStats::DeadlyZones() const
{
	std::vector<Outlier> Result;
	for (const auto& [Key, Zone] : Zones)
	{
		const double Elsewhere = AllSeconds - Zone.Seconds;
		if (Zone.Deaths < 5 || !(Elsewhere > 0))
		{
			continue;
		}
		const double Rate = (AllDeaths - Zone.Deaths + 0.5) / Elsewhere;
		const double Expected = Rate * Zone.Seconds;
		// Some places are always deadlier than others. How much they differ here decides what counts as too much; that they
		// differ by about 70% is assumed until the level shows more.
		double Excess = 0, Scale = 0;
		for (const auto& [OtherKey, Other] : Zones)
		{
			if (OtherKey != Key)
			{
				const double Usual = Rate * Other.Seconds;
				Excess += (Other.Deaths - Usual) * (Other.Deaths - Usual) - Usual;
				Scale += Usual * Usual;
			}
		}
		const double Variation = std::clamp(Scale > 0 ? Excess / Scale : 0, 0.5, 10.0);
		const double Chance = VariedPoissonTail(Zone.Deaths, Expected, Variation) * double(Zones.size());
		if (Zone.Deaths >= 3 * Expected && Chance < MaxLuck)
		{
			Result.push_back({Zone.Sum * (1.0 / Zone.Deaths), -1, Zone.Deaths, Expected, Chance});
		}
	}
	std::sort(Result.begin(), Result.end(), [](const Outlier& A, const Outlier& B) { return std::tie(A.Chance, A.Where.X, A.Where.Y) < std::tie(B.Chance, B.Where.X, B.Where.Y); });
	return Result;
}

std::vector<FightStats::Outlier> FightStats::DeadlyStages() const
{
	std::vector<Outlier> Result;
	for (std::size_t I = 1; I + 1 < Stages.size(); ++I)
	{
		const Tally& Now = Stages[I];
		double Expected = 0;
		Tally Around;
		bool bComparable = true;
		for (const Tally* Other : {&Stages[I - 1], &Stages[I + 1]})
		{
			// Too little play in a neighbour proves nothing.
			bComparable &= Other->Seconds >= 0.25 * Now.Seconds && Now.Seconds > 0;
			if (bComparable)
			{
				Around.Deaths += Other->Deaths;
				Around.Seconds += Other->Seconds;
				Expected = std::max(Expected, (Other->Deaths + 0.5) / Other->Seconds * Now.Seconds);
			}
		}
		const double Chance = bComparable ? BinomialTail(Now.Deaths, Now.Deaths + Around.Deaths, Now.Seconds / (Now.Seconds + Around.Seconds)) * double(Stages.size()) : 1;
		if (Now.Deaths >= 3 && Now.Deaths >= 3 * Expected && Chance < MaxLuck)
		{
			Result.push_back({{}, int(I), Now.Deaths, Expected, Chance});
		}
	}
	return Result;
}

// ---------------------------------------------------------------- frame times

namespace
{
constexpr double FirstBucketMs = 0.5;
const double BucketRatio = std::log(1.08);
}

void FrameStats::Histogram::Add(double Milliseconds)
{
	const double Position = std::log(std::max(Milliseconds, FirstBucketMs) / FirstBucketMs) / BucketRatio;
	++Buckets[std::min(std::size_t(Position), Buckets.size() - 1)];
	++Total;
}

double FrameStats::Histogram::Quantile(double Share) const
{
	const double Target = std::clamp(Share, 0.0, 1.0) * double(Total);
	double Below = 0;
	for (std::size_t I = 0; I < Buckets.size(); ++I)
	{
		if (Buckets[I] > 0 && Below + Buckets[I] >= Target)
		{
			return FirstBucketMs * std::exp(BucketRatio * (double(I) + (Target - Below) / Buckets[I]));
		}
		Below += Buckets[I];
	}
	return 0;
}

Vec3 FrameStats::ZoneCentre(std::int64_t Key)
{
	const auto Part = [&](int Shift) { return double((Key >> Shift) & 0x1fffff) - (1 << 20) + 0.5; };
	return {Part(0) * 1000, Part(21) * 1000, Part(42) * 500};
}

void FrameStats::Add(const Vec3& Where, double Milliseconds, double Time)
{
	if (!std::isfinite(Milliseconds) || Milliseconds <= 0 || !IsSane(Where) || !std::isfinite(Time))
	{
		return;
	}
	Zone& Here = Zones[ZoneKey(Where, 1000)];
	if (Time - Here.LastTime > 10)
	{
		++Here.Visits;
		Here.bFrozenNow = false;
	}
	Here.LastTime = Time;
	Here.Times.Add(Milliseconds);
	All.Add(Milliseconds);
	if (Here.Visits < 2)
	{
		return;
	}
	++Here.LaterFrames;
	++AllLaterFrames;
	if (All.Total > 300 && Milliseconds > 100 && Milliseconds > 4 * All.Quantile(0.5))
	{
		// One cause often holds up several frames, so a visit counts once.
		Here.Frozen += !Here.bFrozenNow;
		AllFrozen += !Here.bFrozenNow;
		Here.bFrozenNow = true;
		Here.Worst = std::max(Here.Worst, Milliseconds);
	}
}

std::vector<FrameStats::Slow> FrameStats::SlowZones(double BudgetMs) const
{
	std::vector<Slow> Result;
	const double Typical = All.Quantile(0.5);
	for (const auto& [Key, Place] : Zones)
	{
		const double Middle = Place.Times.Quantile(0.5);
		if (Place.Visits >= 2 && Place.Times.Total >= 200 && Middle > BudgetMs && Middle > 1.5 * Typical)
		{
			Result.push_back({ZoneCentre(Key), Middle, Place.Visits, 0});
		}
	}
	std::sort(Result.begin(), Result.end(), [](const Slow& A, const Slow& B) { return std::tie(B.Milliseconds, A.Where.X, A.Where.Y, A.Where.Z) < std::tie(A.Milliseconds, B.Where.X, B.Where.Y, B.Where.Z); });
	return Result;
}

std::vector<FrameStats::Slow> FrameStats::HitchZones() const
{
	std::vector<Slow> Result;
	for (const auto& [Key, Place] : Zones)
	{
		const double RateElsewhere = (AllFrozen - Place.Frozen + 1.0) / double(AllLaterFrames - Place.LaterFrames + 1);
		if (Place.Frozen >= 3 && PoissonTail(Place.Frozen, RateElsewhere * double(Place.LaterFrames)) * double(Zones.size()) < MaxLuck)
		{
			Result.push_back({ZoneCentre(Key), Place.Worst, Place.Visits, Place.Frozen});
		}
	}
	std::sort(Result.begin(), Result.end(), [](const Slow& A, const Slow& B) { return std::tie(B.Frozen, A.Where.X, A.Where.Y, A.Where.Z) < std::tie(A.Frozen, B.Where.X, B.Where.Y, B.Where.Z); });
	return Result;
}

std::vector<FrameStats::ZoneTime> FrameStats::ZoneTimes() const
{
	std::vector<ZoneTime> Result;
	for (const auto& [Key, Place] : Zones)
	{
		if (Place.Times.Total >= 200)
		{
			Result.push_back({Key, Place.Times.Quantile(0.5)});
		}
	}
	std::sort(Result.begin(), Result.end(), [](const ZoneTime& A, const ZoneTime& B) { return A.Zone < B.Zone; });
	return Result;
}

// ---------------------------------------------------------------- memory

void MemoryWatch::Add(double Megabytes, double Time)
{
	if (!std::isfinite(Megabytes) || !std::isfinite(Time) || Megabytes < 0)
	{
		return;
	}
	if (!bHasLow)
	{
		Low = {Time, Megabytes};
		bHasLow = true;
		Interval = 5;
		return;
	}
	const double Began = Points.empty() ? Low.Time : Points.back().Time;
	if (Time - Began < Interval)
	{
		Low.Megabytes = std::min(Low.Megabytes, Megabytes);
		return;
	}
	Points.push_back({Time, Low.Megabytes});
	Low = {Time, Megabytes};
	if (Points.size() >= 256)
	{
		for (std::size_t I = 0; I < Points.size() / 2; ++I)
		{
			Points[I] = {Points[2 * I + 1].Time, std::min(Points[2 * I].Megabytes, Points[2 * I + 1].Megabytes)};
		}
		Points.resize(Points.size() / 2);
		Interval *= 2;
	}
}

double MemoryWatch::LeakPerHour(double MinMegabytes) const
{
	// The first quarter is warm-up. The rest is cut into six parts longer than a garbage collection cycle, whose lowest
	// values are what is never freed. All must rise, the later ones not much slower: growth that levels off is no leak.
	constexpr std::size_t Parts = 6;
	const std::span<const Point> Steady = std::span<const Point>(Points).subspan(Points.size() / 4);
	const std::size_t Size = Steady.size() / Parts;
	if (Size < 3 || Steady.back().Time - Steady.front().Time < Parts * 75)
	{
		return 0;
	}
	std::array<double, Parts> Lowest{};
	double LargestRise = 0;
	for (std::size_t I = 0; I < Parts; ++I)
	{
		const auto Part = Steady.subspan(I * Size, Size);
		Lowest[I] = std::min_element(Part.begin(), Part.end(), [](const Point& A, const Point& B) { return A.Megabytes < B.Megabytes; })->Megabytes;
		if (I > 0 && Lowest[I] <= Lowest[I - 1])
		{
			return 0;
		}
		LargestRise = I > 0 ? std::max(LargestRise, Lowest[I] - Lowest[I - 1]) : 0;
	}
	const double Early = Lowest[2] - Lowest[0], Late = Lowest[5] - Lowest[3], Growth = Lowest[5] - Lowest[0];
	if (Growth < MinMegabytes || Late < 0.6 * Early || LargestRise > 0.6 * Growth)
	{
		return 0;
	}
	return Growth / (Steady[5 * Size].Time - Steady[0].Time) * 3600;
}
}
