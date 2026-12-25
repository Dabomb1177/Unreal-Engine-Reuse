#include "TestKit.h"

#include <chrono>

using namespace kit;

namespace
{
const ShapeInfo Ball{10, 1, Body};
const Segment AtRoot{};

/** The X position a history reports for a one-sphere target, or -1e9 when it is absent. */
double PlaceAt(const PoseHistory& History, TargetHandle Handle, double Time)
{
	Transform Root;
	return History.RootAt(Handle, Time, Root) ? Root.Position.X : -1e9;
}
}

TEST(InterpolatesWhateverTheTickRate)
{
	for (const double Rate : {7.0, 10.0, 30.0, 47.0, 60.0, 144.0, 1000.0})
	{
		PoseHistory History;
		const TargetHandle Handle = History.Add({&Ball, 1});
		const auto Path = [](double T) { return 300 * T; };
		double Now = 5;
		for (; Now < 9; Now += 1 / Rate)
		{
			EXPECT(History.Record(Handle, Now, {{Path(Now), 0, 0}, {}}, {&AtRoot, 1}));
			EXPECT_NEAR(PlaceAt(History, Handle, Now), Path(Now), 0.02); // the newest state is always known
		}
		Now -= 1 / Rate;
		// The whole promised window is there, however fast Record was called.
		for (double Age = 0; Age <= 0.8; Age += 0.013)
		{
			EXPECT_NEAR(PlaceAt(History, Handle, Now - Age), Path(Now - Age), 0.05);
		}
		EXPECT_NEAR(PlaceAt(History, Handle, Now + 1), Path(Now), 0.05);
	}
}

TEST(UnsteadyTicksLoseNoSamples)
{
	// A server at 30 ticks per second is never exact. A target that turns round every fifth of a second
	// shows whether the corners of its path survive.
	const auto Path = [](double T) { const double Part = std::fmod(T, 0.4); return 600 * (Part < 0.2 ? Part : 0.4 - Part); };
	double Worst = 0;
	for (std::uint64_t Seed = 1; Seed <= 10; ++Seed)
	{
		Dice Random(Seed);
		PoseHistory History;
		const TargetHandle Handle = History.Add({&Ball, 1});
		std::vector<double> Ticks;
		double Now = 1;
		for (int Tick = 0; Tick < 200; ++Tick)
		{
			Now += Random.Range(0.97, 1.03) / 30;
			Ticks.push_back(Now);
			History.Record(Handle, Now, {{Path(Now), 0, 0}, {}}, {&AtRoot, 1});
		}
		for (const double Tick : Ticks)
		{
			if (Tick > Now - 0.8) { Worst = std::max(Worst, std::fabs(PlaceAt(History, Handle, Tick) - Path(Tick))); }
		}
	}
	EXPECT(Worst < 0.1);
}

TEST(TurnsAndLimbsInterpolate)
{
	PoseHistory History;
	const ShapeInfo Arm{4, 1, Limb};
	const TargetHandle Handle = History.Add({&Arm, 1});
	const auto PoseAt = [](double T) { return Transform{{100 * T, -50 * T, 10}, Yaw(4 * T)}; };
	const auto ArmAt = [](double T) { return Segment{{0, 20, 100}, {60 * std::cos(5 * T), 20, 100 + 60 * std::sin(5 * T)}}; };
	for (double T = 0; T <= 2.0001; T += 1.0 / 30)
	{
		const Segment Line = ArmAt(T);
		History.Record(Handle, T, PoseAt(T), {&Line, 1});
	}
	std::vector<Capsule> Shapes;
	double Worst = 0;
	for (double T = 1.4; T < 2; T += 0.0071)
	{
		REQUIRE(History.ShapesAt(Handle, T, Shapes) && Shapes.size() == 1);
		Worst = std::max(Worst, DistanceBetween(Shapes[0].Line.B, PoseAt(T).ToWorld(ArmAt(T).B)));
	}
	EXPECT(Worst < 0.5);
}

