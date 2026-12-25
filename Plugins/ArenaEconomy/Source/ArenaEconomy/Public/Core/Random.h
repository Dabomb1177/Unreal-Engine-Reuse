#pragma once

#include <cstdint>

namespace reuse::arenaeconomy
{
/** SplitMix64. One number of state, so it can be saved and the next roll continues where it was. */
struct Random
{
	std::uint64_t State = 0;

	std::uint64_t Next()
	{
		State += 0x9E3779B97F4A7C15ull;
		std::uint64_t Z = State;
		Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
		Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
		return Z ^ (Z >> 31);
	}

	/** Exactly uniform in [0, Limit): results that would favour low numbers are drawn again. */
	std::uint64_t Below(std::uint64_t Limit)
	{
		if (Limit < 2)
		{
			return 0;
		}
		const std::uint64_t Uneven = (0 - Limit) % Limit;
		std::uint64_t Drawn = Next();
		while (Drawn < Uneven)
		{
			Drawn = Next();
		}
		return Drawn % Limit;
	}
};
}
