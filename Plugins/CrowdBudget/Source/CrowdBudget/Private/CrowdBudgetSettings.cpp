#include "CrowdBudgetSettings.h"

using namespace reuse::crowdbudget;

UCrowdBudgetSettings::UCrowdBudgetSettings()
{
	FCrowdBudgetChannelSettings* const All[] = {&Animation, &AI, &Movement, &Network, &Cosmetic};
#if PLATFORM_ANDROID || PLATFORM_IOS
	constexpr float Budget = 1.5f, UpdateCost = 3; // slower, but usually only 30 frames per second
	TargetMs = 20;
#elif PLATFORM_DESKTOP
	constexpr float Budget = 1, UpdateCost = 1;
#else
	constexpr float Budget = 1, UpdateCost = 1.5f;
#endif
	for (int32 Index = 0; Index < StandardChannels; ++Index)
	{
		*All[Index] = FCrowdBudgetChannelSettings::FromCore(DefaultChannel(static_cast<Standard>(Index)));
		All[Index]->BudgetMs *= Budget;
		All[Index]->UpdateMs *= UpdateCost;
	}
}

CrowdConfig UCrowdBudgetSettings::ToCore(bool bDedicatedServer) const
{
	CrowdConfig Out;
	const FCrowdBudgetChannelSettings* const All[] = {&Animation, &AI, &Movement, &Network, &Cosmetic};
	for (int32 Index = 0; Index < StandardChannels; ++Index)
	{
		Out.Channels[Index] = All[Index]->ToCore(DefaultChannel(static_cast<Standard>(Index)));
	}
	Out.ChannelCount = StandardChannels;
	for (int32 Index = 0; Index < FMath::Min(CustomChannels.Num(), CrowdBudgetCustomChannels); ++Index)
	{
		ChannelConfig& Channel = Out.Channels[Out.ChannelCount++];
		Channel = CustomChannels[Index].ToCore({});
		Channel.Kind = CustomChannels[Index].bRunsUpdates ? Work::Timed : Work::LevelOnly;
	}
	if (bDedicatedServer)
	{
		for (ChannelConfig& Channel : Out.Channels)
		{
			Channel.BudgetMs *= DedicatedServerBudgetScale;
		}
	}
	else
	{
		// Where someone watches, larger movement steps are seen and not smoothed by the network.
		ChannelConfig& Steps = Out.Channels[static_cast<int32>(Standard::Movement)];
		Steps.VisualShare = FMath::Max(Steps.VisualShare, 0.8f);
	}
	ChannelConfig& Looks = Out.Channels[static_cast<int32>(Standard::Cosmetic)];
	if (!bManageShadows && Looks.LevelCount > 1)
	{
		// Level 1 then saves nothing, so it is never chosen, and the levels after it save less.
		const float Shadow = Looks.Levels[0].Cost - Looks.Levels[1].Cost;
		for (int32 Index = 1; Index < Looks.LevelCount; ++Index)
		{
			Looks.Levels[Index].Cost += Shadow;
		}
	}
	Out.TargetMs = bDedicatedServer ? DedicatedServerTargetMs : TargetMs;
	Out.MinBudgetShare = MinBudgetShare;
	Out.Significance.MeleeRange = MeleeRange;
	Out.Significance.NearRange = NearRange;
	return Out;
}