TEST(TeleportSpawnAndDeath)
{
	PoseHistory History;
	std::vector<Hit> Hits;
	const TargetHandle Handle = History.Add({&Ball, 1});
	const auto CanHit = [&](double Time, double X)
	{
		Hits.clear();
		History.TraceRay(Time, {X, -500, 0}, {0, 1, 0}, 1000, 0, {}, Hits);
		return !Hits.empty();
	};
	for (int I = 0; I < 10; ++I) { History.Record(Handle, 1 + I * 0.03, {{0, 0, 0}, {}}, {&AtRoot, 1}); }
	// Moves 90 m between two samples, without being told that it is a jump.
	for (int I = 10; I < 20; ++I) { History.Record(Handle, 1 + I * 0.03, {{9000, 0, 0}, {}}, {&AtRoot, 1}); }
	EXPECT(!CanHit(0.99, 0));  // not spawned yet
	EXPECT(CanHit(1.0, 0));
	EXPECT(CanHit(1.285, 0) && !CanHit(1.285, 9000)); // the old place holds until the jump
	EXPECT(CanHit(1.301, 9000) && !CanHit(1.301, 0));
	for (double X = 100; X < 8900; X += 50) { EXPECT(!CanHit(1.285, X)); } // never in between
	const auto Touches = [&](double X)
	{
		Hits.clear();
		History.Sweep(1.28, 1.31, {{{X, 0, -20}, {X, 0, 20}}, {{X, 0, -20}, {X, 0, 20}}, 5}, {}, Hits);
		return !Hits.empty();
	};
	EXPECT(Touches(0) && !Touches(3000) && !Touches(4500) && !Touches(6000)); // nor for a blade
	// A short jump has to be announced.
	History.Record(Handle, 1.60, {{9080, 0, 0}, {}}, {&AtRoot, 1}, true);
	EXPECT(CanHit(1.59, 9000) && !CanHit(1.59, 9040) && CanHit(1.60, 9080));

	History.End(Handle, 1.65);
	EXPECT(!History.Record(Handle, 1.7, {}, {&AtRoot, 1}));
	EXPECT(CanHit(1.62, 9080) && Hits[0].bEnded);
	EXPECT(!CanHit(1.65, 9080));
	History.Expire(2.4);
	EXPECT(CanHit(1.62, 9080));
	History.Expire(2.5);
	EXPECT(!CanHit(1.62, 9080));
	EXPECT_EQ(History.Num(), 0u);

	// The place is reused, and the old handle does not reach the new owner.
	const TargetHandle Next = History.Add({&Ball, 1});
	EXPECT_EQ(Next.Slot, Handle.Slot);
	EXPECT(!(Next == Handle));
	EXPECT(!History.Record(Handle, 3, {}, {&AtRoot, 1}));
	EXPECT(History.Record(Next, 3, {}, {&AtRoot, 1}));
	EXPECT(!CanHit(1.62, 9080));
}

TEST(ChangedShapesKeepThePast)
{
	// A zombie that loses an arm while others shoot at it must stay hittable where they see it.
	PoseHistory History;
	std::vector<Hit> Hits;
	const TargetHandle Handle = History.Add({&Ball, 1});
	History.Configure(Handle, 3, 0.5);
	const auto Path = [](double T) { return Vec3{400 * T, 0, 0}; };
	for (double T = 1; T <= 2.0001; T += 1.0 / 60) { History.Record(Handle, T, {Path(T), {}}, {&AtRoot, 1}); }
	const auto Shoot = [&](double Time, double Height)
	{
		Hits.clear();
		History.TraceRay(Time, Path(Time) + Vec3{0, -500, Height}, {0, 1, 0}, 1000, 0, {}, Hits);
		return Hits.size() == 1 && Hits[0].Target == Handle && !Hits[0].bEnded;
	};
	EXPECT(Shoot(1.8, 0) && !Shoot(1.8, 300));

	const ShapeInfo Two[] = {{10, 1, Body}, {10, 2, Head}};
	const Segment Pose[] = {{{0, 0, 100}, {0, 0, 100}}, {{0, 0, 300}, {0, 0, 300}}}; // reaches farther than before
	EXPECT(History.SetShapes(Handle, Two, Pose));
	for (const double Time : {1.25, 1.8, 2.0})
	{
		EXPECT(!Shoot(Time, 0) && Shoot(Time, 100) && Shoot(Time, 300));
		EXPECT(Hits.size() == 1 && Hits[0].Zone == Head);
	}
	EXPECT_EQ(int(History.TeamOf(Handle)), 3);
	EXPECT(!History.Record(Handle, 2.1, {Path(2.1), {}}, {&AtRoot, 1})); // the old number of shapes
	EXPECT(History.Record(Handle, 2.1, {Path(2.1), {}}, Pose));
	EXPECT(Shoot(2.05, 300));

	const Segment Bad[] = {{}, {{0, std::nan(""), 0}, {}}};
	EXPECT(!History.SetShapes(Handle, Two, Bad) && !History.SetShapes(Handle, Two, {&AtRoot, 1}) && !History.SetShapes(Handle, {}, {}));
	EXPECT(Shoot(2.05, 300));
	History.End(Handle, 2.1);
	EXPECT(!History.SetShapes(Handle, Two, Pose) && !History.SetShapes({}, Two, Pose));
}

