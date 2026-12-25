#pragma once

#include <cmath>
#include <cstdint>

/** Small generator with the same results everywhere. */
struct Random
{
	std::uint64_t State;

	explicit Random(std::uint64_t Seed) : State(Seed * 0x9E3779B97F4A7C15ull + 1) {}

	std::uint64_t Next()
	{
		State += 0x9E3779B97F4A7C15ull;
		std::uint64_t Z = State;
		Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
		Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
		return Z ^ (Z >> 31);
	}
	double Unit() { return static_cast<double>(Next() >> 11) * 0x1.0p-53; }
	double Range(double Low, double High) { return Low + (High - Low) * Unit(); }
	int Int(int Count) { return static_cast<int>(Next() % static_cast<std::uint64_t>(Count)); }
	bool Chance(double Probability) { return Unit() < Probability; }
	/** Evenly spread over orders of magnitude. */
	double Scale(double Low, double High) { return Low * std::pow(High / Low, Unit()); }
	double Normal() { return std::sqrt(-2 * std::log(1 - Unit())) * std::cos(6.283185307179586 * Unit()); }
};
