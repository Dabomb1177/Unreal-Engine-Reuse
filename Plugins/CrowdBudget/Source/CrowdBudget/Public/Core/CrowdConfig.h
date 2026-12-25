#pragma once

#include <array>
#include <cstdint>

namespace reuse::crowdbudget
{
inline constexpr int MaxChannels = 8;
inline constexpr int MaxLevels = 6;

/** One way to run a channel. Level 0 is the best; each later level is worse and should be cheaper. */
struct Level
{
	float Interval = 0; // seconds between updates, 0 = every frame
	float Quality = 1;  // 0..1, how good this is compared with level 0
	float Cost = 1;     // cost of one update, relative to ChannelConfig::UpdateMs
	float IdleCost = 0; // cost of a frame without an update, on the same scale
};

/** Who does the work of a channel, and so how its cost can be learned. */
enum class Work : std::uint8_t
{
	Timed,    // the host runs the updates in Runs() one by one and reports the time of each
	Shared,   // the host only passes on the decision; the time shows up in the rest of the frame
	Paced,    // the engine runs the updates at the interval of the level; the time shows up in the rest
	          // of the frame, and only the total of it can be corrected
	LevelOnly // the host only applies the level; the configured cost is used as it is
};

struct ChannelConfig
{
	std::array<Level, MaxLevels> Levels{};
	int LevelCount = 1;
	Work Kind = Work::Timed;
	float BudgetMs = 1;        // per frame, for all characters together
	float UpdateMs = 0.02f;    // first guess for one update of an ordinary character
	float VisualShare = 0.5f;  // 1: only what players see counts, 0: only closeness and combat
	bool LocalEyesOnly = false; // the work is only visible on this machine (animation, rendering)
	int CombatLevel = 0;       // no worse than this in melee range, in combat or while critical
	float DwellSeconds = 1;    // a level that went down stays down this long
	int ChangesPerFrame = 0;   // limit for channels where a change itself is expensive, 0 = none
};

struct SignificanceConfig
{
	float MeleeRange = 300;      // cm between centres, more for a character larger than usual
	float NearRange = 1500;      // cm at which closeness counts half
	float HalfSize = 0.05f;      // share of half the screen at which size counts half
	float UnseenShare = 0.1f;    // what is left of the visual value when nobody sees the character
	float MemorySeconds = 1;     // how slowly a character that was just seen loses its value
	float LookAheadSeconds = 0.25f; // characters this close to entering the view already count
};

struct CrowdConfig
{
	std::array<ChannelConfig, MaxChannels> Channels{};
	int ChannelCount = 0;
	SignificanceConfig Significance;
	float TargetMs = 0;            // limit for the whole measured part of a frame, 0 = ignore the rest
	float MinBudgetShare = 0.25f;  // the budgets never shrink below this share, whatever else is slow
	float RequiredHoldSeconds = 1; // how long a required level stays required after its reason ended
	float HitchSeconds = 0.1f;     // a longer frame counts as this long when deciding who is late
	std::uint32_t Seed = 1;
};

/** Replaces everything that is missing, not finite or contradictory by something usable. */
CrowdConfig Sanitized(const CrowdConfig& Config);

/** Value when it is finite and in range, the nearest limit when out of range, Low when not a number. */
double Bounded(double Value, double Low, double High);
}