TEST(OnlyPossibleOvershootIsBelieved)
{
	PoseHistory History;
	const TargetHandle Straight = History.Add({&Ball, 1});
	const TargetHandle Turner = History.Add({&Ball, 1});
	const TargetHandle Jumper = History.Add({&Ball, 1});
	for (double T = 0; T <= 1.0001; T += 1.0 / 30)
	{
		// Turns from +X to +Y at 0.8 s.
		const Vec3 Turning = T < 0.8 ? Vec3{500 * T, 0, 0} : Vec3{400, 500 * (T - 0.8), 0};
		History.Record(Straight, T, {{500 * T, 0, 0}, {}}, {&AtRoot, 1});
		History.Record(Turner, T, {Turning, {}}, {&AtRoot, 1});
		History.Record(Jumper, T, {{T < 0.9 ? 100 * T : 90, T < 0.9 ? 0 : 3000.0, 0}, {}}, {&AtRoot, 1});
	}
	// A client whose last news is from before the turn draws it 50 cm on along X. It is really 50 cm along Y.
	const Vec3 Drawn = History.Overshoot(Turner, {450, 0, 0}, 0.9, 0.3, 500);
	EXPECT(DistanceBetween(Drawn, {50, -50, 0}) < 3);
	EXPECT_NEAR(LengthOf(History.Overshoot(Turner, {450, 0, 0}, 0.9, 0.3, 20)), 20, 1e-6);
	EXPECT(LengthOf(History.Overshoot(Turner, {450, 0, 0}, 0.9, 0.05, 500)) < 3); // no news is that old
	EXPECT(LengthOf(History.Overshoot(Jumper, {90, 0, 0}, 0.95, 0.3, 500)) < 3);  // it has jumped since
	EXPECT_EQ(LengthOf(History.Overshoot({9, 9}, {}, 0.9, 0.3, 500)), 0.0);
	EXPECT_EQ(LengthOf(History.Overshoot(Turner, {std::nan(""), 0, 0}, 0.9, 0.3, 500)), 0.0);

	// Whatever a cheater claims, the target is only accepted where running straight on could put it.
	Dice Random(12);
	for (int Case = 0; Case < 5000; ++Case)
	{
		const double Time = Random.Range(0.7, 1);
		const Vec3 Claimed = Vec3{400, 0, 0} + Random.InBox(300);
		EXPECT(LengthOf(History.Overshoot(Straight, Claimed, Time, 0.3, 500)) < 0.5);
		Transform Root;
		History.RootAt(Turner, Time, Root);
		const Vec3 Place = Root.Position + History.Overshoot(Turner, Claimed, Time, 0.3, 500);
		EXPECT(Place.X <= 500 * Time + 1 && Place.Y >= -1 && Place.Y <= 101 && std::fabs(Place.Z) < 1);
	}
}

