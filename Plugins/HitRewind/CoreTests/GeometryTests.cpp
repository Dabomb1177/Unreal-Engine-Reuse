#include "TestKit.h"

using namespace kit;

namespace
{
double Gap(const Capsule& Shape, const Vec3& Point)
{
	return DistanceBetween(ClosestOnSegment(Shape.Line, Point), Point) - Shape.Radius;
}
}

TEST(RayAgainstCapsuleMatchesBruteForce)
{
	Dice Random(1);
	int Hits = 0;
	for (int Case = 0; Case < 5000; ++Case)
	{
		// Every kind: spheres, long thin ones, rays along the axis, rays that start inside.
		Capsule Shape{{Random.InBox(100), {}}, Random.Range(1, 60)};
		Shape.Line.B = Case % 5 == 0 ? Shape.Line.A : Shape.Line.A + Random.Direction() * Random.Range(0, 200);
		const Vec3 Offset = Case % 7 == 0 ? Vec3{3e6, -2e6, 1e5} : Vec3{};
		const Vec3 Aim = Mix(Shape.Line.A, Shape.Line.B, Random.Unit()) + Random.InBox(60);
		const Vec3 Direction = Case % 11 == 0 && Case % 5 ? Normalized(Shape.Line.B - Shape.Line.A) : Random.Direction();
		const Vec3 Origin = Aim - Direction * Random.Range(0, 400);
		const double Length = Random.Range(1, 800);

		double Enter = 0, Exit = 0;
		const Capsule Moved{{Shape.Line.A + Offset, Shape.Line.B + Offset}, Shape.Radius};
		const bool bHit = IntersectCapsule(Origin + Offset, Direction, Length, Moved, Enter, Exit);

		double First = -1, Last = -1, Smallest = 1e9;
		constexpr int Steps = 800;
		for (int I = 0; I <= Steps; ++I)
		{
			const double T = Length * I / Steps;
			const double G = Gap(Shape, Origin + Direction * T);
			Smallest = std::min(Smallest, G);
			if (G <= 0)
			{
				First = First < 0 ? T : First;
				Last = T;
			}
		}
		const double Resolution = Length / Steps;
		if (First >= 0)
		{
			++Hits;
			EXPECT(bHit);
			EXPECT(Enter <= First + 1e-6 && Enter >= First - Resolution - 1e-6);
			EXPECT(Exit >= Last - 1e-6 && Exit <= Last + Resolution + 1e-6);
			// The end points really are on the surface.
			EXPECT(Enter == 0 || std::fabs(Gap(Shape, Origin + Direction * Enter)) < 1e-5);
			EXPECT(Exit == Length || std::fabs(Gap(Shape, Origin + Direction * Exit)) < 1e-5);
		}
		else if (bHit)
		{
			EXPECT(Exit - Enter <= Resolution && Smallest < Resolution);
		}
	}
	EXPECT(Hits > 1500 && Hits < 4500);
}

TEST(SegmentDistanceMatchesBruteForce)
{
	Dice Random(2);
	for (int Case = 0; Case < 3000; ++Case)
	{
		Segment First{Random.InBox(50), Random.InBox(50)};
		Segment Second{Random.InBox(50), Random.InBox(50)};
		if (Case % 4 == 0) { Second.B = Second.A + (First.B - First.A) * Random.Range(-1, 1); } // parallel
		if (Case % 6 == 0) { First.B = First.A; }
		double Best = 1e9;
		for (int I = 0; I <= 200; ++I)
		{
			const Vec3 P = Mix(First.A, First.B, I / 200.0);
			Best = std::min(Best, DistanceBetween(P, ClosestOnSegment(Second, P)));
		}
		const double Exact = SegmentDistance(First, Second);
		EXPECT(Exact <= Best + 1e-9);
		EXPECT(Exact >= Best - LengthOf(First.B - First.A) / 400);
		EXPECT_NEAR(Exact, SegmentDistance(Second, First), 1e-6);
	}
}

TEST(MovingCapsulesMatchBruteForce)
{
	Dice Random(3);
	int Hits = 0;
	for (int Case = 0; Case < 3000; ++Case)
	{
		const auto Mover = [&](double Travel)
		{
			MovingCapsule M;
			M.Start = {Random.InBox(60), Random.InBox(60)};
			const Vec3 Move = Random.InBox(Travel);
			M.End = {M.Start.A + Move + Random.InBox(20), M.Start.B + Move + Random.InBox(20)};
			M.Radius = Random.Range(0, 15);
			return M;
		};
		const MovingCapsule First = Mover(Case % 3 ? 100 : 0);
		const MovingCapsule Second = Mover(100);
		double Truth = -1, Smallest = 1e9;
		constexpr int Steps = 1024;
		for (int I = 0; I <= Steps && Truth < 0; ++I)
		{
			const double G = SegmentDistance(First.At(double(I) / Steps), Second.At(double(I) / Steps)) - First.Radius - Second.Radius;
			Smallest = std::min(Smallest, G);
			Truth = G <= 0 ? double(I) / Steps : -1;
		}
		double Time = -1;
		const bool bHit = SweepCapsules(First, Second, Time);
		Hits += bHit;
		// The smallest step may skip a touch shallower than half a centimetre, nothing deeper.
		if (Truth >= 0 && bHit) { EXPECT_NEAR(Time, Truth, 1.0 / 256 + 1e-9); }
		else if (Truth >= 0) { EXPECT(Smallest > -0.5); }
		else if (bHit) { EXPECT(Smallest < 0.5); }
	}
	EXPECT(Hits > 500);
}

TEST(CapsulesSlidingAlongEachOtherEnd)
{
	// The gap is tiny and never closes: the worst case for conservative advancement.
	const MovingCapsule Rail{{{0, 0, 0}, {1000, 0, 0}}, {{0, 0, 0}, {1000, 0, 0}}, 10};
	const MovingCapsule Slider{{{0, 20.001, 0}, {50, 20.001, 0}}, {{900, 20.001, 0}, {950, 20.001, 0}}, 10};
	double Time = 0;
	EXPECT(!SweepCapsules(Rail, Slider, Time));
	const MovingCapsule Still{{{0, 0, 0}, {0, 0, 0}}, {{0, 0, 0}, {0, 0, 0}}, 1};
	EXPECT(SweepCapsules(Still, Still, Time));
	EXPECT_EQ(Time, 0.0);
}
