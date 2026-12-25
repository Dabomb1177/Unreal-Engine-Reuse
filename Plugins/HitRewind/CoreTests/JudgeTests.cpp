#include "TestKit.h"

#include <map>

using namespace kit;

namespace
{
const Vec3 Eye{0, 0, 160};

/** A server with one shooter at the origin whose connection takes RoundTrip. */
struct Range
{
	PoseHistory History;
	ShotJudge Judge;
	Shooter By{7};
	WalledWorld World;
	ShotResult Result;
	double Now = 10;
	std::uint32_t Sequence = 0;

	explicit Range(double RoundTrip = 0.1, const Rules& R = {}) : Judge(R)
	{
		for (int I = 0; I < 40; ++I)
		{
			const double At = Now - 10 + I * 0.25;
			By.Latency.Echo(By.Latency.Stamp(At - RoundTrip), At);
		}
		By.RecordOrigin(Now, Eye);
	}

	ShotRequest Aim(const Vec3& At, double Age = 0.1)
	{
		ShotRequest Request;
		Request.Sequence = ++Sequence;
		Request.Origin = Eye;
		Request.Direction = Normalized(At - Eye);
		Request.ViewTime = Now - Age;
		return Request;
	}

	Verdict Fire(const ShotRequest& Request, const Weapon& W = {})
	{
		By.RecordOrigin(Now, Eye);
		return Judge.Judge(By, W, Request, Now, History, World, Result);
	}

	/** Records a person whose feet are at Path(time) during the last second. */
	template <class F> TargetHandle Walk(F Path, double CoverGrace = std::numeric_limits<double>::infinity())
	{
		const TargetHandle Handle = AddPerson(History, CoverGrace);
		for (double T = Now - 1; T <= Now + 1e-9; T += 1.0 / 30) { RecordPerson(History, Handle, T, Path(T)); }
		return Handle;
	}
	TargetHandle Stand(const Vec3& Feet) { return Walk([=](double) { return Feet; }); }
};
}

TEST(HitsThePastNotThePresent)
{
	Range R(0.15);
	const auto Path = [&](double T) { return Vec3{1000, 600 * (T - R.Now), 0}; };
	const TargetHandle Handle = R.Walk(Path);
	const Vec3 Seen = Path(R.Now - 0.15) + Vec3{0, 0, 120};
	EXPECT_EQ(R.Fire(R.Aim(Seen, 0.15)), Verdict::Accepted);
	REQUIRE(R.Result.Hits.size() == 1);
	EXPECT(R.Result.Hits[0].Target == Handle && R.Result.Hits[0].Zone == Body);
	EXPECT_NEAR(R.Result.Hits[0].Distance, 1000 - 16, 5);
	// Where it is by now was empty at the moment the shooter saw.
	R.By = Range(0.15).By;
	EXPECT_EQ(R.Fire(R.Aim(Path(R.Now) + Vec3{0, 0, 120}, 0.15)), Verdict::Accepted);
	EXPECT(R.Result.Hits.empty());
}

TEST(PiercesInOrderAndStopsAtWalls)
{
	Range R;
	const TargetHandle C = R.Stand({900, 0, 0});
	const TargetHandle A = R.Stand({300, 0, 0});
	const TargetHandle D = R.Stand({1200, 0, 0});
	const TargetHandle B = R.Stand({600, 0, 0});
	Weapon Rifle;
	Rifle.MostTargets = 3;
	Rifle.PierceScale = 0.5;
	R.Fire(R.Aim({1000, 0, 122}), Rifle);
	REQUIRE(R.Result.Hits.size() == 3);
	EXPECT(R.Result.Hits[0].Target == A && R.Result.Hits[1].Target == B && R.Result.Hits[2].Target == C);
	EXPECT_NEAR(R.Result.Hits[2].Scale / R.Result.Hits[2].DamageScale, 0.25, 1e-9);

	R.World.Walls = {{750, -100, 100}};
	R.Now += 1;
	Rifle.MostTargets = 8;
	R.Fire(R.Aim({1000, 0, 122}), Rifle);
	EXPECT_EQ(R.Result.Hits.size(), std::size_t(2));
	EXPECT(D.IsSet());
}