TEST(OffsetMovesOneTargetAndNotItsHits)
{
	PoseHistory History;
	const TargetHandle Handle = History.Add({&Ball, 1});
	const TargetHandle Other = History.Add({&Ball, 1});
	History.Record(Handle, 1, {{500, 0, 0}, {}}, {&AtRoot, 1});
	History.Record(Other, 1, {{800, 0, 0}, {}}, {&AtRoot, 1});
	const Leniency Lenient{Handle, NoShape, 0, {0, 300, 0}};
	std::vector<Hit> Hits;
	History.TraceRay(1, {0, 300, 0}, {1, 0, 0}, 1000, 0, Lenient, Hits);
	History.Sweep(1, 1, {{{0, 300, 0}, {0, 300, 0}}, {{1000, 300, 0}, {1000, 300, 0}}, 0}, Lenient, Hits);
	REQUIRE(Hits.size() == 2);
	for (const Hit& H : Hits)
	{
		EXPECT(H.Target == Handle);
		EXPECT(DistanceBetween(H.Point, {490, 0, 0}) < 0.1); // on the body the server has
	}
	Hits.clear();
	History.TraceRay(1, {0, 0, 0}, {1, 0, 0}, 1000, 0, Lenient, Hits);
	REQUIRE(Hits.size() == 1);
	EXPECT(Hits[0].Target == Other);
}

TEST(HistoryRefusesMalformedInput)
{
	const double Nan = std::nan("");
	const double Infinity = std::numeric_limits<double>::infinity();
	PoseHistory History({Nan, -1, Nan, 2});
	EXPECT(!History.Add({}).IsSet());
	const std::vector<ShapeInfo> TooMany(MostShapes + 1);
	EXPECT(!History.Add(TooMany).IsSet());
	const ShapeInfo Odd{Nan, -5, 0};
	const TargetHandle Handle = History.Add({&Odd, 1});
	REQUIRE(Handle.IsSet());
	EXPECT(History.Add({&Ball, 1}).IsSet());
	EXPECT(!History.Add({&Ball, 1}).IsSet()); // full

	EXPECT(History.Record(Handle, 1, {}, {&AtRoot, 1}));
	EXPECT(!History.Record(Handle, 0.5, {}, {&AtRoot, 1}));                 // back in time
	EXPECT(!History.Record(Handle, 2, {}, {}));                             // wrong number of shapes
	EXPECT(!History.Record({}, 2, {}, {&AtRoot, 1}));
	EXPECT(!History.Record({77, 1}, 2, {}, {&AtRoot, 1}));
	for (const double Bad : {Nan, Infinity, -Infinity, 1e300})
	{
		const Segment BadLine{{0, Bad, 0}, {}};
		EXPECT(!History.Record(Handle, Bad, {}, {&AtRoot, 1}));
		EXPECT(!History.Record(Handle, 2, {{0, 0, Bad}, {}}, {&AtRoot, 1}));
		EXPECT(!History.Record(Handle, 2, {{}, {0, Bad, 0, 1}}, {&AtRoot, 1}));
		EXPECT(!History.Record(Handle, 2, {}, {&BadLine, 1}));
	}
	EXPECT(History.Record(Handle, 2, {{}, {0, 0, 0, 0}}, {&AtRoot, 1})); // no rotation is no turn
	EXPECT_EQ(PlaceAt(History, Handle, Nan), -1e9);
	EXPECT_EQ(History.MomentSeenAt(Handle, {Nan, 0, 0}, 1, 2, 1.5), 1.5);
}

