#include "Core/RoundTuning.h"

#include <algorithm>
#include <cmath>

namespace reuse::rounddirector
{
namespace
{
constexpr int MaxBudget = 20000;

double GrowthAt(const GrowthCurve& Curve, int Round)
{
	const double R = std::clamp(Round, 1, MaxRound);
	const double Linear = Curve.Start + Curve.PerRound * (R - 1);
	const double Exponent = std::max(0.0, R - Curve.GrowthFrom) * std::log(Curve.Growth);
	return Linear * std::exp(std::clamp(Exponent, -500.0, 500.0));
}

double PlayerScale(const GrowthCurve& Curve, int Players)
{
	return std::max(0.05, 1 + Curve.PerExtraPlayer * (std::clamp(Players, 1, MaxPlayers) - 1));
}

/** Collects repairs, so that one line both checks a value and reports it. */
struct Repairs
{
	std::vector<std::string> Notes;

	void Note(const std::string& Name, const char* Why) { Notes.push_back(Name + " " + Why); }

	void Range(double& Value, double Low, double High, double Fallback, const std::string& Name)
	{
		const double Before = Value;
		Value = std::clamp(std::isfinite(Value) ? Value : Fallback, Low, High);
		if (!(Before == Value))
		{
			Note(Name, "was outside its range");
		}
	}
	void Range(int& Value, int Low, int High, const std::string& Name)
	{
		const int Before = Value;
		Value = std::clamp(Value, Low, High);
		if (Before != Value)
		{
			Note(Name, "was outside its range");
		}
	}
	void Curve(GrowthCurve& C, bool bRising, double LowestLimit, double HighestLimit, const GrowthCurve& Default,
		const std::string& Name)
	{
		Range(C.Start, LowestLimit, HighestLimit, Default.Start, Name + ".Start");
		Range(C.PerRound, bRising ? 0 : -1e9, bRising ? 1e9 : 0, 0, Name + ".PerRound");
		Range(C.GrowthFrom, 1, MaxRound, Name + ".GrowthFrom");
		Range(C.Growth, bRising ? 1 : 0.01, bRising ? 100 : 1, 1, Name + ".Growth");
		Range(C.Limit, bRising ? C.Start : LowestLimit, bRising ? HighestLimit : C.Start, Default.Limit, Name + ".Limit");
		Range(C.PerExtraPlayer, bRising ? 0 : -1, bRising ? 10 : 0, 0, Name + ".PerExtraPlayer");
	}
};
}

Tuning::Tuning()
{
	Speeds = {{120, 1, 1, 1}, {230, 2, 8, 1}, {380, 5, 20, 1}, {520, 12, 50, 0.9}};
	Archetype Basic;
	Basic.Name = "Basic";
	Archetypes.push_back(Basic);
}

std::vector<std::string> Sanitize(Tuning& V)
{
	const Tuning Default;
	Repairs Fix;

	Fix.Curve(V.Budget, true, 1, MaxBudget, Default.Budget, "Budget");
	Fix.Curve(V.Concurrent, true, 1, 100000, Default.Concurrent, "Concurrent");
	Fix.Curve(V.Health, true, 0.001, 1e30, Default.Health, "Health");
	Fix.Curve(V.SpawnInterval, false, 0.01, 60, Default.SpawnInterval, "SpawnInterval");
	Fix.Range(V.MaxConcurrent, 1, 1000, "MaxConcurrent");
	Fix.Range(V.HealthLimit, 1, 1e30, ExactFloatHealth, "HealthLimit");

	if (V.Speeds.empty())
	{
		V.Speeds = Default.Speeds;
		Fix.Note("Speeds", "was empty");
	}
	V.Speeds[0].MaxShare = 1;
	V.Speeds[0].FirstRound = V.Speeds[0].FullRound = 1;
	for (std::size_t i = 0; i < V.Speeds.size(); ++i)
	{
		SpeedTier& Tier = V.Speeds[i];
		const std::string Name = "Speeds[" + std::to_string(i) + "]";
		Fix.Range(Tier.Speed, i ? V.Speeds[i - 1].Speed : 1, 100000, i ? V.Speeds[i - 1].Speed : 120, Name + ".Speed");
		Fix.Range(Tier.FirstRound, 1, MaxRound, Name + ".FirstRound");
		Fix.Range(Tier.FullRound, Tier.FirstRound, MaxRound, Name + ".FullRound");
		Fix.Range(Tier.MaxShare, 0, 1, 1, Name + ".MaxShare");
	}

	if (V.Archetypes.empty())
	{
		V.Archetypes = Default.Archetypes;
		Fix.Note("Archetypes", "was empty");
	}
	if (V.Archetypes.size() > std::size_t(MaxArchetypes))
	{
		V.Archetypes.resize(MaxArchetypes);
		Fix.Note("Archetypes", "had more than 64 entries");
	}
	int Earliest = MaxRound;
	bool bAnyWeight = false;
	for (Archetype& Kind : V.Archetypes)
	{
		const std::string Name = "Archetype " + Kind.Name;
		Fix.Range(Kind.Cost, 1, MaxBudget, Name + ".Cost");
		Fix.Range(Kind.UnlockRound, 1, MaxRound, Name + ".UnlockRound");
		Fix.Range(Kind.Weight, 0, 1e6, 1, Name + ".Weight");
		Fix.Range(Kind.MaxAlive, 0, 100000, Name + ".MaxAlive");
		Fix.Range(Kind.MaxPerRound, 0, MaxBudget, Name + ".MaxPerRound");
		Fix.Range(Kind.CooldownSeconds, 0, 600, 0, Name + ".CooldownSeconds");
		Fix.Range(Kind.HealthScale, 0.001, 1e6, 1, Name + ".HealthScale");
		Fix.Range(Kind.SpeedScale, 0.01, 100, 1, Name + ".SpeedScale");
		if (Kind.Weight > 0)
		{
			bAnyWeight = true;
			Earliest = std::min(Earliest, Kind.UnlockRound);
		}
	}
	if (!bAnyWeight)
	{
		V.Archetypes[0].Weight = 1;
		Earliest = V.Archetypes[0].UnlockRound;
		Fix.Note("Archetypes", "all had weight 0, so the first one got weight 1");
	}
	if (Earliest > 1)
	{
		for (Archetype& Kind : V.Archetypes)
		{
			if (Kind.Weight > 0 && Kind.UnlockRound == Earliest)
			{
				Kind.UnlockRound = 1;
			}
		}
		Fix.Note("Archetypes", "had none unlocked in round 1, so the earliest is");
	}

	const int KindCount = int(V.Archetypes.size());
	for (SpecialRound& Special : V.Specials)
	{
		const std::string Name = "Special " + Special.Name;
		Fix.Range(Special.FirstRound, 1, MaxRound, Name + ".FirstRound");
		Fix.Range(Special.MinGap, 1, MaxRound, Name + ".MinGap");
		Fix.Range(Special.MaxGap, Special.MinGap, MaxRound, Name + ".MaxGap");
		Fix.Range(Special.CountScale, 0, 100, 1, Name + ".CountScale");
		Fix.Range(Special.HealthScale, 0.001, 1000, 1, Name + ".HealthScale");
		Fix.Range(Special.SpeedScale, 0.01, 100, 1, Name + ".SpeedScale");
		Fix.Range(Special.BossArchetype, -1, KindCount - 1, Name + ".BossArchetype");
		Fix.Range(Special.BossCount, 1, 1000, Name + ".BossCount");
		Fix.Range(Special.BossPerExtraPlayer, 0, 10, 0, Name + ".BossPerExtraPlayer");
		if (std::erase_if(Special.Archetypes, [KindCount](int i) { return i < 0 || i >= KindCount; }))
		{
			Fix.Note(Name + ".Archetypes", "named an archetype that does not exist");
		}
	}
	Fix.Range(V.MinRoundsBetweenSpecials, 0, 1000, "MinRoundsBetweenSpecials");

	Fix.Range(V.Drops.ChancePerKill, 0, 1, 0, "Drops.ChancePerKill");
	Fix.Range(V.Drops.MaxPerRound, 0, 100000, "Drops.MaxPerRound");
	Fix.Range(V.Drops.MinSecondsBetween, 0, 3600, 0, "Drops.MinSecondsBetween");
	if (V.Drops.Kinds.size() > 256)
	{
		V.Drops.Kinds.resize(256);
		Fix.Note("Drops.Kinds", "had more than 256 entries");
	}
	for (DropKind& Kind : V.Drops.Kinds)
	{
		Fix.Range(Kind.Tickets, 0, 100, "Drop " + Kind.Name + ".Tickets");
		Fix.Range(Kind.UnlockRound, 1, MaxRound, "Drop " + Kind.Name + ".UnlockRound");
		Fix.Range(Kind.MaxPerRound, 0, 100000, "Drop " + Kind.Name + ".MaxPerRound");
	}

	FlowTuning& Flow = V.Flow;
	Fix.Range(Flow.WarmupSeconds, 0, 86400, Default.Flow.WarmupSeconds, "WarmupSeconds");
	Fix.Range(Flow.IntermissionSeconds, 0, 86400, Default.Flow.IntermissionSeconds, "IntermissionSeconds");
	Fix.Range(Flow.GameOverDelay, 0, 3600, Default.Flow.GameOverDelay, "GameOverDelay");
	Fix.Range(Flow.NobodyReadySeconds, 0, 86400, Default.Flow.NobodyReadySeconds, "NobodyReadySeconds");
	Fix.Range(Flow.AbandonSeconds, 0, 86400, Default.Flow.AbandonSeconds, "AbandonSeconds");
	Fix.Range(Flow.AutoRestartSeconds, 0, 86400, 0, "AutoRestartSeconds");
	Fix.Range(Flow.FinalRound, 0, MaxRound, "FinalRound");

	PacingTuning& Pace = V.Pacing;
	Fix.Range(Pace.HarmPerHealthBar, 0, 10, Default.Pacing.HarmPerHealthBar, "Pacing.HarmPerHealthBar");
	Fix.Range(Pace.HarmPerTeammateDown, 0, 1, 0, "Pacing.HarmPerTeammateDown");
	Fix.Range(Pace.PressurePerNearMiss, 0, 1, 0, "Pacing.PressurePerNearMiss");
	Fix.Range(Pace.PressurePerCloseKill, 0, 1, 0, "Pacing.PressurePerCloseKill");
	Fix.Range(Pace.CloseRadius, 0, 1e5, Default.Pacing.CloseRadius, "Pacing.CloseRadius");
	Fix.Range(Pace.CloseEnemiesForFullPressure, 1, 1000, "Pacing.CloseEnemiesForFullPressure");
	Fix.Range(Pace.EmptyAmmoPressure, 0, 1, 0, "Pacing.EmptyAmmoPressure");
	Fix.Range(Pace.PeakAt, 0.05, 1, Default.Pacing.PeakAt, "Pacing.PeakAt");
	Fix.Range(Pace.CalmAt, 0, Pace.PeakAt, 0, "Pacing.CalmAt");
	Fix.Range(Pace.PressureCeiling, 0, Pace.PeakAt * 0.95, 0, "Pacing.PressureCeiling");
	Fix.Range(Pace.HalfLifeSeconds, 0.1, 3600, Default.Pacing.HalfLifeSeconds, "Pacing.HalfLifeSeconds");
	Fix.Range(Pace.PeakSeconds, 0, 3600, Default.Pacing.PeakSeconds, "Pacing.PeakSeconds");
	Fix.Range(Pace.MinReliefSeconds, 0, 3600, Default.Pacing.MinReliefSeconds, "Pacing.MinReliefSeconds");
	Fix.Range(Pace.MaxReliefSeconds, Pace.MinReliefSeconds, 3600, Pace.MinReliefSeconds, "Pacing.MaxReliefSeconds");
	Fix.Range(Pace.MinBuildSeconds, 0, 3600, Default.Pacing.MinBuildSeconds, "Pacing.MinBuildSeconds");
	Fix.Range(Pace.RampSeconds, 0, 3600, Default.Pacing.RampSeconds, "Pacing.RampSeconds");
	Fix.Range(Pace.ReliefRate, 0.05, 1, Default.Pacing.ReliefRate, "Pacing.ReliefRate");
	Fix.Range(Pace.ReliefCrowd, 0.05, 1, Default.Pacing.ReliefCrowd, "Pacing.ReliefCrowd");

	SpawnTuning& Spawn = V.Spawning;
	Fix.Range(Spawn.MinDistance, 0, 1e6, Default.Spawning.MinDistance, "Spawning.MinDistance");
	Fix.Range(Spawn.FloorHeight, 0, 1e6, Default.Spawning.FloorHeight, "Spawning.FloorHeight");
	Fix.Range(Spawn.IdealMin, Spawn.MinDistance, 1e6, Spawn.MinDistance, "Spawning.IdealMin");
	Fix.Range(Spawn.IdealMax, Spawn.IdealMin, 1e6, Spawn.IdealMin, "Spawning.IdealMax");
	Fix.Range(Spawn.MaxDistance, Spawn.IdealMax, 1e7, Spawn.IdealMax, "Spawning.MaxDistance");
	Fix.Range(Spawn.ViewHalfAngleDegrees, 0, 180, Default.Spawning.ViewHalfAngleDegrees, "Spawning.ViewHalfAngleDegrees");
	Fix.Range(Spawn.ViewDistance, 0, 1e7, Default.Spawning.ViewDistance, "Spawning.ViewDistance");
	Fix.Range(Spawn.JustSeenSeconds, 0, 60, Default.Spawning.JustSeenSeconds, "Spawning.JustSeenSeconds");
	Fix.Range(Spawn.ReuseSeconds, 0, 600, Default.Spawning.ReuseSeconds, "Spawning.ReuseSeconds");
	Fix.Range(Spawn.RecentSeconds, 0.1, 3600, Default.Spawning.RecentSeconds, "Spawning.RecentSeconds");
	Fix.Range(Spawn.CrowdRadius, 0, 1e5, Default.Spawning.CrowdRadius, "Spawning.CrowdRadius");
	Fix.Range(Spawn.DistanceWeight, 0, 100, Default.Spawning.DistanceWeight, "Spawning.DistanceWeight");
	Fix.Range(Spawn.RecentWeight, 0, 100, Default.Spawning.RecentWeight, "Spawning.RecentWeight");
	Fix.Range(Spawn.CrowdWeight, 0, 100, Default.Spawning.CrowdWeight, "Spawning.CrowdWeight");
	Fix.Range(Spawn.AheadWeight, 0, 100, Default.Spawning.AheadWeight, "Spawning.AheadWeight");
	Fix.Range(Spawn.RandomWeight, 0, 100, Default.Spawning.RandomWeight, "Spawning.RandomWeight");
	Fix.Range(Spawn.VisibleAfterSeconds, 0, 3600, Default.Spawning.VisibleAfterSeconds, "Spawning.VisibleAfterSeconds");
	Fix.Range(Spawn.VisibleMinDistance, Spawn.MinDistance, 1e7, Spawn.MinDistance, "Spawning.VisibleMinDistance");
	Fix.Range(Spawn.PathCacheSeconds, 0, 600, Default.Spawning.PathCacheSeconds, "Spawning.PathCacheSeconds");
	Fix.Range(Spawn.PathCacheDistance, 0, 1e6, Default.Spawning.PathCacheDistance, "Spawning.PathCacheDistance");
	Fix.Range(Spawn.PathQueriesPerTick, 1, 100000, "Spawning.PathQueriesPerTick");

	WatchTuning& Watch = V.Watch;
	Fix.Range(Watch.StuckSeconds, 1, 3600, Default.Watch.StuckSeconds, "Watch.StuckSeconds");
	Fix.Range(Watch.StuckRadius, 1, 1e5, Default.Watch.StuckRadius, "Watch.StuckRadius");
	Fix.Range(Watch.UnengagedSeconds, 1, 3600, Default.Watch.UnengagedSeconds, "Watch.UnengagedSeconds");
	Fix.Range(Watch.ContactRadius, 0, 1e6, Default.Watch.ContactRadius, "Watch.ContactRadius");
	Fix.Range(Watch.SeenPatience, 1, 100, Default.Watch.SeenPatience, "Watch.SeenPatience");
	Fix.Range(Watch.ReplacementsPerEnemy, 0, 100, Default.Watch.ReplacementsPerEnemy, "Watch.ReplacementsPerEnemy");
	Fix.Range(Watch.SpawnConfirmSeconds, 0.5, 600, Default.Watch.SpawnConfirmSeconds, "Watch.SpawnConfirmSeconds");
	Fix.Range(Watch.SpawnFailuresBeforeSkip, 1, 1000, "Watch.SpawnFailuresBeforeSkip");
	Fix.Range(Watch.StarveSeconds, 1, 3600, Default.Watch.StarveSeconds, "Watch.StarveSeconds");
	Fix.Range(Watch.FreeShare, 0, 1, Default.Watch.FreeShare, "Watch.FreeShare");
	return Fix.Notes;
}

double EvaluateRising(const GrowthCurve& Curve, int Round, int Players)
{
	return std::min(GrowthAt(Curve, Round), Curve.Limit) * PlayerScale(Curve, Players);
}

double EvaluateFalling(const GrowthCurve& Curve, int Round, int Players)
{
	return std::max(GrowthAt(Curve, Round), Curve.Limit) * PlayerScale(Curve, Players);
}

int BudgetFor(const Tuning& V, int Round, int Players, int Special)
{
	const double Scale = Special >= 0 ? V.Specials[Special].CountScale : 1;
	return int(std::clamp(std::round(EvaluateRising(V.Budget, Round, Players) * Scale), 0.0, double(MaxBudget)));
}

int ConcurrentFor(const Tuning& V, int Round, int Players)
{
	return int(std::clamp(std::round(EvaluateRising(V.Concurrent, Round, Players)), 1.0, double(V.MaxConcurrent)));
}

double HealthFor(const Tuning& V, int Round, int Players, int Special, int ArchetypeIndex)
{
	const double Scale = Special >= 0 ? V.Specials[Special].HealthScale : 1;
	return std::clamp(EvaluateRising(V.Health, Round, Players) * Scale * V.Archetypes[ArchetypeIndex].HealthScale,
		std::min(1.0, V.HealthLimit), V.HealthLimit);
}

double SpawnIntervalFor(const Tuning& V, int Round, int Players)
{
	return std::max(0.01, EvaluateFalling(V.SpawnInterval, Round, Players));
}

double SpeedFor(const Tuning& V, int Round, double Quantile)
{
	double Speed = V.Speeds[0].Speed;
	double Share = 1;
	for (const SpeedTier& Tier : V.Speeds)
	{
		const double Span = double(Tier.FullRound) - Tier.FirstRound + 1;
		const double Grown = std::clamp((double(Round) - Tier.FirstRound + 1) / Span, 0.0, 1.0);
		Share = std::min(Share, Grown * Tier.MaxShare);
		if (Quantile >= Share)
		{
			break;
		}
		Speed = Tier.Speed;
	}
	return Speed;
}

bool IsUsable(const Vec3& V)
{
	return std::fabs(V.X) < 1e12 && std::fabs(V.Y) < 1e12 && std::fabs(V.Z) < 1e12;
}

double Distance(const Vec3& A, const Vec3& B)
{
	const double X = A.X - B.X, Y = A.Y - B.Y, Z = A.Z - B.Z;
	return std::sqrt(X * X + Y * Y + Z * Z);
}
}