TEST(HeadBeatsTheNeckItOverlaps)
{
	// The neck capsule reaches into the head; a level shot at the lower part of the head touches the
	// neck first by a little. A shot at the chest that would leave through the head stays a body hit.
	PoseHistory History;
	const ShapeInfo Shapes[] = {{12, 1, Body}, {11, 2, Head}};
	const Segment Lines[] = {{{0, 0, 150}, {0, 0, 162}}, {{2, 0, 168}, {2, 0, 172}}};
	const TargetHandle Handle = History.Add(Shapes);
	History.Record(Handle, 1, {{100, 0, 0}, {}}, Lines);
	std::vector<Hit> Hits;
	History.TraceRay(1, {0, 0, 163}, {1, 0, 0}, 500, 0, {}, Hits);
	REQUIRE(Hits.size() == 1);
	EXPECT_EQ(int(Hits[0].Zone), int(Head));
	Hits.clear();
	History.TraceRay(1, {100, 0, 0}, {0, 0, 1}, 500, 0, {}, Hits);
	REQUIRE(Hits.size() == 1);
	EXPECT_EQ(int(Hits[0].Zone), int(Body));
}

TEST(PelletsMatchThePrediction)
{
	Weapon Shotgun;
	Shotgun.Pellets = 12;
	Shotgun.SpreadDegrees = 6;
	Shotgun.MostTargets = 2;
	Shotgun.Interval = 0.5;
	Range R;
	Dice Random(6);
	for (int I = 0; I < 15; ++I) { R.Stand({Random.Range(300, 900), Random.Range(-150, 150), 0}); }
	ShotPredictor Client;
	Client.SpreadKey = 7;
	ShotResult Seen;
	int Total = 0;
	for (int Shot = 0; Shot < 20; ++Shot)
	{
		std::uint32_t Number = 0;
		REQUIRE(Client.TryFire(R.Now, Shotgun, Number));
		ShotRequest Request = R.Aim({600, Random.Range(-60, 60), 120});
		Request.Sequence = Number;
		// Count by hand which pellets reach whom, and compare with both sides.
		std::map<std::uint32_t, std::uint32_t> Expected;
		for (std::uint32_t Pellet = 0; Pellet < 12; ++Pellet)
		{
			std::vector<Hit> Hits;
			R.History.TraceRay(R.Now, Eye, SpreadDirection(Request.Direction, 6, 7, std::uint32_t(Shot), Pellet), 20000, 0, {}, Hits);
			std::sort(Hits.begin(), Hits.end(), [](const Hit& A, const Hit& B) { return A.Distance < B.Distance; });
			for (std::size_t I = 0; I < std::min<std::size_t>(Hits.size(), 2); ++I, ++Total) { Expected[Hits[I].Target.Slot] |= 1u << Pellet; }
		}
		Request.Seen = Client.Predict(R.Judge, Shotgun, Request, R.Now, R.History, R.World, Seen);
		EXPECT_EQ(Request.Seen.Target.IsSet(), !Expected.empty());
		EXPECT_EQ(R.Fire(Request, Shotgun), Verdict::Accepted);
		for (const ShotResult* Side : {&Seen, &R.Result})
		{
			EXPECT_EQ(Side->Hits.size(), Expected.size()); // each target once
			for (const ShotHit& H : Side->Hits) { EXPECT_EQ(H.Pellets, Expected[H.Target.Slot]); }
		}
		// Every third answer reaches the client late: its numbering bridges that.
		if (Shot % 3 == 0) { Client.OnServerState(R.By.LastSequence(), R.By.AcceptedShots()); }
		R.Now += 0.5;
		for (std::uint32_t Slot = 0; Slot < 15; ++Slot)
		{
			Transform Root;
			R.History.RootAt({Slot, 1}, R.Now, Root);
			RecordPerson(R.History, {Slot, 1}, R.Now, Root.Position);
		}
	}
	EXPECT(Total > 60);
}

TEST(SpreadIsEvenAndCannotBeChosen)
{
	const Vec3 Forward = Normalized(Vec3{1, 2, 0.3});
	int Inner = 0;
	Vec3 Sum;
	constexpr int Num = 20000;
	for (std::uint32_t I = 0; I < Num; ++I)
	{
		const Vec3 D = SpreadDirection(Forward, 5, 1234, I / 8, I % 8);
		const double Off = std::acos(std::min(Dot(D, Forward), 1.0)) * 180 / std::numbers::pi;
		EXPECT(Off <= 5.0001);
		Inner += Off < 5 / std::sqrt(2.0);
		Sum = Sum + D;
	}
	EXPECT_NEAR(double(Inner) / Num, 0.5, 0.02); // half the area holds half the pellets
	EXPECT(DistanceBetween(Normalized(Sum), Forward) < 0.002);

	// Skipping numbers, refused shots and different contents do not move the spread on.
	Range R;
	Weapon Gun;
	Gun.SpreadDegrees = 5;
	Gun.Interval = 1;
	R.Fire(R.Aim({100, 0, 160}), Gun);
	EXPECT_EQ(R.Result.SpreadIndex, 0u);
	R.Sequence += 40;
	for (int I = 0; I < 20; ++I) { EXPECT(R.Fire(R.Aim({100, 0, 160}), Gun) != Verdict::Accepted); }
	R.Now += 1;
	EXPECT_EQ(R.Fire(R.Aim({100, 50, 160}), Gun), Verdict::Accepted);
	EXPECT_EQ(R.Result.SpreadIndex, 1u);
}

