#include "Core/CrowdConfig.h"

#include <algorithm>

namespace reuse::crowdbudget
{
double Bounded(double Value, double Low, double High)
{
	return Value > Low ? std::min(Value, High) : Low; // a comparison with NaN is false
}

static float BoundedF(float Value, float Low, float High)
{
	return static_cast<float>(Bounded(Value, Low, High));
}

CrowdConfig Sanitized(const CrowdConfig& Config)
{
	CrowdConfig Out = Config;
	Out.ChannelCount = std::clamp(Out.ChannelCount, 0, MaxChannels);
	for (int C = 0; C < Out.ChannelCount; ++C)
	{
		ChannelConfig& Channel = Out.Channels[C];
		Channel.LevelCount = std::clamp(Channel.LevelCount, 1, MaxLevels);
		float Quality = 1;
		for (int L = 0; L < Channel.LevelCount; ++L)
		{
			Level& Each = Channel.Levels[L];
			Each.Interval = BoundedF(Each.Interval, 0, 60);
			Each.Cost = BoundedF(Each.Cost, 0, 1000);
			Each.IdleCost = BoundedF(Each.IdleCost, 0, 1000);
			// Strictly falling quality makes "at least level N" mean the same as "quality of N or more".
			Each.Quality = BoundedF(Each.Quality, 0, Quality);
			Quality = std::max(0.f, Each.Quality - 0.001f);
		}
		Channel.BudgetMs = BoundedF(Channel.BudgetMs, 0, 1000);
		Channel.UpdateMs = BoundedF(Channel.UpdateMs, 1e-5f, 1000);
		Channel.VisualShare = BoundedF(Channel.VisualShare, 0, 1);
		Channel.CombatLevel = std::clamp(Channel.CombatLevel, 0, Channel.LevelCount - 1);
		Channel.DwellSeconds = BoundedF(Channel.DwellSeconds, 0, 60);
		Channel.ChangesPerFrame = std::max(0, Channel.ChangesPerFrame);
	}
	SignificanceConfig& S = Out.Significance;
	S.MeleeRange = BoundedF(S.MeleeRange, 0, 1e6f);
	S.NearRange = BoundedF(S.NearRange, 1, 1e7f);
	S.HalfSize = BoundedF(S.HalfSize, 1e-4f, 10);
	S.UnseenShare = BoundedF(S.UnseenShare, 0, 1);
	S.MemorySeconds = BoundedF(S.MemorySeconds, 0.01f, 60);
	S.LookAheadSeconds = BoundedF(S.LookAheadSeconds, 0, 5);
	Out.TargetMs = BoundedF(Out.TargetMs, 0, 1000);
	Out.MinBudgetShare = BoundedF(Out.MinBudgetShare, 0, 1);
	Out.RequiredHoldSeconds = BoundedF(Out.RequiredHoldSeconds, 0, 60);
	Out.HitchSeconds = BoundedF(Out.HitchSeconds, 0.02f, 10);
	return Out;
}
}
