#pragma once

#include "Core/ShotJudge.h"
#include "coretest.h"

#include <numbers>

namespace kit
{
using namespace reuse::hitrewind;

/** Repeatable random numbers. */
class Dice
{
public:
	explicit Dice(std::uint64_t Seed) : State(Seed * 0x9E3779B97F4A7C15ull + 1) {}

	std::uint64_t Bits()
	{
		State += 0x9E3779B97F4A7C15ull;
		std::uint64_t V = State;
		V = (V ^ (V >> 30)) * 0xBF58476D1CE4E5B9ull;
		V = (V ^ (V >> 27)) * 0x94D049BB133111EBull;
		return V ^ (V >> 31);
	}
	double Unit() { return double(Bits() >> 11) / 9007199254740992.0; }
	double Range(double Low, double High) { return Low + (High - Low) * Unit(); }
	bool Chance(double P) { return Unit() < P; }
	double Exponential(double Mean) { return -Mean * std::log(1 - Unit()); }
	double Normal() { return std::sqrt(2 * Exponential(1)) * std::cos(Range(0, 2 * std::numbers::pi)); }
	Vec3 InBox(double Half) { return {Range(-Half, Half), Range(-Half, Half), Range(-Half, Half)}; }
	Vec3 Direction() { return Normalized(Vec3{Normal(), Normal(), Normal()}); }
	Quat Turn() { return Normalized(Quat{Normal(), Normal(), Normal(), Normal()}); }

private:
	std::uint64_t State;
};

struct OpenWorld final : WorldGeometry
{
	double ClearDistance(const Vec3&, const Vec3&, double Length, double) const override { return Length; }
};

/** Walls in planes of constant X, each covering a range of Y and Z. */
struct WalledWorld final : WorldGeometry
{
	struct Wall
	{
		double X, LowY, HighY, LowZ = -1e9, HighZ = 1e9;
	};
	std::vector<Wall> Walls;

	double ClearDistance(const Vec3& Origin, const Vec3& Direction, double Length, double Radius) const override
	{
		double Clear = Length;
		for (const Wall& W : Walls)
		{
			const double T = std::fabs(Direction.X) > 1e-9 ? (W.X - Origin.X) / Direction.X : -1;
			const Vec3 P = Origin + Direction * T;
			if (T >= 0 && T < Clear && P.Y >= W.LowY - Radius && P.Y <= W.HighY + Radius && P.Z >= W.LowZ && P.Z <= W.HighZ)
			{
				Clear = std::max(T - Radius, 0.0);
			}
		}
		return Clear;
	}
};

inline Quat Yaw(double Radians) { return {0, 0, std::sin(Radians / 2), std::cos(Radians / 2)}; }

enum : std::uint8_t { Head, Body, Limb };

/** A person about 180 cm tall made of 15 shapes. Phase moves the arms and legs. */
struct Person
{
	std::vector<ShapeInfo> Shapes;
	Person()
	{
		Shapes = {{11, 2, Head}, {16, 1, Body}, {17, 1, Body}, {16, 1, Body}};
		for (int Side = 0; Side < 2; ++Side)
		{
			for (const double Radius : {6.0, 5.0, 5.0, 9.0, 7.0})
			{
				Shapes.push_back({Radius, 0.7, Limb});
			}
		}
		Shapes.push_back({9, 1, Body});
	}

	static void Pose(double Phase, std::vector<Segment>& Out)
	{
		Out = {{{0, 0, 168}, {0, 0, 172}}, {{0, -8, 140}, {0, 8, 140}}, {{0, -6, 120}, {0, 6, 120}}, {{0, -6, 98}, {0, 6, 98}}};
		for (const double Side : {-1.0, 1.0})
		{
			const double Swing = std::sin(Phase) * Side;
			const Vec3 Shoulder{0, Side * 20, 142}, Elbow{Swing * 14, Side * 26, 116}, Hand{Swing * 32, Side * 26, 94};
			const Vec3 Hip{0, Side * 9, 92}, Knee{-Swing * 20, Side * 10, 50}, Foot{-Swing * 38, Side * 10, 9};
			Out.insert(Out.end(), {{Shoulder, Elbow}, {Elbow, Hand}, {Hand, Hand}, {Hip, Knee}, {Knee, Foot}});
		}
		Out.push_back({{0, 0, 152}, {0, 0, 158}});
	}
};

/** One still or moving person recorded in a history. */
inline TargetHandle AddPerson(PoseHistory& History, double CoverGrace = std::numeric_limits<double>::infinity())
{
	const TargetHandle Handle = History.Add(Person().Shapes);
	History.Configure(Handle, 0, CoverGrace);
	return Handle;
}

inline bool RecordPerson(PoseHistory& History, TargetHandle Handle, double Time, const Vec3& Feet, double Phase = 0)
{
	std::vector<Segment> Lines;
	Person::Pose(Phase, Lines);
	return History.Record(Handle, Time, {Feet, {}}, Lines);
}
}