TEST(TargetsBehindCoverAreSafe)
{
	// The target crosses behind a wall at Y = 0. It moves 500 cm/s, so 0.1 s are 50 cm.
	const auto ShootAt = [](double HiddenFor, double Grace, double WallTop, HitOutcome& Out)
	{
		Range R(0.3);
		R.World.Walls = {{800, 0, 1000, -10, WallTop}};
		const auto Path = [&](double T) { return Vec3{1000, 500 * (T - (R.Now - HiddenFor)), 0}; };
		R.Walk(Path, Grace);
		R.Fire(R.Aim(Path(R.Now - 0.3) + Vec3{0, 0, 120}, 0.3));
		if (R.Result.Hits.empty()) { return false; }
		Out = R.Result.Hits[0].Outcome;
		return true;
	};
	const double Never = std::numeric_limits<double>::infinity();
	HitOutcome Outcome = HitOutcome::Damage;
	EXPECT(ShootAt(0.2, 0.1, 1000, Outcome) && Outcome == HitOutcome::ReachedCover);
	EXPECT(ShootAt(0.05, 0.1, 1000, Outcome) && Outcome == HitOutcome::Damage); // only just hidden
	EXPECT(ShootAt(0.2, Never, 1000, Outcome) && Outcome == HitOutcome::Damage); // zombies get no grace
	EXPECT(ShootAt(-1, 0.1, 1000, Outcome) && Outcome == HitOutcome::Damage);    // still in the open
	EXPECT(ShootAt(0.2, 0.1, 130, Outcome) && Outcome == HitOutcome::Damage);    // the head looks over the wall
}

TEST(ShotsStillMeetTheDead)
{
	Range R;
	const TargetHandle Front = R.Stand({500, 0, 0});
	const TargetHandle Back = R.Stand({800, 0, 0});
	R.History.End(Front, R.Now - 0.05);
	R.Fire(R.Aim({500, 0, 120}));
	REQUIRE(R.Result.Hits.size() == 1); // absorbed, as the shooter saw it
	EXPECT(R.Result.Hits[0].Target == Front && R.Result.Hits[0].Outcome == HitOutcome::AlreadyDead);
	R.Now += 0.5;
	RecordPerson(R.History, Back, R.Now, {800, 0, 0});
	R.Fire(R.Aim({500, 0, 120}));
	REQUIRE(R.Result.Hits.size() == 1);
	EXPECT(R.Result.Hits[0].Target == Back && R.Result.Hits[0].Outcome == HitOutcome::Damage);
}

TEST(ShotsPassThroughTheShooterAndFriends)
{
	for (const WeaponKind Kind : {WeaponKind::Bullet, WeaponKind::Melee, WeaponKind::Projectile})
	{
		Range R;
		const TargetHandle Self = R.Stand({0, 0, 0});
		const TargetHandle Friend = R.Stand({80, 0, 0});
		const TargetHandle Enemy = R.Stand({150, 0, 0});
		R.History.Configure(Self, 3, 1e9);
		R.History.Configure(Friend, 3, 1e9);
		R.History.Configure(Enemy, 4, 1e9);
		R.By.Spared = {Self, 3};
		Weapon W;
		W.Kind = Kind;
		W.Range = 200;
		R.Fire(R.Aim({150, 0, 150}), W);
		REQUIRE(R.Result.Hits.size() == 1);
		EXPECT(R.Result.Hits[0].Target == Enemy);
		// Without teams only the shooter itself is spared.
		R.By.Spared.Team = 0;
		R.Now += 0.2;
		R.Fire(R.Aim({150, 0, 150}), W);
		REQUIRE(R.Result.Hits.size() == 1);
		EXPECT(R.Result.Hits[0].Target == Friend);
	}
}

