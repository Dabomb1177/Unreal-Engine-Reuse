#include "RoundDirectorTuning.h"

#include "RoundDirectorIds.h"

namespace
{
reuse::rounddirector::GrowthCurve ToCoreCurve(const FRoundDirectorCurve& Curve)
{
	return {Curve.Start, Curve.PerRound, Curve.GrowthFrom, Curve.Growth, Curve.Limit, Curve.PerExtraPlayer};
}

std::string ToCoreName(FName Name)
{
	return std::string(TCHAR_TO_UTF8(*Name.ToString()));
}
}

URoundDirectorTuning::URoundDirectorTuning()
{
	Archetypes.AddDefaulted();
	const float SpeedValues[] = {120.f, 230.f, 380.f, 520.f};
	const int32 First[] = {1, 2, 5, 12};
	const int32 Full[] = {1, 8, 20, 50};
	for (int32 i = 0; i < 4; ++i)
	{
		FRoundDirectorSpeedTier Tier;
		Tier.Speed = SpeedValues[i];
		Tier.FirstRound = First[i];
		Tier.FullRound = Full[i];
		Tier.MaxShare = i == 3 ? 0.9f : 1.f;
		Speeds.Add(Tier);
	}
}

uint64 URoundDirectorTuning::ZoneToId(FName Zone)
{
	return Zone.IsNone() ? 0 : RoundDirectorIds::FromText(Zone.ToString());
}

