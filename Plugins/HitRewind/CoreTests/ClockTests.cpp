#include "TestKit.h"

using namespace kit;

namespace
{
struct Link
{
	double Down = 0.02, Up = 0.02; // seconds one way
	double Jitter = 0;             // mean extra delay
	double Loss = 0;
	double SpikeChance = 0;        // of an extra 0.1 to 0.6 s
};

struct ClockError
{
	double Worst = 0;    // of NewestSeen, once settled
	double WorstTrip = 0;
	bool bMonotonic = true;
	double WorstRate = 0; // how unevenly the view advances
};

/** Exchanges stamps like the plugin does and compares with the truth only the test knows. */
ClockError RunClock(std::uint64_t Seed, const Link& L, double DriftPpm, double Seconds = 60, double SettleAfter = 4)
{
	Dice Random(Seed);
	ClientClock Client;
	LatencyMeter Server;
	const double Offset = Random.Range(-1e5, 1e5);
	const auto Local = [&](double T) { return T * (1 + DriftPpm * 1e-6) + Offset; };
	const auto Delay = [&](double Base)
	{
		return Base + Random.Exponential(L.Jitter + 1e-9) + (Random.Chance(L.SpikeChance) ? Random.Range(0.1, 0.6) : 0);
	};
	struct Message { double At; double Stamp; std::uint8_t Id; };
	std::vector<Message> ToClient, ToServer;
	ClockError Error;
	double Previous = -1e18;
	double NextStamp = 0;
	const double Frame = 1.0 / 120;
	for (double T = 0; T < Seconds; T += Frame)
	{
		if (T >= NextStamp)
		{
			NextStamp += 0.25;
			const std::uint8_t Id = Server.Stamp(T);
			if (!Random.Chance(L.Loss)) { ToClient.push_back({T + Delay(L.Down), T, Id}); }
		}
		std::erase_if(ToServer, [&](const Message& M) { if (M.At <= T) { Server.Echo(M.Id, T); } return M.At <= T; });
		std::erase_if(ToClient, [&](const Message& M)
		{
			if (M.At > T) { return false; }
			EXPECT(Client.AddStamp(M.Stamp, Local(T)));
			if (!Random.Chance(L.Loss)) { ToServer.push_back({T + Delay(L.Up), 0, M.Id}); }
			return true;
		});
		if (!Client.IsReady()) { continue; }
		const double Seen = Client.NewestSeen(Local(T));
		Error.bMonotonic &= Seen >= Previous;
		if (T > SettleAfter)
		{
			Error.Worst = std::max(Error.Worst, std::fabs(Seen - (T - L.Down)));
			Error.WorstTrip = std::max(Error.WorstTrip, std::fabs(Server.RoundTrip(T) - (L.Down + L.Up)));
			Error.WorstRate = std::max(Error.WorstRate, std::fabs((Seen - Previous) / Frame - 1));
		}
		Previous = Seen;
	}
	return Error;
}
}

TEST(ClockFindsWhatIsOnScreen)
{
	double Worst = 0;
	for (std::uint64_t Seed = 1; Seed <= 20; ++Seed)
	{
		for (const double Half : {0.01, 0.03, 0.06, 0.125})
		{
			// Jitter a quarter of the delay, 5 % loss, clocks that drift apart by up to 300 ppm.
			const ClockError E = RunClock(Seed, {Half, Half, Half / 4, 0.05, 0.02}, Seed % 2 ? 300 : -300);
			EXPECT(E.bMonotonic);
			EXPECT(E.Worst < 0.012); // 8.3 ms of it is waiting for the next frame
			EXPECT(E.WorstTrip < 0.02 + Half / 2);
			EXPECT(E.WorstRate < 0.06); // corrections are too small to see
			Worst = std::max(Worst, E.Worst);
		}
	}
	std::printf("clock: worst error over 80 connections %.1f ms\n", Worst * 1000);
}

TEST(ClockIsNotFooledByUnequalRoutes)
{
	// Half the round trip would be wrong by 80 ms here.
	const ClockError E = RunClock(7, {0.02, 0.18, 0.004, 0, 0}, 50);
	EXPECT(E.Worst < 0.012);
}

TEST(ClockIgnoresSpikes)
{
	const ClockError E = RunClock(8, {0.03, 0.03, 0.002, 0, 0.3}, 0);
	EXPECT(E.Worst < 0.012);
	EXPECT(E.WorstTrip < 0.015);
}

TEST(ClockFollowsALastingChange)
{
	ClientClock Clock;
	for (double T = 0; T < 18; T += 0.25)
	{
		const double Down = T < 10 ? 0.02 : 0.14;
		Clock.AddStamp(T, T + Down);
		for (double F = 0; F < 0.25; F += 0.01) { Clock.NewestSeen(T + Down + F); }
	}
	EXPECT_NEAR(Clock.NewestSeen(18.2), 18.2 - 0.14, 0.005);
}

TEST(ClockFollowsAnotherWorld)
{
	// After travelling the server counts from somewhere else, earlier or later.
	for (const double Start : {0.0, 5000.0})
	{
		ClientClock Clock;
		for (double T = 0; T < 10; T += 0.25) { Clock.AddStamp(1000 + T, T + 0.02); Clock.NewestSeen(T + 0.02); }
		for (double T = 0; T <= 0.5; T += 0.25) { Clock.AddStamp(Start + T, 40 + T + 0.02); Clock.NewestSeen(40 + T + 0.02); }
		EXPECT_NEAR(Clock.NewestSeen(40.52), Start + 0.5, 0.005);
	}
}

TEST(ClocksRefuseNonsense)
{
	ClientClock Clock;
	const double Nan = std::nan("");
	EXPECT(!Clock.AddStamp(Nan, 1) && !Clock.AddStamp(1, Nan));
	EXPECT(!Clock.IsReady());
	EXPECT_EQ(Clock.NewestSeen(5), 0.0);
	EXPECT(Clock.AddStamp(1, 5));
	EXPECT(std::isfinite(Clock.NewestSeen(Nan)));
	EXPECT_EQ(Clock.NewestSeen(7), 3.0);
	EXPECT_EQ(Clock.NewestSeen(6), 3.0); // never back, whatever it is asked

	LatencyMeter Meter;
	EXPECT_EQ(Meter.RoundTrip(0), 0.0);
	EXPECT(!Meter.Echo(0, 1)); // never sent
	const std::uint8_t Id = Meter.Stamp(1);
	EXPECT(!Meter.Echo(std::uint8_t(Id + 32), 1.1)); // same slot, other number
	EXPECT(!Meter.Echo(Id, 0.5) && !Meter.Echo(Id, Nan));
	EXPECT(Meter.Echo(Id, 1.1));
	EXPECT(!Meter.Echo(Id, 1.2)); // once only
	EXPECT_NEAR(Meter.RoundTrip(1.2), 0.1, 1e-9);
	const std::uint8_t Old = Meter.Stamp(2);
	for (int I = 0; I < 300; ++I) { Meter.Stamp(3); }
	EXPECT(!Meter.Echo(Old, 3));
}