TEST(SwingsHitWhatTheyPassWhenTheyPassIt)
{
	Weapon Bat;
	Bat.Kind = WeaponKind::Melee;
	Bat.Range = 200;
	Bat.Radius = 5;
	Bat.ArcDegrees = 120;
	Bat.SwingSeconds = 0.2;
	Bat.MostTargets = 8;
	Range R;
	const TargetHandle Right = R.Stand({120, 100, 0});
	const TargetHandle Middle = R.Stand({150, 0, 0});
	const TargetHandle Left = R.Stand({120, -100, 0});
	R.Stand({-120, 0, 0});  // behind
	R.Stand({300, 0, 0});   // out of reach
	R.Fire(R.Aim({150, 0, 130}), Bat);
	REQUIRE(R.Result.Hits.size() == 3);
	EXPECT(R.Result.Hits[0].Target == Right && R.Result.Hits[1].Target == Middle && R.Result.Hits[2].Target == Left);
	EXPECT(R.Result.Hits[0].Time < R.Result.Hits[1].Time && R.Result.Hits[1].Time < R.Result.Hits[2].Time);

	R.World.Walls = {{60, -500, 30}};
	R.Now += 1;
	R.Fire(R.Aim({150, 0, 130}), Bat);
	REQUIRE(R.Result.Hits.size() >= 1);
	for (const ShotHit& H : R.Result.Hits) { EXPECT(H.Target == Right); }

	// Someone who dashes in behind the blade is missed; someone ahead of it is hit.
	for (const bool bAhead : {false, true})
	{
		Range Q;
		Q.Walk([&](double T)
		{
			const double Part = (T - (Q.Now - 0.3)) / 0.2; // the swing seen 0.1 s ago
			return Part < (bAhead ? 0.1 : 0.75) ? Vec3{900, 0, 0} : Vec3{130, 0, 0};
		});
		Q.Fire(Q.Aim({150, 0, 130}), Bat);
		EXPECT_EQ(Q.Result.Hits.size(), std::size_t(bAhead));
	}
	// A vertical chop reaches the head first.
	Range Q;
	Q.Stand({120, 0, 0});
	Bat.TiltDegrees = 90;
	Q.Fire(Q.Aim({150, 0, 160}), Bat);
	REQUIRE(Q.Result.Hits.size() == 1);
	EXPECT_EQ(int(Q.Result.Hits[0].Zone), int(Head));
}

TEST(ProjectilesCatchUpThenFly)
{
	Weapon Bolt;
	Bolt.Kind = WeaponKind::Projectile;
	Bolt.Speed = 2000;
	Bolt.Gravity = 980;
	Bolt.Radius = 3;
	Range R(0.2);
	EXPECT_EQ(R.Fire(R.Aim({1000, 0, 160}, 0.2), Bolt), Verdict::Accepted);
	Projectile& P = R.Result.Flight;
	EXPECT(P.bFlying);
	EXPECT_NEAR(P.Position.X, 400, 0.5);                    // already where the shooter sees it
	EXPECT_NEAR(P.Position.Z, 160 - 0.5 * 980 * 0.04, 0.5); // on the exact parabola
	std::vector<ShotHit> Hits;
	const TargetHandle Handle = AddPerson(R.History);
	for (int I = 0; I < 60 && P.bFlying; ++I)
	{
		R.Now += 1.0 / 30;
		RecordPerson(R.History, Handle, R.Now, {1000, 0, -100});
		R.Judge.Advance(P, R.Now, R.History, R.World, Hits);
	}
	REQUIRE(Hits.size() == 1 && !P.bFlying);
	EXPECT_NEAR(P.Time, 10 - 0.2 + 0.49, 0.02);

	// A wall in the part that is skipped stops it, and nothing behind the wall is hit.
	Range Q(0.2);
	Q.World.Walls = {{200, -500, 500}};
	Q.Stand({300, 0, 0});
	Q.Fire(Q.Aim({300, 0, 160}, 0.2), Bolt);
	EXPECT(Q.Result.Hits.empty() && Q.Result.Flight.bHitWorld && !Q.Result.Flight.bFlying);
	EXPECT_NEAR(Q.Result.Flight.Position.X, 197, 1);

	// Piercing: each body once, however long the projectile is inside it.
	Range S(0.2);
	Bolt.Speed = 1500;
	Bolt.Gravity = 0;
	Bolt.MostTargets = 2;
	S.Stand({100, 0, 0});
	S.Stand({200, 0, 0});
	S.Stand({280, 0, 0});
	S.Fire(S.Aim({300, 0, 130}, 0.2), Bolt);
	EXPECT_EQ(S.Result.Hits.size(), std::size_t(2));
	EXPECT(!S.Result.Flight.bFlying);
}

