#include "Core/Significance.h"

#include <algorithm>
#include <cmath>

namespace reuse::crowdbudget
{
namespace
{
constexpr double FarthestCoordinate = 1e9; // cm, 10 000 km
constexpr double UsualRadius = 90;

Vec3 Minus(const Vec3& A, const Vec3& B)
{
	return {A.X - B.X, A.Y - B.Y, A.Z - B.Z};
}

double Dot(const Vec3& A, const Vec3& B)
{
	return A.X * B.X + A.Y * B.Y + A.Z * B.Z;
}

double Length(const Vec3& A)
{
	return std::sqrt(Dot(A, A));
}

float Either(float A, float B)
{
	return 1 - (1 - A) * (1 - B);
}
}

bool IsUsable(const Vec3& Value)
{
	const double Largest = std::max({std::fabs(Value.X), std::fabs(Value.Y), std::fabs(Value.Z)});
	return Largest <= FarthestCoordinate && !std::isnan(Value.X + Value.Y + Value.Z);
}

bool IsUsable(const Viewer& Value)
{
	const bool bEyes = !Value.HasEyes || (IsUsable(Value.Eye) && IsUsable(Value.Forward)
		&& Length(Value.Forward) > 1e-6 && Value.TanHalfFov > 0);
	return bEyes && (!Value.HasBody || IsUsable(Value.Body)) && IsUsable(Value.Velocity);
}

CharacterInput Sanitized(const CharacterInput& Input)
{
	CharacterInput Out = Input;
	Out.Velocity = IsUsable(Input.Velocity) ? Input.Velocity : Vec3{};
	Out.Radius = static_cast<float>(Bounded(Input.Radius, 1, 1e6));
	Out.Importance = static_cast<float>(Bounded(Input.Importance, 0, 1000));
	Out.CostWeight = static_cast<float>(Bounded(Input.CostWeight, 0.01, 1000));
	return Out;
}

void Significance::Add(const Significance& Other)
{
	Visual = Either(Visual, Other.Visual);
	LocalVisual = Either(LocalVisual, Other.LocalVisual);
	Gameplay = Either(Gameplay, Other.Gameplay);
	InMelee |= Other.InMelee;
}

PreparedViewer::PreparedViewer(const SignificanceConfig& InConfig, const Viewer& InView, const Vec3& Previous,
	float InSeconds)
	: Config(InConfig), View(InView), Seconds(InSeconds)
{
	const double Size = std::max(Length(View.Forward), 1e-6);
	View.Forward = {View.Forward.X / Size, View.Forward.Y / Size, View.Forward.Z / Size};
	View.TanHalfFov = Bounded(View.TanHalfFov, 0.01, 100);
	// The distance between two directions is close enough to the angle between them.
	TurnRate = Length(Minus(View.Forward, Previous)) / std::max(Seconds, 1e-3f);
	CosHalf = 1 / std::sqrt(1 + View.TanHalfFov * View.TanHalfFov);
	SinHalf = View.TanHalfFov * CosHalf;
}

Significance PreparedViewer::Judge(const CharacterInput& Character, Sight& Memory) const
{
	Significance Out;
	const Vec3 Relative = Minus(Character.Velocity, View.Velocity);
	const double Radius = Character.Radius;
	float Focus = 0; // close to 1 for a character in the crosshair, less when it is tiny there
	Memory.SinceTested = std::min(Memory.SinceTested + Seconds, 1e6f);
	Memory.SinceSeen = std::min(Memory.SinceSeen + Seconds, 1e6f);
	Memory.OnScreen = false;

	if (View.HasEyes)
	{
		const Vec3 To = Minus(Character.Position, View.Eye);
		const double Distance = std::max(Length(To), 1.0);
		const double Depth = Dot(To, View.Forward);
		const double Side = std::sqrt(std::max(0.0, Distance * Distance - Depth * Depth));
		const double Outside = Side * CosHalf - Depth * SinHalf - Radius; // cm to the edge of the view
		const double Along = Dot(Relative, To) / Distance;
		const double Across = std::sqrt(std::max(0.0, Dot(Relative, Relative) - Along * Along)) / Distance;

		Memory.OnScreen = Outside <= 0;
		const bool bRendererKnows = View.Local && Character.OnLocalScreen != Rendered::Unknown;
		const bool bBlocked = Memory.Occluded && Memory.SinceTested < 2; // an old answer proves nothing
		const bool bSeen = Memory.OnScreen
			&& (bRendererKnows ? Character.OnLocalScreen == Rendered::Yes : !bBlocked);
		double Attention = 1;
		if (bSeen)
		{
			Memory.SinceSeen = 0;
		}
		else
		{
			const double Age = Memory.SinceSeen / Config.MemorySeconds;
			const double Reach = Config.LookAheadSeconds * (Across + TurnRate) + 1e-6; // radians
			const double Soon = Memory.OnScreen ? 0 : std::max(0.0, 1 - Outside / Distance / Reach);
			Attention = Config.UnseenShare + (1 - Config.UnseenShare) * std::max(1 / (1 + Age * Age), Soon);
		}
		const double Size = Radius / (std::max(Distance, Radius) * View.TanHalfFov);
		Out.Visual = static_cast<float>(std::min(1.0,
			Size / (Size + Config.HalfSize) * Attention * (1 + 0.5 * std::min(Across, 1.0))));
		if (bSeen && Depth > 0 && Side <= Radius + 0.02 * Depth)
		{
			Focus = static_cast<float>(0.95 * Size / (Size + 0.2 * Config.HalfSize));
			Out.Visual = std::max(Out.Visual, Focus);
		}
		Out.LocalVisual = View.Local ? Out.Visual : 0;
	}
	if (View.HasBody)
	{
		const Vec3 To = Minus(Character.Position, View.Body);
		const double Distance = Length(To);
		const double Closing = std::max(0.0, -Dot(Relative, To) / std::max(Distance, 1.0));
		// Where it will be in a second counts, so that a runner is awake when it arrives.
		// A giant reaches further than its centre suggests.
		const double Melee = Config.MeleeRange + std::max(0.0, Radius - UsualRadius);
		const double Gap = std::max(0.0, Distance - Melee - Closing) / Config.NearRange;
		Out.Gameplay = static_cast<float>(1 / (1 + Gap * Gap));
		Out.InMelee = Distance <= Melee;
	}
	Out.Gameplay = std::max(Out.Gameplay, 0.8f * Focus);
	return Out;
}
}
