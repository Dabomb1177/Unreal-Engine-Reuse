#pragma once

#include "TestKit.h"

#include <deque>
#include <functional>
#include <map>

namespace kit
{
struct Condition
{
	double RoundTrip = 0.06;
	double Jitter = 0.2; // mean extra delay as a part of the one-way delay
	double Loss = 0.02;
	double SpikeChance = 0.002;
	double DriftPpm = 200;
	double Interpolation = 0.06; // of the client; 0 = draws the newest state moved on by its velocity
	bool bClaims = true;         // the client says what it saw being hit
	double LimbPhase = 0;        // the client's animation is this far out of step
};

/** What the shooter's own screen showed against what the server decided, for every shot. */
struct Agreement
{
	int Shots = 0;
	int Seen = 0;       // the shooter saw a hit
	int Confirmed = 0;  // and the server gave it, on the same target
	int SameZone = 0;
	int Unseen = 0;     // the server gave a hit the shooter did not see
	int Refused = 0;
	int Uncompensated = 0; // hits seen that a server without rewinding would have given
	double RewindSum = 0;

	double Fairness() const { return double(Confirmed) / Seen; }
	double Baseline() const { return double(Uncompensated) / Seen; }
};

/**
 * One server, one shooter and moving targets, joined by a bad network. The client uses the plugin's
 * clock, predictor and hit tests, the server its latency meter, history and judge.
 *
 * As in Unreal, both sides read messages before they advance their time for the frame.
 */
class NetSim
{
public:
	NetSim(std::uint64_t Seed, const Condition& InNet, const Weapon& InWeapon, const Rules& InRules, int Targets = 5)
		: Random(Seed), Net(InNet), Gun(InWeapon), Judge(InRules), Server(Key), LocalOffset(Random.Range(-1e4, 1e4))
	{
		Predictor.SpreadKey = Key;
		for (int I = 0; I < Targets; ++I)
		{
			Runner R;
			R.Feet = {Random.Range(700, 2500), Random.Range(-1200, 1200), 0};
			R.Handle = AddPerson(History);
			R.Shown = AddPerson(Screen);
			Runners.push_back(R);
		}
	}

	Agreement Run(double Seconds)
	{
		double NextTick = 0, NextFrame = 0.003;
		while (std::min(NextTick, NextFrame) < Seconds)
		{
			if (NextTick <= NextFrame)
			{
				ServerTick(NextTick);
				NextTick += 1.0 / 60;
			}
			else
			{
				ClientFrame(NextFrame, NextFrame < Seconds - 1.5);
				NextFrame += Random.Range(0.007, 0.012);
			}
		}
		for (const auto& [Number, Shot] : Shots)
		{
			++Result.Shots;
			Result.Refused += Shot.bRefused;
			Result.Seen += Shot.Seen.IsSet();
			Result.Confirmed += Shot.Seen.IsSet() && Shot.Given == Shot.Seen;
			Result.SameZone += Shot.Seen.IsSet() && Shot.Given == Shot.Seen && Shot.SeenZone == Shot.GivenZone;
			Result.Unseen += !Shot.Seen.IsSet() && Shot.Given.IsSet();
			Result.Uncompensated += Shot.Seen.IsSet() && Shot.Plain == Shot.Seen;
		}
		return Result;
	}

	const ShooterReport& Report() const { return Server.Report; }

private:
	static constexpr std::uint64_t Key = 99;
	struct Runner
	{
		Vec3 Feet, Velocity;
		double TurnAt = 0;
		TargetHandle Handle, Shown;
		Vec3 Drawn; // for a client without interpolation
		bool bDrawn = false;
	};
	struct Snapshot
	{
		double Time;
		std::vector<Vec3> Feet, Velocity;
	};
	struct ShotRecord
	{
		TargetHandle Seen, Given, Plain; // all in the server's handles
		int SeenZone = -1, GivenZone = -1;
		bool bRefused = false;
	};
	using Mail = std::multimap<double, std::function<void(double)>>;

	double Delay()
	{
		const double Base = Net.RoundTrip / 2;
		return Base + Random.Exponential(Base * Net.Jitter + 1e-9) + (Random.Chance(Net.SpikeChance) ? Random.Range(0.05, 0.3) : 0);
	}
	template <class F> void SendLoose(Mail& To, double Now, F Message)
	{
		if (!Random.Chance(Net.Loss)) { To.emplace(Now + Delay(), Message); }
	}
	/** Arrives always and in order. A lost packet is noticed and sent again, like a reliable RPC. */
	template <class F> void SendReliable(Mail& To, double& Last, double Now, F Message)
	{
		double At = Now + Delay();
		while (Random.Chance(Net.Loss)) { At += Net.RoundTrip + 0.03; }
		Last = std::max(Last, At);
		To.emplace(Last, Message);
	}
	static void Read(Mail& From, double Now, double Clock)
	{
		while (!From.empty() && From.begin()->first <= Now)
		{
			const auto Message = From.begin()->second;
			From.erase(From.begin());
			Message(Clock);
		}
	}

