#include "Core/AntiStuckTypes.h"

#include <algorithm>

namespace reuse::antistuck
{
const char* NameOf(Motion Value)
{
	static constexpr const char* Names[] = {"Standing", "Airborne", "Flowing", "Slowed", "Suspicious",
		"Queued", "Stuck", "Jittering", "Orbiting", "Jammed"};
	static_assert(std::size(Names) == static_cast<std::size_t>(Motion::Jammed) + 1);
	return Names[static_cast<int>(Value)];
}

const char* NameOf(Cause Value)
{
	static constexpr const char* Names[] = {"None", "WallCorner", "Wall", "StepTooHigh", "LowObstacle", "NarrowGap",
		"CrowdJam", "GoalUnreachable", "OffNavmesh", "TargetAbove", "TargetBelow", "Embedded", "Orbiting", "Unexplained"};
	static_assert(std::size(Names) == static_cast<std::size_t>(Cause::Count));
	return Names[static_cast<int>(Value)];
}

const char* NameOf(Action Value)
{
	static constexpr const char* Names[] = {"None", "Slide", "SteerClear", "StepUp", "Hop", "Squeeze", "BackOff", "Detour", "Relocate"};
	static_assert(std::size(Names) == static_cast<std::size_t>(Action::Count));
	return Names[static_cast<int>(Value)];
}

Settings Settings::Sanitized() const
{
	const Settings Defaults;
	const auto Fix = [](double Value, double Low, double High, double Default)
	{
		return std::isfinite(Value) ? std::clamp(Value, Low, High) : Default;
	};
	Settings S = *this;
	S.ConfirmTime = Fix(ConfirmTime, 0.4, 3, Defaults.ConfirmTime);
	S.KnownPlaceConfirmTime = Fix(KnownPlaceConfirmTime, 0.2, S.ConfirmTime, std::min(Defaults.KnownPlaceConfirmTime, S.ConfirmTime));
	S.MaxAssistedStep = Fix(MaxAssistedStep, 0, 150, Defaults.MaxAssistedStep);
	S.MaxHopHeight = Fix(MaxHopHeight, 0, 250, Defaults.MaxHopHeight);
	S.MaxLocalWalk = Fix(MaxLocalWalk, 100, 1500, Defaults.MaxLocalWalk);
	S.MaxDrop = Fix(MaxDrop, 0, 1000, Defaults.MaxDrop);
	S.RelocatePlayerDistance = Fix(RelocatePlayerDistance, 0, 100000, Defaults.RelocatePlayerDistance);
	S.MaxQueueDepth = std::clamp(MaxQueueDepth, 8, 1000);
	S.ParkedPatience = Fix(ParkedPatience, 1, 120, Defaults.ParkedPatience);
	return S;
}

bool HeadsFor(const Vec& Feet, const Vec& Desired, const Vec& Target)
{
	const Vec Way = Target - Feet;
	// Right above or below any direction will do.
	return Target.IsFinite() && Desired.Length2() > 1e-3 && (Way.Length2() < 100 || Way.Unit2().Dot2(Desired.Unit2()) > 0.985);
}

bool Body::IsValid() const
{
	return Radius >= 5 && Radius <= 500 && Height >= 2 * Radius * 0.99 && Height <= 5000 && StepHeight >= 0
		&& StepHeight < Height && Speed >= 1 && Speed <= 1e5 && Gravity >= 0 && Gravity <= 1e5;
}

bool Sample::IsValid() const
{
	return std::fabs(Time) < 1e13 && Feet.IsFinite() && Carried.IsFinite() && Desired.IsFinite()
		&& (!bHasGoal || Goal.IsFinite()) && (!bHasPath || (std::fabs(Remaining) < 1e13 && Target.IsFinite()));
}
}
