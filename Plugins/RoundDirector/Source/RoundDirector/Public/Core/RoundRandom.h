#pragma once

#include <cstdint>

namespace reuse::rounddirector
{
/** SplitMix64: small enough to save, and separate streams never disturb each other. */
struct RandomStream
{
	std::uint64_t State = 0;

	RandomStream() = default;
	RandomStream(std::uint64_t Seed, std::uint64_t Stream) : State(Mix(Seed ^ Mix(Stream + 1))) {}

	static std::uint64_t Mix(std::uint64_t V)
	{
		V += 0x9E3779B97F4A7C15ull;
		V = (V ^ (V >> 30)) * 0xBF58476D1CE4E5B9ull;
		V = (V ^ (V >> 27)) * 0x94D049BB133111EBull;
		return V ^ (V >> 31);
	}
	static double ToUnit(std::uint64_t Bits) { return double(Bits >> 11) * 0x1.0p-53; }

	std::uint64_t Next()
	{
		const std::uint64_t Result = Mix(State);
		State += 0x9E3779B97F4A7C15ull;
		return Result;
	}
	/** 0 up to but not including 1. */
	double Unit() { return ToUnit(Next()); }
	/** 0 up to but not including Count, which must be positive. */
	int Below(int Count) { return int(Unit() * Count); }
};
}