TEST(BroadPhaseNeverLosesAHit)
{
	// Every target is compared with an exact test of its own shapes.
	Dice Random(4);
	PoseHistory History;
	std::vector<TargetHandle> Handles;
	std::vector<Vec3> Feet, Speed;
	for (int I = 0; I < 120; ++I)
	{
		Handles.push_back(AddPerson(History));
		Feet.push_back({Random.Range(-1500, 1500), Random.Range(-1500, 1500), Random.Range(0, 300)});
		Speed.push_back({Random.Range(-600, 600), Random.Range(-600, 600), 0});
	}
	const std::vector<ShapeInfo> Infos = Person().Shapes;
	std::vector<Hit> Hits;
	std::vector<Capsule> Shapes;
	int Total = 0;
	std::uint32_t Tested = 0;
	int Rays = 0;
	double Now = 0;
	for (int Tick = 0; Tick < 200; ++Tick)
	{
		Now += Random.Range(0.005, 0.05);
		for (std::size_t I = 0; I < Handles.size(); ++I)
		{
			Feet[I] = Feet[I] + Speed[I] * 0.03;
			if (Random.Chance(0.01)) { Feet[I] = {Random.Range(-1500, 1500), Random.Range(-1500, 1500), 0}; }
			RecordPerson(History, Handles[I], Now, Feet[I], Now * 9 + double(I));
		}
		for (int Ray = 0; Ray < 10; ++Ray, ++Rays)
		{
			const Vec3 Origin{Random.Range(-2000, 2000), Random.Range(-2000, 2000), Random.Range(50, 250)};
			const double Time = Now - Random.Range(0, 0.4);
			const Vec3 Aim = Feet[std::size_t(Random.Range(0, 120))] + Vec3{Random.Normal() * 30, Random.Normal() * 30, 110};
			const Vec3 Direction = Normalized(Aim - Origin);
			Hits.clear();
			Tested += History.TraceRay(Time, Origin, Direction, 5000, 0, {}, Hits);
			std::size_t Expected = 0;
			for (const TargetHandle Handle : Handles)
			{
				double First = 1e9;
				History.ShapesAt(Handle, Time, Shapes);
				for (const Capsule& Shape : Shapes)
				{
					double Enter = 0, Exit = 0;
					if (IntersectCapsule(Origin, Direction, 5000, Shape, Enter, Exit)) { First = std::min(First, Enter); }
				}
				const auto Match = std::find_if(Hits.begin(), Hits.end(), [&](const Hit& H) { return H.Target == Handle; });
				EXPECT_EQ(Match != Hits.end(), First < 1e9);
				if (Match != Hits.end() && First < 1e9)
				{
					EXPECT_NEAR(Match->Distance, First, 1e-6);
					EXPECT(Infos[Match->Shape].Zone == Match->Zone && std::fabs(LengthOf(Match->Normal) - 1) < 1e-9);
				}
				Expected += First < 1e9;
			}
			EXPECT_EQ(Hits.size(), Expected);
			Total += int(Expected);
		}
	}
	EXPECT(Total > 1000);
	std::printf("broad phase: %.1f of 120 targets tested exactly, %.1f hit\n", double(Tested) / Rays, double(Total) / Rays);
	EXPECT(double(Tested) / Rays < 12);
}

TEST(SweepsNeverLoseAHit)
{
	// Short blades and very long ones against an exact test of every shape, with and without leniency.
	Dice Random(14);
	PoseHistory History;
	std::vector<TargetHandle> Handles;
	for (int I = 0; I < 25; ++I) { Handles.push_back(AddPerson(History)); }
	const std::vector<ShapeInfo> Infos = Person().Shapes;
	for (double T = 0; T <= 0.5001; T += 1.0 / 30)
	{
		for (std::size_t I = 0; I < Handles.size(); ++I)
		{
			const double Turn = double(I);
			RecordPerson(History, Handles[I], T, Vec3{300 * std::cos(Turn), 300 * std::sin(Turn), 0} * (1 + T), T * 9 + Turn);
		}
	}
	std::vector<Hit> Hits;
	std::vector<Capsule> From, To;
	int Total = 0, OnlyLenient = 0;
	for (int Case = 0; Case < 3000; ++Case)
	{
		const double T0 = Random.Range(0.02, 0.4);
		const double T1 = T0 + Random.Range(0, 0.08);
		const Vec3 Along = Random.InBox(Case % 2 ? 60 : 400);
		const double Turn = double(std::size_t(Case) % Handles.size());
		const Vec3 At = Vec3{360 * std::cos(Turn), 360 * std::sin(Turn), 100} + Random.InBox(120);
		const Vec3 Move = Random.InBox(40);
		const MovingCapsule Mover{{At - Along, At + Along}, {At + Move - Along, At + Move + Along}, Random.Range(0, 10)};
		Leniency Lenient;
		Lenient.Target = Handles[std::size_t(Case) % Handles.size()];
		Lenient.Distance = Random.Range(0, 6);
		Lenient.Offset = Random.InBox(30);
		Hits.clear();
		History.Sweep(T0, T1, Mover, Lenient, Hits);
		for (const TargetHandle Handle : Handles)
		{
			REQUIRE(History.ShapesAt(Handle, T0, From) && History.ShapesAt(Handle, T1, To));
			const auto FirstTouch = [&](const Vec3& Offset, double Extra)
			{
				const auto Moved = [&](const Segment& Line) { return Segment{Line.A + Offset, Line.B + Offset}; };
				double First = 2, When = 0;
				for (std::size_t I = 0; I < From.size(); ++I)
				{
					const MovingCapsule Shape{Moved(From[I].Line), Moved(To[I].Line), Infos[I].Radius + Extra};
					if (SweepCapsules(Mover, Shape, When)) { First = std::min(First, When); }
				}
				return First;
			};
			const bool bLenient = Handle == Lenient.Target;
			const double Expected = bLenient ? FirstTouch(Lenient.Offset, Lenient.Distance) : FirstTouch({}, 0);
			const auto Match = std::find_if(Hits.begin(), Hits.end(), [&](const Hit& H) { return H.Target == Handle; });
			EXPECT_EQ(Match != Hits.end(), Expected < 2);
			if (Match != Hits.end()) { EXPECT_NEAR(Match->Distance, Expected, 0.02); }
			Total += Expected < 2;
			OnlyLenient += bLenient && Expected < 2 && FirstTouch({}, 0) >= 2;
		}
	}
	std::printf("sweeps: %d hits, %d of them only with leniency\n", Total, OnlyLenient);
	EXPECT(Total > 500 && OnlyLenient > 50);
}

