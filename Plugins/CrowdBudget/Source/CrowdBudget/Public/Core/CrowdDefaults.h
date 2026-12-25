#pragma once

#include "Core/CrowdConfig.h"

namespace reuse::crowdbudget
{
/** The channels that every character has. Channels that a game adds come after these. */
enum class Standard : std::uint8_t { Animation, Ai, Movement, Network, Cosmetic };
inline constexpr int StandardChannels = 5;

/** Levels that suit characters of a survival or action game. Costs are guesses for a desktop computer. */
ChannelConfig DefaultChannel(Standard Which);
}
