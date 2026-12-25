#include "Core/Measure.h"

namespace reuse::mapdoctor
{
namespace
{
constexpr double Pi = 3.14159265358979323846;

bool StandsHere(const WorldProbe& World, const Vec& OnFloor, double Radius, double Height, double StepHeight, std::int32_t& Blocker)
{
	const Footing Where = FindFooting(World, OnFloor, Radius, std::max(Height, 2 * Radius), StepHeight, Geometry::Collision);
	if (Where.bStands && Where.Feet - OnFloor.Z <= StepHeight + 1)
	{
		return true;
	}
	Blocker = Where.Object;
	return false;
}

/** The largest value up to High that satisfies Holds, to within half a centimetre. */
template <class F>
double Largest(double Low, double High, F Holds)
{
	if (Holds(High))
	{
		return High;
	}
	while (High - Low > 0.5)
	{
		const double Middle = (Low + High) / 2;
		(Holds(Middle) ? Low : High) = Middle;
	}
	return Low;
}
}

double ClearWidth(const WorldProbe& World, const Vec& OnFloor, const Body& Who, Geometry Shapes)
{
	constexpr double Thin = 3, Longest = 500;
	const double Height = std::max(Who.Height - Who.StepHeight, 2 * Thin);
	const Vec Start = OnFloor + Vec{0, 0, Who.StepHeight + Skin};
	double Narrowest = 2 * Longest;
	for (int Turn = 0; Turn < 16; ++Turn)
	{
		const Vec Side{std::cos(Turn * Pi / 16), std::sin(Turn * Pi / 16), 0};
		double Free = 2 * Thin;
		for (const double Way : {1.0, -1.0})
		{
			const Contact Wall = World.Sweep(Start, Start + Side * (Way * Longest), Thin, Height, Shapes);
			if (Wall.bStartsInside)
			{
				return 0;
			}
			const Vec Touched = Wall.Point - Start;
			Free += Wall.bHit ? std::max(0.0, (Touched.X * Side.X + Touched.Y * Side.Y) * Way - Thin) : Longest;
		}
		Narrowest = std::min(Narrowest, Free);
	}
	return Narrowest;
}

namespace
{
/** Visits points a hand's breadth apart, or further apart on a very long line. */
template <class F>
void WalkAlong(const std::vector<Vec>& Line, F Visit)
{
	double Length = 0, Next = 0, Walked = 0;
	for (std::size_t I = 0; I + 1 < Line.size(); ++I)
	{
		Length += Distance(Line[I], Line[I + 1]);
	}
	const double Stride = std::max(8.0, Length / 60);
	for (std::size_t I = 0; I + 1 < Line.size(); ++I)
	{
		const double Part = Distance(Line[I], Line[I + 1]);
		for (; Next <= Walked + Part; Next += Stride)
		{
			Visit(Part > 0 ? Line[I] + (Line[I + 1] - Line[I]) * ((Next - Walked) / Part) : Line[I]);
		}
		Walked += Part;
	}
}
}

double NarrowestAlong(const WorldProbe& World, const std::vector<Vec>& Line, const Body& Who, Vec& Where)
{
	double Narrowest = 1e30;
	WalkAlong(Line, [&](const Vec& At) {
		const double Here = ClearWidth(World, At, Who, Geometry::Collision);
		if (Here > 0 && Here < Narrowest)
		{
			Narrowest = Here;
			Where = At;
		}
	});
	return Narrowest;
}

double LowestAlong(const WorldProbe& World, const std::vector<Vec>& Line, std::int32_t& Object)
{
	double Lowest = 1000;
	WalkAlong(Line, [&](const Vec& At) {
		const Contact Ceiling = World.Sweep(At + Vec{0, 0, Skin}, At + Vec{0, 0, Lowest}, 1, 2, Geometry::Collision);
		if (Ceiling.bHit && !Ceiling.bStartsInside && Ceiling.Point.Z - At.Z < Lowest)
		{
			Lowest = Ceiling.Point.Z - At.Z;
			Object = Ceiling.Object;
		}
	});
	return Lowest;
}

Tightness MeasureFit(const WorldProbe& World, const Vec& OnFloor, const Body& Who, double Cell)
{
	Tightness Best;
	Best.Where = OnFloor;
	const auto Try = [&](const Vec& At) {
		Floor Under;
		if (!NearestFloor(World, At.X, At.Y, OnFloor.Z, std::max(Who.StepHeight, 8.0), Under))
		{
			return;
		}
		const Vec Spot{At.X, At.Y, Under.Z};
		const auto Slim = [&](double Radius) { return StandsHere(World, Spot, Radius, Who.Height, Who.StepHeight, Best.Object); };
		if (Best.Radius < Who.Radius && Slim(Best.Radius + 1))
		{
			Best.Radius = Largest(Best.Radius + 1, Who.Radius, Slim);
			Best.Where = Spot;
		}
		const auto Short = [&](double Height) { return StandsHere(World, Spot, Who.Radius, Height, Who.StepHeight, Best.Object); };
		const double Lowest = std::max(2 * Who.Radius, Best.Height + 1);
		if (Best.Height < Who.Height && Lowest <= Who.Height && Short(Lowest))
		{
			Best.Height = Largest(Lowest, Who.Height, Short);
		}
	};
	for (double Step = Cell / 5; Step > 1; Step /= 2)
	{
		const Vec Center = Step == Cell / 5 ? OnFloor : Best.Where;
		const int Reach = Step == Cell / 5 ? 2 : 1;
		for (int Y = -Reach; Y <= Reach; ++Y)
		{
			for (int X = -Reach; X <= Reach; ++X)
			{
				Try(Center + Vec{X * Step, Y * Step, 0});
			}
		}
	}
	return Best;
}

double PassingRadius(const WorldProbe& World, const std::vector<Vec>& Line, const Body& Who)
{
	const Vec Lift{0, 0, Who.StepHeight + Skin};
	return Largest(0, Who.Radius, [&](double Radius) {
		for (std::size_t I = 0; I + 1 < Line.size(); ++I)
		{
			if (World.Sweep(Line[I] + Lift, Line[I + 1] + Lift, Radius, std::max(Who.Height - Who.StepHeight, 2 * Radius), Geometry::Collision).bHit)
			{
				return false;
			}
		}
		return true;
	});
}

Steps CountSteps(const WorldProbe& World, const std::vector<Vec>& Line, double MaxRise)
{
	constexpr double Stride = 4, Sharp = 6;
	struct Way
	{
		Steps Found;
		double First = 0, Last = 0;
	} Ways[2]; // up, down
	bool bOnFloor = false;
	double Z = 0, Walked = 0;
	std::int32_t Object = -1;
	std::vector<Floor> Floors;
	for (std::size_t I = 0; I + 1 < Line.size(); ++I)
	{
		const Vec Along = Line[I + 1] - Line[I];
		const int Parts = std::max(1, static_cast<int>(Length2D(Along) / Stride));
		for (int P = 0; P < Parts; ++P)
		{
			const Vec At = Line[I] + Along * (static_cast<double>(P) / Parts);
			Walked += Length2D(Along) / Parts;
			const double From = bOnFloor ? Z : At.Z;
			Floors.clear();
			World.FindFloors(At.X, At.Y, From - MaxRise, From + MaxRise, Floors);
			// Skip surfaces buried in other collision, such as the ground under a staircase.
			std::sort(Floors.begin(), Floors.end(), [From](const Floor& A, const Floor& B) { return std::fabs(A.Z - From) < std::fabs(B.Z - From); });
			const auto Next = std::find_if(Floors.begin(), Floors.end(), [&](const Floor& One) {
				const Vec Above{At.X, At.Y, One.Z + Skin};
				return !World.Sweep(Above + Vec{0, 0, 1}, Above, 1, 40, Geometry::Collision).bHit;
			});
			if (Next == Floors.end())
			{
				continue;
			}
			const double Rise = Next->Z - Z;
			if (bOnFloor && std::fabs(Rise) > Sharp)
			{
				Way& Same = Ways[Rise > 0 ? 0 : 1];
				Same.First = Same.Found.Count ? Same.First : Walked;
				Same.Last = Walked;
				++Same.Found.Count;
				// The lowest of many equal steps, whatever the rounding: the highest one ends on another object.
				if (std::fabs(Rise) > Same.Found.Highest + (Rise > 0 ? 0.1 : -0.1))
				{
					Same.Found.Object = Rise > 0 ? Next->Object : Object;
					Same.Found.Highest = std::fabs(Rise);
					Same.Found.HighestAt = {At.X, At.Y, std::min(Z, Next->Z)};
				}
			}
			Z = Next->Z;
			Object = Next->Object;
			bOnFloor = true;
		}
	}
	Way& Main = Ways[Ways[1].Found.Count > Ways[0].Found.Count];
	Main.Found.Tread = Main.Found.Count > 1 ? (Main.Last - Main.First) / (Main.Found.Count - 1) : 0;
	return Main.Found;
}

bool WalksDown(const WorldProbe& World, const Vec& From, double Level, double MaxStep)
{
	constexpr double Stride = 8, Farthest = 500;
	for (int Turn = 0; Turn < 16; ++Turn)
	{
		const Vec Along{std::cos(Turn * Pi / 8), std::sin(Turn * Pi / 8), 0};
		Floor Next;
		Next.Z = From.Z;
		for (double Walked = Stride; Walked <= Farthest; Walked += Stride)
		{
			const Vec At = From + Along * Walked;
			const double Before = Next.Z;
			if (!NearestFloor(World, At.X, At.Y, Before, MaxStep, Next) || Next.Z > Before + 1)
			{
				break;
			}
			if (Next.Z <= Level + 1)
			{
				return true;
			}
		}
	}
	return false;
}

bool CanSee(const WorldProbe& World, const Vec& From, const Vec& To)
{
	return !World.Sweep(From, To, 1, 2, Geometry::Visible).bHit;
}
}
