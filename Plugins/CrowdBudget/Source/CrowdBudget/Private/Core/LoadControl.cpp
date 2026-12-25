#include "Core/LoadControl.h"

#include <algorithm>
#include <cmath>

namespace reuse::crowdbudget
{
namespace
{
constexpr float LeastRatio = 0.02f;
constexpr float MostRatio = 50;

float Toward(float From, float To, float Seconds, float TimeConstant)
{
	return From + (To - From) * std::min(1.f, Seconds / TimeConstant);
}
}

float PeakHold::Update(float Value, float Seconds)
{
	Fast = Value > Fast ? Value : Toward(Fast, Value, Seconds, 0.15f);
	Slow = Toward(Slow, Fast, Seconds, Fast > Slow ? 0.3f : Release);
	return Get();
}

void LevelCosts::Add(int Level, float Ratio)
{
	Estimate& Each = Levels[Level];
	const float Sample = static_cast<float>(Bounded(Ratio, 0, 1e4));
	const float Off = Sample - Each.Ratio;
	const bool bFar = std::fabs(Off) > 3 * Each.Spread;
	Each.FarInARow = bFar ? Each.FarInARow + 1 : 0;
	if (Each.FarInARow >= 4) // not an outlier: the cost has changed, most likely that of all levels
	{
		const float Kept = std::min(Each.Samples, 1.f);
		for (Estimate& Any : Levels)
		{
			Any.Samples = 0;
		}
		Each.Samples = Kept;
	}
	const float Gain = 1 / (Each.Samples + 2);
	Each.Ratio = std::max(LeastRatio, Each.Ratio + Gain * std::clamp(Off, -3 * Each.Spread, 3 * Each.Spread));
	Each.Spread += Gain * (std::min(std::fabs(Off), 4 * Each.Spread) - Each.Spread);
	Each.Spread = std::max(Each.Spread, 0.02f * Each.Ratio);
	Each.Samples = std::min(Each.Samples + 1, 100.f);
}

void LevelCosts::Forget(float Seconds)
{
	for (Estimate& Each : Levels)
	{
		Each.Samples *= std::max(0.f, 1 - Seconds / 30);
	}
}

float LevelCosts::Ratio(int Level) const
{
	float Sum = 1;
	float Samples = 1;
	for (const Estimate& Each : Levels)
	{
		Sum += Each.Samples * Each.Ratio;
		Samples += Each.Samples;
	}
	const Estimate& Own = Levels[Level];
	constexpr float Trust = 5; // own samples needed to count as much as the other levels together
	return (Own.Samples * Own.Ratio + Trust * Sum / Samples) / (Own.Samples + Trust);
}

void SharedCost::Add(float Expected, float Sign, float FrameMs)
{
	Expected = static_cast<float>(Bounded(Expected, 0, 1e5));
	FrameMs = static_cast<float>(Bounded(FrameMs, 0, 1e5));
	if (!bStarted)
	{
		bStarted = true;
		MeanExpected = Expected;
		MeanMs = FrameMs;
		Spread = 0.25f * FrameMs + 0.01f;
		return;
	}
	const float More = Expected - MeanExpected;
	const float Explained = Ratio() * More;
	const float Rest = FrameMs - MeanMs - Explained;
	const float Kept = std::clamp(Rest, -3 * Spread, 3 * Spread);
	Spread = std::max(1e-3f, Spread + 0.05f * (std::min(std::fabs(Rest), 4 * Spread) - Spread));

	constexpr double Memory = 1 - 1.0 / 300; // frames
	MsMoved = MsMoved * Memory + Sign * (Explained + Kept);
	ExpectedMoved = ExpectedMoved * Memory + Sign * More;
	constexpr float Follow = 1.f / 16;
	MeanExpected += Follow * More;
	MeanMs += Follow * (Explained + Kept);
}

float SharedCost::Ratio() const
{
	// The configured cost counts like ten frames in which the work moved by 15 %.
	const double Prior = 1.5 * MeanExpected + 1e-9;
	const double Seen = std::max(ExpectedMoved, 0.0);
	return static_cast<float>(std::clamp((MsMoved + Prior) / (Seen + Prior), double(LeastRatio), double(MostRatio)));
}
}