TEST(FastProjectilesDoNotTunnel)
{
	// 900 m/s is a rifle. They have to hit a hand as well as a chest, wherever a step happens to start.
	for (const double Speed : {5000.0, 90000.0, 300000.0, 1000000.0})
	{
		Weapon Dart;
		Dart.Kind = WeaponKind::Projectile;
		Dart.Speed = Speed;
		Dart.Range = 1e6;
		Dice Random(11);
		int Hits = 0;
		for (int Case = 0; Case < 200; ++Case)
		{
			Range R(0);
			const double Away = Random.Range(500, 3000);
			const ShapeInfo Hand{5, 1, Limb};
			const Segment Line{};
			const TargetHandle Handle = R.History.Add({&Hand, 1});
			R.History.Record(Handle, R.Now - 1, {{Away, Random.Range(-3, 3), 160 + Random.Range(-3, 3)}, {}}, {&Line, 1});
			EXPECT_EQ(R.Fire(R.Aim({1000, 0, 160}, 0), Dart), Verdict::Accepted);
			std::vector<ShotHit> Struck;
			for (int I = 0; I < 40 && R.Result.Flight.bFlying; ++I)
			{
				R.Now += 1.0 / 30;
				R.Judge.Advance(R.Result.Flight, R.Now, R.History, R.World, Struck);
			}
			Hits += int(Struck.size());
		}
		EXPECT_EQ(Hits, 200);
	}
}

TEST(FireRateHoldsUnderAttack)
{
	Weapon Gun;
	Gun.Interval = 0.1;
	Range R(0.05);
	int Accepted = 0;
	for (int I = 0; I < 6000; ++I) // 100 per second for a minute
	{
		Accepted += R.Fire(R.Aim({100, 0, 0}), Gun) == Verdict::Accepted;
		R.Now += 0.01;
	}
	EXPECT(Accepted >= 600 && Accepted <= 610);
	EXPECT(R.By.Report.Flags() & ShooterReport::ManyRefused);
	// A slow weapon cannot be fired twice in a row, even after a long pause.
	Gun.Interval = 1.5;
	R.Now += 60;
	EXPECT_EQ(R.Fire(R.Aim({100, 0, 0}), Gun), Verdict::Accepted);
	EXPECT_EQ(R.Fire(R.Aim({100, 0, 0}), Gun), Verdict::TooFast);
	// Changing weapon does not reset the wait.
	Gun.Interval = 0.1;
	EXPECT_EQ(R.Fire(R.Aim({100, 0, 0}), Gun), Verdict::TooFast);
}

TEST(ReplaysAndAmmunition)
{
	Range R;
	R.By.SetAmmo(0, 3);
	std::vector<ShotRequest> Sent;
	for (int I = 0; I < 5; ++I)
	{
		Sent.push_back(R.Aim({100, 0, 0}));
		EXPECT_EQ(R.Fire(Sent.back()), I < 3 ? Verdict::Accepted : Verdict::NoAmmo);
		R.Now += 0.2;
	}
	R.By.SetAmmo(0, 100);
	for (int Round = 0; Round < 3; ++Round)
	{
		for (const ShotRequest& Old : Sent) { EXPECT_EQ(R.Fire(Old), Verdict::Replayed); R.Now += 0.2; }
	}
	EXPECT_EQ(R.By.GetAmmo(0), 100);
	// Reordered packets are not replays.
	const ShotRequest First = R.Aim({100, 0, 0}), Second = R.Aim({100, 0, 0}), Third = R.Aim({100, 0, 0});
	for (const ShotRequest& Each : {Third, First, Second}) { EXPECT_EQ(R.Fire(Each), Verdict::Accepted); R.Now += 0.2; }
	EXPECT_EQ(R.Fire(First), Verdict::Replayed);
	R.Sequence += 1000;
	EXPECT_EQ(R.Fire(R.Aim({100, 0, 0})), Verdict::Accepted);
	EXPECT_EQ(R.Fire(Third), Verdict::Replayed); // too old to tell
	// A forged number cannot use up the honest ones.
	ShotRequest Forged = R.Aim({100, 0, 0});
	Forged.Sequence = 0xFFFFFFFF;
	R.Now += 0.2;
	EXPECT_EQ(R.Fire(Forged), Verdict::Replayed);
	EXPECT_EQ(R.Fire(R.Aim({100, 0, 0})), Verdict::Accepted);
	EXPECT_EQ(R.By.GetAmmo(1), -1);
	R.By.bMayFire = false;
	EXPECT_EQ(R.Fire(R.Aim({100, 0, 0})), Verdict::NotAllowed);
	R.By.SetAmmo(255, 0);
	EXPECT_EQ(R.By.GetAmmo(255), 0);
}