	void ServerTick(double Now)
	{
		Read(ToServer, Now, ServerTime);
		ServerTime = Now;
		Snapshot State{Now, {}, {}};
		for (std::size_t I = 0; I < Runners.size(); ++I)
		{
			Runner& R = Runners[I];
			if (Now >= R.TurnAt)
			{
				R.TurnAt = Now + Random.Range(0.25, 1.2);
				R.Velocity = Vec3{Random.Range(-300, 300), Random.Range(-600, 600), 0};
				if (std::fabs(R.Feet.Y) > 1200) { R.Velocity.Y = R.Feet.Y > 0 ? -400 : 400; }
				if (R.Feet.X < 600 || R.Feet.X > 2600) { R.Velocity.X = R.Feet.X < 600 ? 250 : -250; }
			}
			R.Feet = R.Feet + R.Velocity * (1.0 / 60);
			RecordPerson(History, R.Handle, Now, R.Feet, Now * 8 + double(I));
			State.Feet.push_back(R.Feet);
			State.Velocity.push_back(R.Velocity);
		}
		Server.RecordOrigin(Now, Eye);
		for (Projectile& P : Flying) { Fly(P, Now); }
		if (Ticks % 2 == 0) { SendLoose(ToClient, Now, [this, State](double) { Snapshots.push_back(State); }); }
		if (Ticks % 15 == 0)
		{
			const double Trip = Server.Latency.RoundTrip(Now);
			const std::uint8_t Id = Server.Latency.Stamp(Now);
			SendLoose(ToClient, Now, [=, this](double)
			{
				Stamps.push_back({Now, Trip});
				SendLoose(ToServer, ClientNow, [=, this](double At) { Server.Latency.Echo(Id, At); });
			});
		}
		++Ticks;
	}

	void Fly(Projectile& P, double Now)
	{
		if (P.bFlying)
		{
			std::vector<ShotHit> Hits;
			Judge.Advance(P, Now, History, World, Hits);
			Give(std::uint32_t(&P - Flying.data()), Hits);
		}
	}

	void Give(std::uint32_t Shot, const std::vector<ShotHit>& Hits)
	{
		if (!Hits.empty())
		{
			ShotRecord& Record = Shots[FlyingShots.empty() ? Shot : FlyingShots[Shot]];
			Record.Given = Hits[0].Target;
			Record.GivenZone = Hits[0].Zone;
		}
	}

	void Draw(double Now, double View)
	{
		const double Step = Now - LastDrawn;
		LastDrawn = Now;
		for (std::size_t I = 0; I < Runners.size(); ++I)
		{
			Runner& R = Runners[I];
			if (Net.Interpolation > 0)
			{
				// The usual snapshot buffer: between the two states around the drawn moment.
				const Snapshot* A = &Snapshots.front();
				const Snapshot* B = A;
				for (const Snapshot& S : Snapshots)
				{
					if (S.Time <= View) { A = B = &S; }
					else { B = &S; break; }
				}
				R.Drawn = B->Time > A->Time ? Mix(A->Feet[I], B->Feet[I], std::clamp((View - A->Time) / (B->Time - A->Time), 0.0, 1.0)) : A->Feet[I];
			}
			else
			{
				// Like a simulated character: keeps moving with the last velocity and blends to news.
				R.Drawn = R.bDrawn ? R.Drawn + Snapshots.back().Velocity[I] * Step : Snapshots.back().Feet[I];
				const double Ahead = std::max(View - Snapshots.back().Time, 0.0);
				const Vec3 Goal = Snapshots.back().Feet[I] + Snapshots.back().Velocity[I] * Ahead;
				R.Drawn = Mix(R.Drawn, Goal, 1 - std::exp(-Step / 0.05));
				R.bDrawn = true;
			}
			RecordPerson(Screen, R.Shown, View, R.Drawn, View * 8 + double(I) + Net.LimbPhase);
		}
	}

