#include "Core/CrowdDefaults.h"

#include <algorithm>
#include <initializer_list>

namespace reuse::crowdbudget
{
static void SetLevels(ChannelConfig& Channel, std::initializer_list<Level> Levels)
{
	Channel.LevelCount = static_cast<int>(Levels.size());
	std::copy(Levels.begin(), Levels.end(), Channel.Levels.begin());
}

ChannelConfig DefaultChannel(Standard Which)
{
	ChannelConfig Out;
	switch (Which)
	{
	case Standard::Animation:
		// An idle cost means that skipped frames are blended, which hides the lower rate.
		SetLevels(Out, {{0, 1, 1, 0}, {1 / 30.f, 0.93f, 1, 0.3f}, {1 / 15.f, 0.8f, 1, 0.3f}, {0.15f, 0.5f, 1, 0}, {0.4f, 0.15f, 1, 0}});
		Out.Kind = Work::Shared;
		Out.BudgetMs = 3;
		Out.UpdateMs = 0.035f;
		Out.VisualShare = 0.85f;
		Out.LocalEyesOnly = true;
		break;
	case Standard::Ai:
		SetLevels(Out, {{0, 1, 1, 0}, {0.05f, 0.93f, 1, 0}, {0.15f, 0.7f, 1, 0}, {0.5f, 0.25f, 1, 0}});
		Out.BudgetMs = 2;
		Out.UpdateMs = 0.02f;
		Out.Kind = Work::Paced;
		Out.VisualShare = 0.25f;
		break;
	case Standard::Movement:
		SetLevels(Out, {{0, 1, 1, 0}, {0.05f, 0.9f, 1, 0}, {0.1f, 0.6f, 1, 0}});
		Out.Kind = Work::Paced;
		Out.BudgetMs = 4;
		Out.UpdateMs = 0.035f;
		break;
	case Standard::Network:
		SetLevels(Out, {{0, 1, 1, 0}, {1 / 15.f, 0.85f, 1, 0}, {1 / 7.f, 0.6f, 1, 0}, {0.4f, 0.25f, 1, 0}});
		Out.Kind = Work::LevelOnly;
		Out.BudgetMs = 2;
		Out.UpdateMs = 0.01f;
		Out.VisualShare = 0.6f;
		break;
	case Standard::Cosmetic:
		SetLevels(Out, {{0, 1, 1, 0}, {0, 0.8f, 0.6f, 0}, {0, 0.35f, 0.3f, 0}});
		Out.Kind = Work::LevelOnly;
		Out.BudgetMs = 2.5f;
		Out.UpdateMs = 0.02f;
		Out.VisualShare = 1;
		Out.LocalEyesOnly = true;
		Out.DwellSeconds = 3;
		Out.ChangesPerFrame = 8; // switching a shadow makes the renderer rebuild the character
		break;
	}
	return Out;
}
}