TEST(OriginMustBeWhereTheShooterWas)
{
	Range R;
	const auto Try = [&](const Vec3& Origin)
	{
		ShotRequest Request = R.Aim({1000, 0, 120});
		Request.Origin = Origin;
		// The shooter runs along Y at 600 cm/s.
		for (double T = -0.6; T <= 1e-9; T += 0.02) { R.By.RecordOrigin(R.Now + T, Eye + Vec3{0, 600 * T, 0}); }
		const Verdict V = R.Judge.Judge(R.By, {}, Request, R.Now, R.History, R.World, R.Result);
		R.Now += 1;
		return V;
	};
	EXPECT_EQ(Try(Eye), Verdict::Accepted);
	EXPECT_EQ(Try(Eye + Vec3{0, 70, 0}), Verdict::Accepted);    // its movement has not arrived yet
	EXPECT_EQ(Try(Eye + Vec3{0, -140, 0}), Verdict::Accepted);  // its movement arrived first
	EXPECT_EQ(Try(Eye + Vec3{0, 100, 0}), Verdict::OriginTooFar);
	EXPECT_EQ(Try(Eye + Vec3{0, -300, 0}), Verdict::OriginTooFar);
	EXPECT_EQ(Try(Eye + Vec3{5000, 0, 0}), Verdict::OriginTooFar);
	R.World.Walls = {{40, -500, 500}};
	EXPECT_EQ(Try(Eye + Vec3{60, 0, 0}), Verdict::OriginBlocked); // through a wall
	EXPECT_EQ(Try(Eye + Vec3{30, 0, 0}), Verdict::Accepted);

	Shooter Nowhere(1); // no known place yet
	ShotRequest Request = R.Aim({100, 0, 0});
	EXPECT_EQ(R.Judge.Judge(Nowhere, {}, Request, R.Now, R.History, R.World, R.Result), Verdict::OriginTooFar);
}

TEST(NobodyCanClaimAnArbitraryPast)
{
	const Rules Defaults;
	for (const double RoundTrip : {0.03, 0.12})
	{
		// An attacker that always asks for the oldest, the newest or a random moment.
		for (int Attack = 0; Attack < 3; ++Attack)
		{
			Dice Random(8);
			Range R(RoundTrip);
			const TargetHandle Handle = AddPerson(R.History);
			double Beyond = 0;
			constexpr double Seconds = 30;
			for (double T = 0; T < Seconds; T += 0.1)
			{
				R.Now += 0.1;
				RecordPerson(R.History, Handle, R.Now, {1000, 0, 0});
				const double Ages[] = {100, -100, Random.Range(0, 0.5)};
				ShotRequest Request = R.Aim({1000, 0, 120}, Ages[Attack]);
				EXPECT_EQ(R.Fire(Request), Verdict::Accepted);
				const double Age = R.Now - R.Result.Time;
				EXPECT(Age >= RoundTrip - Defaults.JitterTolerance - 1e-9 && Age <= Defaults.MostRewind + 1e-9);
				Beyond += std::max(Age - RoundTrip - Defaults.JitterTolerance, 0.0);
			}
			// Lateness is a small reserve, not a licence.
			EXPECT(Beyond <= Defaults.MostRewind + Seconds * Defaults.LateRefill + 1e-6);
			EXPECT(R.By.Report.Flags() & ShooterReport::ShiftsTime);
		}
	}

	// Without an answer to any stamp there is no evidence of delay, so almost no compensation.
	Range R(0);
	R.By = Shooter(1);
	R.By.RecordOrigin(R.Now, Eye);
	for (int I = 0; I < 20; ++I) { R.Now += 0.1; R.Fire(R.Aim({1000, 0, 120}, 0.5)); }
	EXPECT(R.Now - R.Result.Time < 0.06);

	// Holding back every answer buys no more than the limit.
	Range Slow(3);
	Slow.Fire(Slow.Aim({1000, 0, 120}, 3));
	EXPECT_NEAR(Slow.Now - Slow.Result.Time, Defaults.MostRewind, 1e-9);
}

TEST(ShotsBeforeTheClockIsKnown)
{
	// The first stamp takes a moment to arrive. Until then the client cannot say what it sees, and the
	// round trip is the best estimate, not the oldest moment allowed.
	Range R(0.1);
	ShotRequest Request = R.Aim({1000, 0, 120});
	Request.ViewTime = 0;
	EXPECT_EQ(R.Fire(Request), Verdict::Accepted);
	EXPECT_NEAR(R.Now - R.Result.Time, 0.1, 1e-9);
}

TEST(AnotherWorldOrPlayerStartsAfresh)
{
	// The shooter lives on while the world and its clock are replaced: from far ahead, then from behind.
	for (const double Later : {0.5, 5000.0})
	{
		Range R(0.3);
		Weapon Slow;
		Slow.Interval = 2;
		R.By.SetAmmo(0, 5);
		EXPECT_EQ(R.Fire(R.Aim({1000, 0, 120}, 0.3), Slow), Verdict::Accepted);
		R.By.Restart();
		R.Now = Later;
		EXPECT_EQ(R.Fire(R.Aim({1000, 0, 120}, 0), Slow), Verdict::Accepted);
		EXPECT_NEAR(R.Result.Time, Later, 1e-9);     // nothing is known about the new connection
		EXPECT_EQ(R.By.GetAmmo(0), 3);               // what belongs to the weapon stays
		EXPECT_EQ(R.By.LastSequence(), R.Sequence);
		// Nor may it shoot from where it stood in the other world.
		R.By.Restart();
		R.By.RecordOrigin(Later, {5000, 0, 160});
		EXPECT_EQ(R.Judge.Judge(R.By, Slow, R.Aim({1000, 0, 120}, 0), Later, R.History, R.World, R.Result), Verdict::OriginTooFar);
	}
}