	void ClientFrame(double Now, bool bMayFire)
	{
		ClientNow = Now;
		Read(ToClient, Now, 0);
		const double Local = Now * (1 + Net.DriftPpm * 1e-6) + LocalOffset;
		for (const auto& [Stamp, Trip] : Stamps) { Clock.AddStamp(Stamp, Trip, Local); }
		Stamps.clear();
		if (Snapshots.empty() || !Clock.IsReady()) { return; }
		std::sort(Snapshots.begin(), Snapshots.end(), [](const Snapshot& A, const Snapshot& B) { return A.Time < B.Time; });
		while (Snapshots.size() > 40) { Snapshots.pop_front(); }
		const double View = Clock.NewestSeen(Local) - Net.Interpolation;
		Draw(Now, View);
		for (std::size_t I = 0; I < SeenFlying.size(); ++I)
		{
			std::vector<ShotHit> Hits;
			Judge.Advance(SeenFlying[I], View, Screen, World, Hits);
			See(SeenShots[I], Hits);
		}
		std::uint32_t Number = 0;
		if (bMayFire && Now > 3 && Predictor.TryFire(Local, Gun, Number)) { Fire(Now, View, Number); }
	}

	/** Which server handle a handle on the screen stands for. */
	TargetHandle Real(TargetHandle Shown) const
	{
		for (const Runner& R : Runners) { if (R.Shown == Shown) { return R.Handle; } }
		return {};
	}

	void See(std::uint32_t Number, const std::vector<ShotHit>& Hits)
	{
		if (!Hits.empty() && !Shots[Number].Seen.IsSet())
		{
			Shots[Number].Seen = Real(Hits[0].Target);
			Shots[Number].SeenZone = Hits[0].Zone;
		}
	}

	void Fire(double Now, double View, std::uint32_t Number)
	{
		const Runner& Mark = Runners[std::size_t(Random.Range(0, double(Runners.size())))];
		const double Height = Random.Chance(0.4) ? 168 : Random.Chance(0.7) ? 120 : 50;
		Vec3 Aim = Mark.Drawn + Vec3{Random.Normal() * 10, Random.Normal() * 10, Height + Random.Normal() * 10};
		if (Gun.Kind == WeaponKind::Projectile)
		{
			Aim = Aim + Mark.Velocity * (DistanceBetween(Aim, Eye) / Gun.Speed);
		}
		ShotRequest Request;
		Request.Sequence = Number;
		Request.Origin = Eye;
		Request.Direction = Normalized(Aim - Eye);
		Request.ViewTime = View;

		ShotResult Seen;
		const Claim Claimed = Predictor.Predict(Judge, Gun, Request, View, Screen, World, Seen);
		Shots[Number];
		See(Number, Seen.Hits);
		if (Gun.Kind == WeaponKind::Projectile)
		{
			SeenFlying.push_back(Seen.Flight);
			SeenShots.push_back(Number);
		}
		if (Net.bClaims)
		{
			Request.Seen = Claimed;
			Request.Seen.Target = Real(Claimed.Target);
		}

		SendReliable(ToServer, LastShotArrival, Now, [=, this](double At)
		{
			ShotResult Decided;
			ShotRecord& Record = Shots[Number];
			Record.bRefused = Judge.Judge(Server, Gun, Request, At, History, World, Decided) != Verdict::Accepted;
			if (Gun.Kind == WeaponKind::Projectile)
			{
				FlyingShots.push_back(Number);
				Flying.push_back(Decided.Flight);
			}
			if (!Decided.Hits.empty())
			{
				Record.Given = Decided.Hits[0].Target;
				Record.GivenZone = Decided.Hits[0].Zone;
			}
			std::vector<Hit> Plain;
			History.TraceRay(At, Request.Origin, Request.Direction, Gun.Range, Gun.Radius, {}, Plain);
			if (!Plain.empty())
			{
				Record.Plain = std::min_element(Plain.begin(), Plain.end(), [](const Hit& A, const Hit& B)
					{ return A.Distance < B.Distance; })->Target;
			}
			Result.RewindSum += At - Decided.Time;
		});
	}

	const Vec3 Eye{0, 0, 160};
	Dice Random;
	Condition Net;
	Weapon Gun;
	OpenWorld World;
	ShotJudge Judge;
	Agreement Result;

	PoseHistory History;
	Shooter Server;
	std::vector<Runner> Runners;
	std::vector<Projectile> Flying;
	std::vector<std::uint32_t> FlyingShots;
	double ServerTime = 0;
	int Ticks = 0;

	ClientClock Clock;
	ShotPredictor Predictor;
	PoseHistory Screen;
	std::deque<Snapshot> Snapshots;
	std::vector<std::pair<double, double>> Stamps;
	std::vector<Projectile> SeenFlying;
	std::vector<std::uint32_t> SeenShots;
	double LocalOffset, ClientNow = 0, LastDrawn = 0, LastShotArrival = 0;

	Mail ToServer, ToClient;
	std::map<std::uint32_t, ShotRecord> Shots;
};
}
