#include "NetSim.h"

using namespace kit;

namespace
{
/** The plugin's default for Unreal's own movement, see UHitRewindSettings. */
constexpr double DefaultDelay = 0.02;

struct Outcome : Agreement
{
	double Correction = 0;

	double ZoneRate() const { return double(SameZone) / Seen; }
	double UnseenRate() const { return double(Unseen) / Shots; }
};

Outcome RunSeeds(const char* Name, const Condition& Net, const Weapon& Gun = {}, Rules R = {}, double Delay = DefaultDelay)
{
	constexpr int Seeds = 4;
	R.InterpolationDelay = Delay;
	Outcome Sum;
	for (std::uint64_t Seed = 1; Seed <= Seeds; ++Seed)
	{
		NetSim Sim(Seed, Net, Gun, R);
		const Agreement One = Sim.Run(40);
		for (int Agreement::* Count : {&Agreement::Shots, &Agreement::Seen, &Agreement::Confirmed, &Agreement::SameZone,
				 &Agreement::Unseen, &Agreement::Refused, &Agreement::Uncompensated})
		{
			Sum.*Count += One.*Count;
		}
		Sum.RewindSum += One.RewindSum;
		Sum.Correction += Sim.Report().AverageCorrection() / Seeds;
		EXPECT_EQ(Sim.Report().Flags(), 0u); // an honest player never looks like a cheater
	}
	std::printf("%-32s %3.0f ms: %4d hits seen, confirmed %5.1f %%, same zone %5.1f %%, given unseen %3.1f %%, refused %3.1f %%, rewound %3.0f ms, correction %3.0f ms",
		Name, Net.RoundTrip * 1000, Sum.Seen, Sum.Fairness() * 100, Sum.ZoneRate() * 100, Sum.UnseenRate() * 100,
		100.0 * Sum.Refused / Sum.Shots, 1000 * Sum.RewindSum / Sum.Shots, Sum.Correction * 1000);
	std::printf(Gun.Kind == WeaponKind::Bullet ? ", without rewind %4.1f %%\n" : "\n", Sum.Baseline() * 100);
	EXPECT(Sum.Seen > 100);
	EXPECT(Sum.Refused <= Sum.Shots * std::max(0.01, Net.Loss / 2));
	return Sum;
}
}

TEST(BulletsAgreeWithTheScreen)
{
	for (const double RoundTrip : {0.02, 0.06, 0.12, 0.25})
	{
		Condition Net;
		Net.RoundTrip = RoundTrip;
		const Outcome A = RunSeeds("bullets", Net);
		EXPECT(A.Fairness() > 0.97);
		EXPECT(A.ZoneRate() > 0.965);
		EXPECT(A.UnseenRate() < 0.07);
		EXPECT(RoundTrip < 0.1 || A.Baseline() < 0.5);
		EXPECT(std::fabs(A.Correction) < 0.02);
	}
	// The estimate of the moment alone cannot know how each target was smoothed.
	Condition Net;
	Net.RoundTrip = 0.12;
	Net.bClaims = false;
	const Outcome Blind = RunSeeds("bullets, no claims", Net);
	EXPECT(Blind.Fairness() > 0.8 && Blind.Fairness() < 0.95);
}

TEST(HordesWithFewUpdatesStayFair)
{
	// 300 targets do not fit into the bandwidth: each is sent six times a second, so clients overshoot.
	for (const double RoundTrip : {0.06, 0.25})
	{
		Condition Net;
		Net.RoundTrip = RoundTrip;
		Net.UpdateRate = 6;
		Net.TopSpeed = 650;
		const Outcome A = RunSeeds("fast horde, 6 updates per s", Net);
		EXPECT(A.Fairness() > (RoundTrip < 0.2 ? 0.96 : 0.93));
		Rules Strict;
		Strict.MostOvershoot = 0;
		EXPECT(RunSeeds("  if overshoot is not believed", Net, {}, Strict).Fairness() < A.Fairness() - 0.03);
	}
}

TEST(SnapshotBuffersNeedTheirDelaySet)
{
	Condition Net;
	Net.RoundTrip = 0.12;
	Net.Client = Drawing::Buffer;
	Net.Interpolation = 0.1;
	const Outcome Right = RunSeeds("buffer of 100 ms", Net, {}, {}, 0.1);
	EXPECT(Right.Fairness() > 0.98);
	EXPECT(std::fabs(Right.Correction) < 0.03);
	// The report says so when the setting was forgotten.
	const Outcome Wrong = RunSeeds("  setting left at its default", Net);
	EXPECT(Wrong.Fairness() < Right.Fairness() - 0.05);
	EXPECT(Wrong.Correction < -0.03);
}

TEST(TerribleConnectionsStayPlayable)
{
	Condition Net;
	Net.RoundTrip = 0.15;
	Net.Loss = 0.1;
	Net.Jitter = 0.5;
	Net.SpikeChance = 0.01;
	Net.DriftPpm = -500;
	EXPECT(RunSeeds("10 % loss, 38 ms jitter", Net).Fairness() > 0.9);
}

TEST(ProjectilesAgreeWithTheScreen)
{
	// Less than bullets: while it flies, the screen and the server each show it another present.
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
		const Outcome A = RunSeeds("projectiles", Net, Bolt);
		EXPECT(A.Fairness() > (RoundTrip < 0.2 ? 0.85 : 0.8));
		EXPECT(A.UnseenRate() < 0.05);
		Rules Off;
		Off.MostCatchUp = 0;
		EXPECT(RunSeeds("  without catching up", Net, Bolt, Off).Fairness() < A.Fairness() - (RoundTrip < 0.2 ? 0.1 : 0.3));
	}
}

TEST(MeleeAgreesWithTheScreen)
{
	Weapon Blade;
	Blade.Kind = WeaponKind::Melee;
	Blade.Range = 200;
	Blade.Radius = 5;
	Blade.Interval = 0.5;
	for (const double RoundTrip : {0.06, 0.25})
	{
		Condition Net;
		Net.RoundTrip = RoundTrip;
		Net.Near = 80;
		Net.Far = 260;
		Net.Side = 200;
		Net.TopSpeed = 300;
		const Outcome A = RunSeeds("melee", Net, Blade);
		EXPECT(A.Fairness() > 0.9);
		EXPECT(A.UnseenRate() < 0.1);
	}
}

TEST(SameSeedSameResult)
{
	const auto Run = [] { return NetSim(5, {}, {}, {}).Run(15); };
	const Agreement A = Run();
	const Agreement B = Run();
	EXPECT(A.Shots == B.Shots && A.Seen == B.Seen && A.Confirmed == B.Confirmed && A.RewindSum == B.RewindSum);
}