reuse::rounddirector::Tuning URoundDirectorTuning::ToCore(TArray<FString>& OutProblems) const
{
	const auto Resolve = [&](FName Name, FName User)
	{
		const int32 Index = Archetypes.IndexOfByPredicate([Name](const FRoundDirectorArchetype& Kind) { return Kind.Name == Name; });
		if (Index == INDEX_NONE)
		{
			OutProblems.Add(FString::Printf(TEXT("%s names the archetype %s, which does not exist"), *User.ToString(), *Name.ToString()));
		}
		return Index;
	};

	reuse::rounddirector::Tuning Core;
	Core.Budget = ToCoreCurve(Budget);
	Core.Concurrent = ToCoreCurve(Concurrent);
	Core.Health = ToCoreCurve(Health);
	Core.SpawnInterval = ToCoreCurve(SpawnInterval);
	Core.MaxConcurrent = MaxConcurrent;
	Core.HealthLimit = HealthLimit;
	Core.MinRoundsBetweenSpecials = MinRoundsBetweenSpecials;

	Core.Speeds.clear();
	for (const FRoundDirectorSpeedTier& Tier : Speeds)
	{
		Core.Speeds.push_back({Tier.Speed, Tier.FirstRound, Tier.FullRound, Tier.MaxShare});
	}
	Core.Archetypes.clear();
	for (const FRoundDirectorArchetype& Kind : Archetypes)
	{
		reuse::rounddirector::Archetype Added;
		Added.Name = ToCoreName(Kind.Name);
		Added.Cost = Kind.Cost;
		Added.UnlockRound = Kind.UnlockRound;
		Added.Weight = Kind.Weight;
		Added.MaxAlive = Kind.MaxAlive;
		Added.MaxPerRound = Kind.MaxPerRound;
		Added.CooldownSeconds = Kind.CooldownSeconds;
		Added.HealthScale = Kind.HealthScale;
		Added.SpeedScale = Kind.SpeedScale;
		Added.bStandsStill = Kind.bStandsStill;
		Added.bGuaranteedDrop = Kind.bGuaranteedDrop;
		Core.Archetypes.push_back(Added);
	}
	for (const FRoundDirectorSpecial& Special : Specials)
	{
		reuse::rounddirector::SpecialRound Added;
		Added.Name = ToCoreName(Special.Name);
		Added.FirstRound = Special.FirstRound;
		Added.MinGap = Special.MinGap;
		Added.MaxGap = Special.MaxGap;
		Added.CountScale = Special.CountScale;
		Added.HealthScale = Special.HealthScale;
		Added.SpeedScale = Special.SpeedScale;
		Added.BossCount = Special.BossCount;
		Added.BossPerExtraPlayer = Special.BossPerExtraPlayer;
		Added.BossArchetype = Special.BossArchetype.IsNone() ? -1 : Resolve(Special.BossArchetype, Special.Name);
		for (const FName& Name : Special.Archetypes)
		{
			if (const int32 Index = Resolve(Name, Special.Name); Index != INDEX_NONE)
			{
				Added.Archetypes.push_back(Index);
			}
		}
		Core.Specials.push_back(Added);
	}
	for (const FName& Zone : ClosedZones)
	{
		Core.ClosedZones.push_back(ZoneToId(Zone));
	}

	Core.Drops.ChancePerKill = DropChancePerKill;
	Core.Drops.MaxPerRound = MaxDropsPerRound;
	Core.Drops.MinSecondsBetween = MinSecondsBetweenDrops;
	for (const FRoundDirectorDrop& Drop : Drops)
	{
		Core.Drops.Kinds.push_back({ToCoreName(Drop.Name), Drop.Tickets, Drop.UnlockRound, Drop.MaxPerRound});
	}

	Core.Flow.WarmupSeconds = Flow.WarmupSeconds;
	Core.Flow.IntermissionSeconds = Flow.IntermissionSeconds;
	Core.Flow.GameOverDelay = Flow.GameOverDelay;
	Core.Flow.NobodyReadySeconds = Flow.NobodyReadySeconds;
	Core.Flow.AbandonSeconds = Flow.AbandonSeconds;
	Core.Flow.AutoRestartSeconds = Flow.AutoRestartSeconds;
	Core.Flow.FinalRound = Flow.FinalRound;

	Core.Pacing.bEnabled = Pacing.bEnabled;
	Core.Pacing.HarmPerHealthBar = Pacing.HarmPerHealthBar;
	Core.Pacing.HarmPerTeammateDown = Pacing.HarmPerTeammateDown;
	Core.Pacing.PressurePerNearMiss = Pacing.PressurePerNearMiss;
	Core.Pacing.PressurePerCloseKill = Pacing.PressurePerCloseKill;
	Core.Pacing.CloseRadius = Pacing.CloseRadius;
	Core.Pacing.CloseEnemiesForFullPressure = Pacing.CloseEnemiesForFullPressure;
	Core.Pacing.EmptyAmmoPressure = Pacing.EmptyAmmoPressure;
	Core.Pacing.PressureCeiling = Pacing.PressureCeiling;
	Core.Pacing.HalfLifeSeconds = Pacing.HalfLifeSeconds;
	Core.Pacing.PeakAt = Pacing.PeakAt;
	Core.Pacing.CalmAt = Pacing.CalmAt;
	Core.Pacing.PeakSeconds = Pacing.PeakSeconds;
	Core.Pacing.MinReliefSeconds = Pacing.MinReliefSeconds;
	Core.Pacing.MaxReliefSeconds = Pacing.MaxReliefSeconds;
	Core.Pacing.MinBuildSeconds = Pacing.MinBuildSeconds;
	Core.Pacing.RampSeconds = Pacing.RampSeconds;
	Core.Pacing.ReliefRate = Pacing.ReliefRate;
	Core.Pacing.ReliefCrowd = Pacing.ReliefCrowd;

	Core.Spawning.MinDistance = Spawning.MinDistance;
	Core.Spawning.FloorHeight = Spawning.FloorHeight;
	Core.Spawning.IdealMin = Spawning.IdealMin;
	Core.Spawning.IdealMax = Spawning.IdealMax;
	Core.Spawning.MaxDistance = Spawning.MaxDistance;
	Core.Spawning.ViewHalfAngleDegrees = Spawning.ViewHalfAngleDegrees;
	Core.Spawning.ViewDistance = Spawning.ViewDistance;
	Core.Spawning.JustSeenSeconds = Spawning.JustSeenSeconds;
	Core.Spawning.ReuseSeconds = Spawning.ReuseSeconds;
	Core.Spawning.RecentSeconds = Spawning.RecentSeconds;
	Core.Spawning.CrowdRadius = Spawning.CrowdRadius;
	Core.Spawning.DistanceWeight = Spawning.DistanceWeight;
	Core.Spawning.RecentWeight = Spawning.RecentWeight;
	Core.Spawning.CrowdWeight = Spawning.CrowdWeight;
	Core.Spawning.AheadWeight = Spawning.AheadWeight;
	Core.Spawning.RandomWeight = Spawning.RandomWeight;
	Core.Spawning.VisibleAfterSeconds = Spawning.VisibleAfterSeconds;
	Core.Spawning.VisibleMinDistance = Spawning.VisibleMinDistance;
	Core.Spawning.PathCacheSeconds = Spawning.PathCacheSeconds;
	Core.Spawning.PathCacheDistance = Spawning.PathCacheDistance;
	Core.Spawning.PathQueriesPerTick = Spawning.PathQueriesPerTick;

	Core.Watch.StuckSeconds = Watch.StuckSeconds;
	Core.Watch.StuckRadius = Watch.StuckRadius;
	Core.Watch.UnengagedSeconds = Watch.UnengagedSeconds;
	Core.Watch.ContactRadius = Watch.ContactRadius;
	Core.Watch.SeenPatience = Watch.SeenPatience;
	Core.Watch.ReplacementsPerEnemy = Watch.ReplacementsPerEnemy;
	Core.Watch.SpawnFailuresBeforeSkip = Watch.SpawnFailuresBeforeSkip;
	Core.Watch.StarveSeconds = Watch.StarveSeconds;
	Core.Watch.FreeShare = Watch.FreeShare;
	return Core;
}
