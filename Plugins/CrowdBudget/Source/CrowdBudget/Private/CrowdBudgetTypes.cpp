#include "CrowdBudgetTypes.h"

using namespace reuse::crowdbudget;

FCrowdBudgetChannelSettings FCrowdBudgetChannelSettings::FromCore(const ChannelConfig& Channel)
{
	FCrowdBudgetChannelSettings Out;
	Out.BudgetMs = Channel.BudgetMs;
	Out.UpdateMs = Channel.UpdateMs;
	Out.VisualShare = Channel.VisualShare;
	Out.CombatLevel = Channel.CombatLevel;
	Out.DwellSeconds = Channel.DwellSeconds;
	Out.bRunsUpdates = Channel.Kind != Work::LevelOnly;
	for (int32 Index = 0; Index < Channel.LevelCount; ++Index)
	{
		const Level& From = Channel.Levels[Index];
		FCrowdBudgetLevel& To = Out.Levels.AddDefaulted_GetRef();
		To.Interval = From.Interval;
		To.Quality = From.Quality;
		To.Cost = From.Cost;
		To.BlendCost = From.IdleCost;
	}
	return Out;
}

ChannelConfig FCrowdBudgetChannelSettings::ToCore(ChannelConfig Base) const
{
	Base.BudgetMs = BudgetMs;
	Base.UpdateMs = UpdateMs;
	Base.VisualShare = VisualShare;
	Base.CombatLevel = CombatLevel;
	Base.DwellSeconds = DwellSeconds;
	if (Levels.Num() > 0)
	{
		Base.LevelCount = FMath::Min(Levels.Num(), MaxLevels);
		for (int32 Index = 0; Index < Base.LevelCount; ++Index)
		{
			const FCrowdBudgetLevel& From = Levels[Index];
			Base.Levels[Index] = {From.Interval, From.Quality, From.Cost, From.BlendCost};
		}
	}
	return Base;
}