TEST(OvershootIsForRemoteShootersOnly)
{
	// The target turned 0.1 s before the moment on screen. A remote client may still draw it running on.
	for (const bool bLocal : {false, true})
	{
		Range R(0);
		R.By.bLocal = bLocal;
		const double Turn = R.Now - 0.1;
		const TargetHandle Handle = R.Walk([&](double T) { return Vec3{800, T < Turn ? 500 * (T - Turn) : 0, 0}; });
		const Vec3 Drawn{800, 40, 0};
		ShotRequest Request = R.Aim(Drawn + Vec3{0, 0, 120}, 0);
		Request.Seen = {Handle, 0, 1, Drawn};
		R.Fire(Request);
		EXPECT_EQ(R.Result.Hits.size(), std::size_t(!bLocal));
	}
}

TEST(LivingOffTheReserveIsReported)
{
	// A patient cheater fires slowly enough that the reserve for late packets covers every claim.
	Range R(0.05);
	for (int I = 0; I < 60; ++I)
	{
		R.Now += 3;
		R.Fire(R.Aim({1000, 0, 120}, 0.45));
	}
	EXPECT(R.By.Report.Flags() & ShooterReport::ShiftsTime);
}

TEST(TimeOnTheScreenOnlyMovesForward)
{
	// Alternating between two moments would let a cheater shoot at whichever suits.
	Range R(0.2);
	Weapon Fast;
	Fast.Interval = 0.03;
	double Last = 0;
	for (int I = 0; I < 50; ++I)
	{
		EXPECT_EQ(R.Fire(R.Aim({100, 0, 0}, I % 2 ? 0.24 : 0.18), Fast), Verdict::Accepted);
		EXPECT(R.Result.Time >= Last);
		Last = R.Result.Time;
		R.Now += 0.03;
	}
}

TEST(ClaimsHelpOnlyWithinTheirTolerance)
{
	const Rules Defaults;
	Dice Random(9);
	int Helped = 0;
	for (int Case = 0; Case < 2000; ++Case)
	{
		Range R(0.1);
		const double Speed = Random.Range(-600, 600);
		const auto Path = [&](double T) { return Vec3{800, Speed * (T - R.Now), 0}; };
		const TargetHandle Handle = R.Walk(Path);
		ShotRequest Request = R.Aim(Vec3{800, Random.Range(-150, 150), Random.Range(20, 220)}, 0.1);
		Request.Seen = {Handle, 0, 0xFFFFFFFF, Random.Chance(0.5) ? Path(R.Now - Random.Range(0, 0.5)) : Random.InBox(1e4)};
		R.Fire(Request);
		EXPECT(std::fabs(R.Now - 0.1 - R.Result.Time) <= Defaults.SeenWindow + 1e-9);
		if (R.Result.Hits.empty()) { continue; }
		// Whatever was claimed, the ray passed this close to that shape at the judged moment.
		std::vector<Capsule> Shapes;
		REQUIRE(R.History.ShapesAt(Handle, R.Result.Time, Shapes));
		const Capsule Shape = Shapes[R.Result.Hits[0].Shape];
		double Enter = 0, Exit = 0;
		EXPECT(IntersectCapsule(Eye, Request.Direction, 5000, {Shape.Line, Shape.Radius + Defaults.ClaimTolerance + 1e-6}, Enter, Exit));
		Helped += !IntersectCapsule(Eye, Request.Direction, 5000, Shape, Enter, Exit);
	}
	EXPECT(Helped > 20);

	// A stale or invented target changes nothing.
	Range R;
	R.Stand({500, 0, 0});
	ShotRequest Request = R.Aim({500, 60, 120});
	Request.Seen = {{0, 99}, 0, 1, {500, 0, 0}};
	R.Fire(Request);
	EXPECT(R.Result.Hits.empty());
}

