#pragma once

#include "Core/RoundTuning.h"

/**
 * How stressed each player is, and when that player gets a break.
 *
 * Two channels keep it honest. Harm is what a player cannot fake for free: lost health and downs.
 * Pressure is what they can: near misses, crowds, low ammunition. Only harm can lift intensity
 * over the peak, so kiting a horde or hoarding an empty gun never slows the round.
 */
namespace reuse::rounddirector
{
enum class PacePhase : std::uint8_t
{
	BuildUp,
	Peak,
	Relief
};

struct PaceState
{
	PacePhase Phase = PacePhase::BuildUp;
	/** In this phase. Starts high so a fresh player is neither ramping nor barred from a peak. */
	double Seconds = 1e6;
	double Harm = 0;
	double Pressure = 0;
};

struct PaceInput
{
	int CloseEnemies = 0;
	/** 0 is empty, 1 is full. */
	double Ammo = 1;
};

void AddHarm(PaceState& State, double Amount);
void AddPressure(PaceState& State, double Amount);
/** 0 is calm, 1 is overwhelmed. */
double Intensity(const PaceState& State, const PacingTuning& Pacing);
void AdvancePace(PaceState& State, const PacingTuning& Pacing, const PaceInput& Input, double DeltaSeconds);
/** Multiplies how fast enemies come for this player. Never above 1. */
double SpawnRate(const PaceState& State, const PacingTuning& Pacing);
/** Multiplies how many enemies may be alive for this player. Never above 1. */
double CrowdShare(const PaceState& State, const PacingTuning& Pacing);
}
