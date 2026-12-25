#include "NetSim.h"

using namespace kit;

namespace
{
Agreement RunSeeds(const char* Name, const Condition& Net, const Weapon& Gun = {}, Rules R = {}, double Seconds = 40)
{
	R.InterpolationDelay = Net.Interpolation;
	Agreement Sum;
	for (std::uint64_t Seed = 1; Seed <= 3; ++Seed)
	{
		NetSim Sim(Seed, Net, Gun, R);
		const Agreement One = Sim.Run(Seconds);
		for (int Agreement::* Count : {&Agreement::Shots, &Agreement::Seen, &Agreement::Confirmed, &Agreement::SameZone,
				 &Agreement::Unseen, &Agreement::Refused, &Agreement::Uncompensated})
		{
			Sum.*Count += One.*Count;
		}
		Sum.RewindSum += One.RewindSum;
		EXPECT_EQ(Sim.Report().Flags(), 0u); // an honest player never looks like a cheater
	}
	std::printf("%-26s %3.0f ms: %4d hits seen, confirmed %5.1f %%, same zone %5.1f %%, given unseen %3.1f %%, refused %3.1f %%, rewound %3.0f ms",
		Name, Net.RoundTrip * 1000, Sum.Seen, Sum.Fairness() * 100, 100.0 * Sum.SameZone / Sum.Seen,
		100.0 * Sum.Unseen / Sum.Shots, 100.0 * Sum.Refused / Sum.Shots, 1000 * Sum.RewindSum / Sum.Shots);
	std::printf(Gun.Kind == WeaponKind::Bullet ? ", without rewind %4.1f %%\n" : "\n", Sum.Baseline() * 100);
	EXPECT(Sum.Seen > 100);
	EXPECT(Sum.Refused <= Sum.Shots * std::max(0.01, Net.Loss / 2));
	return Sum;
}

double ZoneRate(const Agreement& A) { return double(A.SameZone) / A.Seen; }
double UnseenRate(const Agreement& A) { return double(A.Unseen) / A.Shots; }
}

TEST(BulletsAgreeWithTheScreen)
{
	for (const double RoundTrip : {0.02, 0.06, 0.12, 0.25})
	{
		Condition Net;
		Net.RoundTrip = RoundTrip;
		const Agreement A = RunSeeds("bullets", Net);
		EXPECT(A.Fairness() > (RoundTrip < 0.2 ? 0.99 : 0.96));
		EXPECT(ZoneRate(A) > (RoundTrip < 0.2 ? 0.99 : 0.955));
		EXPECT(UnseenRate(A) < 0.015);
		EXPECT(A.Baseline() < 0.6);
	}
	// The estimate of the moment alone, without the shooter saying what it saw.
	Condition Net;
	Net.RoundTrip = 0.12;
	Net.bClaims = false;
	EXPECT(RunSeeds("bullets, no claims", Net).Fairness() > 0.985);
}

TEST(ClientsThatDrawDifferentlyAgreeToo)
{
	// Unreal's own movement smoothing: no interpolation buffer, and animations out of step.
	Condition Net;
	Net.RoundTrip = 0.12;
	Net.Interpolation = 0;
	Net.LimbPhase = 1;
	Net.bClaims = false;
	const Agreement Strict = RunSeeds("extrapolated, no claims", Net);
	Net.bClaims = true;
	const Agreement A = RunSeeds("extrapolated", Net);
	EXPECT(A.Fairness() > 0.98);
	EXPECT(ZoneRate(A) > 0.975);
	EXPECT(UnseenRate(A) < 0.05);
	EXPECT(A.Fairness() > Strict.Fairness() + 0.01);
}

TEST(TerribleConnectionsStayPlayable)
{
	Condition Net;
	Net.RoundTrip = 0.15;
	Net.Loss = 0.1;
	Net.Jitter = 0.5;
	Net.SpikeChance = 0.01;
	Net.Interpolation = 0.1;
	Net.DriftPpm = -500;
	EXPECT(RunSeeds("10 % loss, 38 ms jitter", Net).Fairness() > 0.9);
}

TEST(ProjectilesAgreeWithTheScreen)
{
	Weapon Bolt;
	Bolt.Kind = WeaponKind::Projectile;
	Bolt.Speed = 3000;
	Bolt.Interval = 0.2;
	Bolt.Radius = 4;
	Bolt.Range = 6000;
	Bolt.Gravity = 300;
	for (const double RoundTrip : {0.06, 0.25})
	{
		Condition Net;
		Net.RoundTrip = RoundTrip;
		const Agreement A = RunSeeds("projectiles", Net, Bolt);
		EXPECT(A.Fairness() > (RoundTrip < 0.2 ? 0.99 : 0.94));
		EXPECT(UnseenRate(A) < 0.02);
		Rules Off;
		Off.MostCatchUp = 0;
		EXPECT(RunSeeds("  without catching up", Net, Bolt, Off).Fairness() < A.Fairness() - 0.3);
	}
}

TEST(MeleeAgreesWithTheScreen)
{
	Weapon Blade;
	Blade.Kind = WeaponKind::Melee;
	Blade.Range = 1800; // the runners keep their distance
	Blade.Radius = 3;
	Blade.ArcDegrees = 40;
	Blade.Interval = 0.25;
	Blade.SwingSeconds = 0.2;
	for (const double RoundTrip : {0.06, 0.25})
	{
		Condition Net;
		Net.RoundTrip = RoundTrip;
		const Agreement A = RunSeeds("melee", Net, Blade);
		EXPECT(A.Fairness() > (RoundTrip < 0.2 ? 0.985 : 0.95));
		EXPECT(UnseenRate(A) < 0.03);
	}
}

TEST(SameSeedSameResult)
{
	const auto Run = [] { return NetSim(5, {}, {}, {}).Run(15); };
	const Agreement A = Run();
	const Agreement B = Run();
	EXPECT(A.Shots == B.Shots && A.Seen == B.Seen && A.Confirmed == B.Confirmed && A.RewindSum == B.RewindSum);
}