TEST(GarbageRequestsAreHarmless)
{
	Dice Random(10);
	Range R;
	const TargetHandle Handle = R.Stand({500, 0, 0});
	const double Nasty[] = {std::nan(""), std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
		1e308, -1e308, 1e-320, 0, -1, 1e15, 9007199254740993.0};
	const auto Pick = [&](double Normal) { return Random.Chance(0.9) ? Normal : Nasty[std::size_t(Random.Range(0, 10))]; };
	int Accepted = 0;
	for (int Case = 0; Case < 20000; ++Case)
	{
		ShotRequest Request;
		Request.Sequence = Random.Chance(0.9) ? ++R.Sequence : std::uint32_t(Random.Bits() % (R.Sequence + 10));
		Request.WeaponIndex = std::uint8_t(Random.Bits());
		Request.Origin = {Pick(0), Pick(0), Pick(160)};
		Request.Direction = {Pick(1), Pick(0), Pick(0)};
		Request.ViewTime = Pick(R.Now - 0.1);
		Request.Seen = {Random.Chance(0.5) ? Handle : TargetHandle{std::uint32_t(Random.Bits() % 5), std::uint32_t(Random.Bits() % 3)},
			std::uint8_t(Random.Bits()), std::uint32_t(Random.Bits()), {Pick(500), Pick(0), Pick(0)}};
		Weapon W;
		W.Kind = WeaponKind(Random.Bits() % 3);
		W.Interval = Random.Chance(0.5) ? 0.05 : std::nan("");
		W.Range = Pick(1000);
		W.Radius = Pick(2);
		W.Pellets = Random.Chance(0.5) ? 3 : std::int32_t(Random.Bits());
		W.MostTargets = Random.Chance(0.5) ? 2 : std::int32_t(Random.Bits());
		W.SpreadDegrees = Pick(2);
		W.ArcDegrees = Pick(60);
		W.SwingSeconds = Pick(0.1);
		W.Speed = Pick(3000);
		W.Gravity = Pick(980);
		const Verdict V = R.Fire(Request, W);
		Accepted += V == Verdict::Accepted;
		EXPECT(R.Result.Time <= R.Now && R.Result.Time >= R.Now - 0.5 - 1e-9);
		for (const ShotHit& H : R.Result.Hits)
		{
			EXPECT(H.Target == Handle && IsUsable(H.Point) && IsUsable(H.Normal) && std::isfinite(H.Scale) && H.Shape < 15);
		}
		if (R.Result.Flight.bFlying)
		{
			std::vector<ShotHit> Hits;
			R.Judge.Advance(R.Result.Flight, R.Now + 0.1, R.History, R.World, Hits);
			EXPECT(IsUsable(R.Result.Flight.Position));
		}
		R.Now += Random.Range(0, 0.1);
	}
	EXPECT(Accepted > 1000);
	EXPECT_EQ(R.Judge.Judge(R.By, {}, R.Aim({1, 0, 0}), std::nan(""), R.History, R.World, R.Result), Verdict::Malformed);
}

TEST(ReportsNeedEvidence)
{
	ShooterReport Lucky;
	Lucky.Verdicts[0] = Lucky.Hits = Lucky.WeakSpotHits = 12; // a dozen perfect shots prove nothing
	EXPECT_EQ(Lucky.Flags(), 0u);
	ShooterReport Bot;
	Bot.Verdicts[0] = Bot.Hits = Bot.WeakSpotHits = 1500;
	EXPECT_EQ(Bot.Flags(), std::uint32_t(ShooterReport::NeverMisses | ShooterReport::OnlyWeakSpots));
	EXPECT_EQ(ShooterReport().Flags(), 0u);
	Bot.Verdicts[0] = 5000;
	Bot.Forget();
	EXPECT_EQ(Bot.Shots(), 2500.0);
}

TEST(PredictorKeepsTheExactRate)
{
	Weapon Gun;
	Gun.Interval = 0.07;
	ShotPredictor Client;
	std::uint32_t Number = 0;
	int Fired = 0;
	for (int Frame = 0; Frame < 6000; ++Frame) { Fired += Client.TryFire(Frame / 100.0, Gun, Number); }
	EXPECT_NEAR(Fired, 60 / 0.07, 1.5);
	EXPECT_EQ(Number, std::uint32_t(Fired));
	EXPECT(!Client.TryFire(std::nan(""), Gun, Number));
	// Refused shots do not count for the spread: 10 judged, 7 accepted.
	Client.OnServerState(10, 7);
	EXPECT_EQ(Client.SpreadIndex(11), 7u);
	EXPECT_EQ(Client.SpreadIndex(13), 9u);
	Client.OnServerState(9, 6); // old news
	EXPECT_EQ(Client.SpreadIndex(11), 7u);

	// A client that takes over a shooter continues its numbering, or every shot would be a replay.
	ShotPredictor Successor;
	Successor.OnServerState(500, 400);
	EXPECT(Successor.TryFire(1, Gun, Number));
	EXPECT_EQ(Number, 501u);
	EXPECT_EQ(Successor.SpreadIndex(Number), 400u);
}
