#include "Core/RoundPacing.h"

#include <algorithm>
#include <cmath>

namespace reuse::rounddirector
{
namespace
{
/** Stress fades this much slower while enemies are close. */
constexpr double DecayUnderThreat = 0.35;

void AddToChannel(double& Channel, double Amount)
{
	if (std::isfinite(Amount))
	{
		Channel = std::clamp(Channel + Amount, 0.0, 1.0);
	}
}

void EnterPace(PaceState& State, PacePhase Phase)
{
	State.Phase = Phase;
	State.Seconds = 0;
}
}

void AddHarm(PaceState& State, double Amount)
{
	AddToChannel(State.Harm, Amount);
}

void AddPressure(PaceState& State, double Amount)
{
	AddToChannel(State.Pressure, Amount);
}

double Intensity(const PaceState& State, const PacingTuning& Pacing)
{
	return 1 - (1 - State.Harm) * (1 - Pacing.PressureCeiling * State.Pressure);
}

void AdvancePace(PaceState& State, const PacingTuning& Pacing, const PaceInput& Input, double DeltaSeconds)
{
	const double Speed = Input.CloseEnemies > 0 ? DecayUnderThreat : 1;
	const double Kept = std::exp2(-DeltaSeconds * Speed / Pacing.HalfLifeSeconds);
	State.Harm *= Kept;
	const double Crowd = std::min(1.0, double(Input.CloseEnemies) / Pacing.CloseEnemiesForFullPressure);
	const double Floor = std::min(1.0, Crowd + (1 - Input.Ammo) * Pacing.EmptyAmmoPressure);
	State.Pressure = std::max(State.Pressure * Kept, Floor);
	State.Seconds = std::min(State.Seconds + DeltaSeconds, 1e6);

	const double Now = Intensity(State, Pacing);
	switch (State.Phase)
	{
	case PacePhase::BuildUp:
		if (Now >= Pacing.PeakAt && State.Seconds >= Pacing.MinBuildSeconds)
		{
			EnterPace(State, PacePhase::Peak);
		}
		break;
	case PacePhase::Peak:
		if (State.Seconds >= Pacing.PeakSeconds)
		{
			EnterPace(State, PacePhase::Relief);
		}
		break;
	case PacePhase::Relief:
		if (State.Seconds >= Pacing.MaxReliefSeconds ||
			(State.Seconds >= Pacing.MinReliefSeconds && Now <= Pacing.CalmAt))
		{
			EnterPace(State, PacePhase::BuildUp);
		}
		break;
	}
}

double SpawnRate(const PaceState& State, const PacingTuning& Pacing)
{
	if (!Pacing.bEnabled || State.Phase == PacePhase::Peak)
	{
		return 1;
	}
	if (State.Phase == PacePhase::Relief)
	{
		return Pacing.ReliefRate;
	}
	const double Ramp = State.Seconds >= Pacing.RampSeconds ? 1 : State.Seconds / Pacing.RampSeconds;
	return Pacing.ReliefRate + (1 - Pacing.ReliefRate) * Ramp;
}

double CrowdShare(const PaceState& State, const PacingTuning& Pacing)
{
	return Pacing.bEnabled && State.Phase == PacePhase::Relief ? Pacing.ReliefCrowd : 1;
}
}
