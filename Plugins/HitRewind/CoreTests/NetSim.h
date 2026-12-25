#pragma once

#include "TestKit.h"

#include <deque>
#include <functional>
#include <map>

namespace kit
{
/** How the client turns what it receives into what it draws. Neither uses the plugin's clock. */
enum class Drawing
{
	/** As Character Movement does with its default smoothing: every update puts the capsule where the server
	 *  had it, from there it moves on with the last velocity, and the mesh catches up within 0.1 s. */
	CharacterMovement,
	/** A snapshot buffer, played back a fixed time behind the average arrival. */
	Buffer,
};

struct Condition
{
	double RoundTrip = 0.06;
	double Jitter = 0.2; // mean extra delay as a part of the one-way delay
	double Loss = 0.02;
	double SpikeChance = 0.002;
	double DriftPpm = 200;
	Drawing Client = Drawing::CharacterMovement;
	double Interpolation = 0;    // seconds, for Buffer
	double ServerRate = 30;      // ticks per second, give or take 5 %
	double UpdateRate = 12;      // how often each target is sent; they take turns when bandwidth is short
	double TopSpeed = 450;       // of the targets, which turn every 0.25 to 1.2 s
	double Near = 700, Far = 2500, Side = 1200; // where they are: ahead, and to either side
	bool bClaims = true;         // the client says what it saw being hit
	double LimbPhase = std::numbers::pi; // animations are up to this far out of step: nothing synchronises them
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
 * One server, one shooter and moving targets, joined by a bad network. The client claims with the plugin's
 * clock and predicts with its hit tests; where it draws targets is modelled on Unreal and does not know
 * about the plugin. A result here is only as good as that model.
 *
 * As in Unreal, both sides read messages before they advance their time for the frame.
 */
class NetSim
{
public:
	NetSim(std::uint64_t Seed, const Condition& InNet, const Weapon& InWeapon, const Rules& InRules, int Targets = 5)
		: Random(Seed), Net(InNet), Gun(InWeapon), Judge(InRules), Server(Key), LocalOffset(Random.Range(0, 1e4))
	{
		Predictor.SpreadKey = Key;
		for (int I = 0; I < Targets; ++I)
		{
			Runner R;
			R.Feet = {Random.Range(Net.Near, Net.Far), Random.Range(-Net.Side, Net.Side), 0};
			R.Handle = AddPerson(History);
			R.Shown = AddPerson(Screen);
			R.Phase = Random.Range(-Net.LimbPhase, Net.LimbPhase);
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
				NextTick += Random.Range(0.95, 1.05) / Net.ServerRate;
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
	struct State
	{
		double Time = 0;
		Vec3 Feet, Velocity;
	};
	struct Runner
	{
		Vec3 Feet, Velocity, Wanted;
		double TurnAt = 0;
		double NextUpdate = 0;
		TargetHandle Handle, Shown;

		// On the client.
		double Phase = 0;
		Vec3 Drawn, DrawnVelocity;
		Vec3 Capsule, MeshOffset;
		bool bUpdated = false;
		std::deque<State> Buffer;
	};
	/** What the server sends in one tick: some targets and sometimes a stamp. */
	struct Packet
	{
		double Time = 0;
		std::vector<std::pair<std::size_t, State>> Updates;
		bool bStamp = false;
		std::uint8_t Id = 0;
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
		const double Step = Now - ServerTime;
		ServerTime = Now;
		Packet Out;
		Out.Time = Now;
		for (std::size_t I = 0; I < Runners.size(); ++I)
		{
			Runner& R = Runners[I];
			if (Now >= R.TurnAt)
			{
				R.TurnAt = Now + Random.Range(0.25, 1.2);
				R.Wanted = Vec3{Random.Range(-0.5, 0.5), Random.Range(-1, 1), 0} * Net.TopSpeed;
				if (std::fabs(R.Feet.Y) > Net.Side) { R.Wanted.Y = (R.Feet.Y > 0 ? -0.8 : 0.8) * Net.TopSpeed; }
				if (R.Feet.X < Net.Near || R.Feet.X > Net.Far) { R.Wanted.X = (R.Feet.X < Net.Near ? 0.5 : -0.5) * Net.TopSpeed; }
			}
			const Vec3 Change = R.Wanted - R.Velocity;
			constexpr double Acceleration = 2048; // the default of Character Movement
			R.Velocity = R.Velocity + Change * std::min(1.0, Acceleration * Step / std::max(LengthOf(Change), 1e-9));
			R.Feet = R.Feet + R.Velocity * Step;
			RecordPerson(History, R.Handle, Now, R.Feet, Now * 8 + double(I));
			if (Now >= R.NextUpdate)
			{
				R.NextUpdate = Now + Random.Range(0.5, 1.5) / Net.UpdateRate - 0.5 / Net.ServerRate;
				Out.Updates.push_back({I, {Now, R.Feet, R.Velocity}});
			}
		}
		Server.RecordOrigin(Now, Eye);
		for (Projectile& P : Flying) { Fly(P, Now); }
		if (Now >= NextStamp)
		{
			NextStamp = Now + 0.25;
			Out.bStamp = true;
			Out.Id = Server.Latency.Stamp(Now);
		}
		SendLoose(ToClient, Now, [this, Out](double) { Receive(Out); });
	}

	void Receive(const Packet& In)
	{
		if (In.Time < LastPacket) { return; } // Unreal drops a packet that was overtaken
		LastPacket = In.Time;
		for (const auto& [I, New] : In.Updates)
		{
			Runner& R = Runners[I];
			const bool bFirst = R.Buffer.empty();
			const Vec3 Off = R.Capsule - New.Feet;
			R.MeshOffset = bFirst || LengthOf(R.MeshOffset + Off) > 384 ? Vec3{} : R.MeshOffset + Off;
			R.Capsule = New.Feet;
			R.bUpdated = true;
			R.Buffer.push_back(New);
			if (R.Buffer.size() > 40) { R.Buffer.pop_front(); }
		}
		const double Local = LocalAt(ClientNow);
		MeanLag = MeanLag == 0 ? Local - In.Time : MeanLag + (Local - In.Time - MeanLag) * 0.02;
		if (In.bStamp)
		{
			Stamps.push_back(In.Time);
			SendLoose(ToServer, ClientNow, [this, Id = In.Id](double At) { Server.Latency.Echo(Id, At); });
		}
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

	double LocalAt(double Now) const { return Now * (1 + Net.DriftPpm * 1e-6) + LocalOffset; }

	/** Moves every target to where this client draws it in this frame. */
	void Draw(double Now)
	{
		const double Step = Now - LastDrawn;
		LastDrawn = Now;
		for (std::size_t I = 0; I < Runners.size(); ++I)
		{
			Runner& R = Runners[I];
			R.DrawnVelocity = R.Buffer.back().Velocity;
			if (Net.Client == Drawing::Buffer)
			{
				const double View = LocalAt(Now) - MeanLag - Net.Interpolation;
				const State* A = &R.Buffer.front();
				const State* B = A;
				for (const State& S : R.Buffer)
				{
					B = &S;
					if (S.Time > View) { break; }
					A = &S;
				}
				R.Drawn = B->Time > A->Time ? Mix(A->Feet, B->Feet, std::clamp((View - A->Time) / (B->Time - A->Time), 0.0, 1.0)) : A->Feet;
			}
			else
			{
				// No movement of its own in a frame with news: p.NetEnableSkipProxyPredictionOnNetUpdate.
				R.Capsule = R.bUpdated ? R.Capsule : R.Capsule + R.DrawnVelocity * Step;
				R.MeshOffset = R.MeshOffset * std::max(1 - Step / 0.1, 0.0);
				R.Drawn = R.Capsule + R.MeshOffset;
			}
			R.bUpdated = false;
			RecordPerson(Screen, R.Shown, LocalAt(Now), R.Drawn, Now * 8 + double(I) + R.Phase);
		}
	}

	void ClientFrame(double Now, bool bMayFire)
	{
		ClientNow = Now;
		Read(ToClient, Now, 0);
		const double Local = LocalAt(Now);
		for (const double Stamp : Stamps) { Clock.AddStamp(Stamp, Local); }
		Stamps.clear();
		if (!std::all_of(Runners.begin(), Runners.end(), [](const Runner& R) { return !R.Buffer.empty(); })) { return; }
		Draw(Now);
		for (std::size_t I = 0; I < SeenFlying.size(); ++I)
		{
			std::vector<ShotHit> Hits;
			Judge.Advance(SeenFlying[I], Local, Screen, World, Hits);
			See(SeenShots[I], Hits);
		}
		std::uint32_t Number = 0;
		if (bMayFire && Now > 3 && Predictor.TryFire(Local, Gun, Number)) { Fire(Now, Local, Number); }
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

	void Fire(double Now, double Local, std::uint32_t Number)
	{
		const Runner& Mark = Runners[std::size_t(Random.Range(0, double(Runners.size())))];
		const double Height = Random.Chance(0.4) ? 168 : Random.Chance(0.7) ? 120 : 50;
		Vec3 Aim = Mark.Drawn + Vec3{Random.Normal() * 10, Random.Normal() * 10, Height + Random.Normal() * 10};
		if (Gun.Kind == WeaponKind::Projectile)
		{
			Aim = Aim + Mark.DrawnVelocity * (DistanceBetween(Aim, Eye) / Gun.Speed);
		}
		ShotRequest Request;
		Request.Sequence = Number;
		Request.Origin = Eye;
		Request.Direction = Normalized(Aim - Eye);
		Request.ViewTime = Clock.NewestSeen(Local) - Judge.GetRules().InterpolationDelay;

		ShotResult Seen;
		const Claim Claimed = Predictor.Predict(Judge, Gun, Request, Local, Screen, World, Seen);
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
	double ServerTime = 0, NextStamp = 0;

	ClientClock Clock;
	ShotPredictor Predictor;
	PoseHistory Screen;
	std::vector<double> Stamps;
	std::vector<Projectile> SeenFlying;
	std::vector<std::uint32_t> SeenShots;
	double LocalOffset, ClientNow = 0, LastDrawn = 0, LastShotArrival = 0, LastPacket = -1, MeanLag = 0;

	Mail ToServer, ToClient;
	std::map<std::uint32_t, ShotRecord> Shots;
};
}