TEST(CostWith300Targets)
{
	using Clock = std::chrono::steady_clock;
	const auto Micro = [](Clock::duration D) { return std::chrono::duration<double, std::micro>(D).count(); };
	Dice Random(5);
	PoseHistory History;
	const Person People;
	std::vector<TargetHandle> Handles;
	std::vector<Vec3> Feet;
	for (int I = 0; I < 300; ++I)
	{
		Handles.push_back(AddPerson(History));
		Feet.push_back({Random.Range(200, 4000), Random.Range(-2000, 2000), 0});
	}
	std::vector<Segment> Lines;
	double Now = 0;
	Clock::duration Recording{};
	std::size_t Settled = 0;
	for (int Tick = 0; Tick < 300; ++Tick)
	{
		Now += 1.0 / 60;
		Person::Pose(Now * 9, Lines);
		const auto Start = Clock::now();
		for (std::size_t I = 0; I < Handles.size(); ++I)
		{
			Feet[I].X -= 1.5;
			History.Record(Handles[I], Now, {Feet[I], {}}, Lines);
		}
		Recording += Clock::now() - Start;
		Settled = Tick == 10 ? History.MemoryBytes() : Settled;
	}
	EXPECT_EQ(History.MemoryBytes(), Settled);
	EXPECT(Settled < 2'000'000);

	ShotJudge Judge;
	Shooter Fresh(1);
	Fresh.RecordOrigin(Now, {0, 0, 160});
	ShotResult Result;
	Weapon Rifle, Shotgun, Knife;
	Rifle.MostTargets = 3;
	Shotgun.Pellets = 12;
	Shotgun.SpreadDegrees = 5;
	Knife.Kind = WeaponKind::Melee;
	Knife.Range = 150;
	Knife.MostTargets = 4;
	std::size_t Hits = 0;
	const auto Time = [&](const Weapon& W)
	{
		constexpr int Shots = 2000;
		const auto Start = Clock::now();
		for (int I = 0; I < Shots; ++I)
		{
			Shooter By = Fresh;
			ShotRequest Request;
			Request.Sequence = 1;
			Request.Origin = {0, 0, 160};
			Request.Direction = Normalized(Vec3{1, Random.Range(-0.5, 0.5), Random.Range(-0.02, 0)});
			Request.ViewTime = Now - 0.1;
			Judge.Judge(By, W, Request, Now, History, OpenWorld(), Result);
			Hits += Result.Hits.size();
		}
		return Micro(Clock::now() - Start) / Shots;
	};
	const double RifleCost = Time(Rifle);
	const double ShotgunCost = Time(Shotgun);
	const double KnifeCost = Time(Knife);
	std::printf("300 targets of 15 shapes: record %.1f us per tick, rifle %.2f us, shotgun %.2f us, melee %.2f us, %zu kB\n",
		Micro(Recording) / 300, RifleCost, ShotgunCost, KnifeCost, Settled / 1024);
	EXPECT(Hits > 1000);
}
