// A whole match of a zombies game with the real cores of HordeNav, AntiStuck, RoundDirector, CrowdBudget and
// ArenaEconomy. Bodies move by the rules of AntiStuck's test simulation. Everything around the cores does what the
// Unreal layers of the plugins and the few lines of the game in docs/zombies-game.md do, in the order of an Unreal
// frame, including the parts that can go wrong: slow movement ticks, pooled enemies, releases in any order.
#pragma once

#include "../../Plugins/CrowdBudget/CoreTests/EngineTick.h"
#include "Core/CrowdDefaults.h"
#include "Core/CrowdManager.h"
#include "Core/Economy.h"
#include "Core/RoundDirectorCore.h"
#include "Map.h"

#include <cstdio>
#include <functional>

namespace together
{
namespace rounds = reuse::rounddirector;
namespace crowd = reuse::crowdbudget;
namespace arena = reuse::arenaeconomy;
namespace rescue = reuse::antistuck;

struct Switches
{
	// Whole systems. Without HordeNav, zombies follow paths as MoveToActor does, on a navmesh that closed doors cut.
	bool HordeNav = true, AntiStuck = true, Replacing = true, CrowdBudget = true;

	// Their cooperation. Each can be broken, to see that it is missed.
	bool AntiStuckAsksHorde = true;    // GetWantedMove
	bool HordeIsTold = true;           // SetMovedByOthers(true)
	bool HordeGetsBack = true;         // SetMovedByOthers(false)
	bool DirectorKnowsWhy = true;      // ... why an enemy stands still
	bool FullRateWhileFreed = true;    // CrowdBudget and IsRecovering
	bool DoorTellsHorde = true, DoorTellsDirector = true;
	bool PoolForgetsPoints = true;     // ForgetEnemy
	bool DeadLeaveHorde = true;
	bool HordePassesDowned = true;     // the capsule of a downed player ignores pawns, and HordeNav sees that
};

struct Setup
{
	std::uint64_t Seed = 1;
	int Players = 4;
	int FirstRound = 1;
	int LastRound = 15;
	double Hz = 30;
	int Clutter = 14;
	double MaxSeconds = 3600;
	bool bVerbose = false;
	Switches On;
};

/** What a match was like. Everything in the first group must be zero. */
struct Result
{
	int WorkingReplaced = 0;     // zombies that were taken away as stuck although they got on, fought, or were meant to wait
	int SeenAppearing = 0;       // spawned where a player could see it, although the director thought not
	int SeenMoved = 0;           // relocated in view
	int WrongPoints = 0;         // a balance that is not what was earned minus what was spent
	int WrongCounts = 0;         // plugins that disagree about who is alive
	int OverBudget = 0;          // seconds in which movement cost more than its budget without need
	int EndlessRounds = 0;       // longer than ten minutes
	int LeftLent = 0;            // the horde was never told that a zombie is its own again
	int MovedByTwo = 0;          // frames in which the horde steered a zombie that AntiStuck was freeing
	int SlowWhileFreed = 0;      // movement ticks that came late although AntiStuck was freeing the zombie
	int NoWaySeconds = 0;        // zombies for which the horde saw no way to a player although there was one

	int Rounds = 0, Kills = 0, Spawned = 0, SpawnedBehindDoors = 0, Replaced = 0, ReplacedInView = 0, Doors = 0, MostAlive = 0, Downs = 0;
	bool bLost = false;
	double Seconds = 0;
	double LongestRound = 0;
	int StuckOften = 0;          // times that something solid held a zombie for 3 s or longer
	double StuckSeconds = 0;     // all of them together
	double LongestStuck = 0;
	double LongestIdle = 0;      // without moving 120 cm, and far from every fighting player
	double ZombieSeconds = 0;
	double ArrivalSeconds = 0;   // from appearing to the first time close to a player
	int Arrivals = 0;
	int Noticed = 0, Freed = 0, GivenUp = 0, Relocated = 0, Squeezed = 0, ClimbedOut = 0;
	int OverDowned = 0;          // how often a zombie was seen walking over a player who is down
	double MovesPerFrame = 0;    // movement ticks per zombie and frame
	int MostSweeps = 0;
	std::uint64_t Hash = 0;
};

class Match : public rounds::WorldQuery
{
public:
	static constexpr int MostZombies = 100, MostPlayers = 4;

	Match(const Map& InPlace, const Setup& InHow) : Place(InPlace), How(InHow), Random(InHow.Seed), Budget(MakeBudget()), Money(InHow.Seed + 5)
	{
		World.Map = Place.Cluttered(Random, How.Clutter);
		Ways = Place.Base;
		World.HelpEvery = 0.1;
		World.RepathEvery = 0.5;
		World.bArrivedStay = false;
		World.Walkers.reserve(MostPlayers + Slots);
		for (int I = 0; I < MostPlayers + Slots; ++I)
		{
			sim::Walker& W = World.Add({-5000.0 - 200 * I, 0, 0}, {}, I >= MostPlayers && How.On.AntiStuck);
			W.bArrived = true; // Not there.
			W.Mind = How.On.HordeNav ? sim::Brain::Mover : sim::Brain::Tree;
			W.bOwnMover = false;
		}
		Zombies.resize(Slots);
		StartHorde();
		StartRounds();
		StartEconomy();
		for (std::size_t I = 0; I < Place.Doors.size(); ++I) { CutNavmesh(I, true); }
		for (int I = 0; I < How.Players; ++I) { Join(I); }
	}

	Result Play()
	{
		while (Time < How.MaxSeconds && Rounds.GetPhase() != rounds::RoundPhase::GameOver && Rounds.GetRound() <= How.LastRound)
		{
			// Frames are mostly even and sometimes terrible.
			const int Luck = Random.Below(1000);
			Step(Luck == 0 ? 0.25 : Luck < 30 ? Random.In(1, 3) / How.Hz : 1 / How.Hz);
		}
		Out.bLost = Rounds.GetPhase() == rounds::RoundPhase::GameOver;
		Out.Rounds = std::min(Rounds.GetRound(), How.LastRound);
		Out.Seconds = Time;
		Out.MovesPerFrame = Out.ZombieSeconds > 0 ? double(Moves) / double(std::max<std::int64_t>(ZombieFrames, 1)) : 0;
		Out.MostSweeps = World.MostSpent;
		Out.SeenMoved += World.bTeleportSeen;
		for (std::size_t I = MostPlayers; I < World.Walkers.size(); ++I)
		{
			const sim::Walker& W = World.Walkers[I];
			Out.Noticed += W.TimesStuck;
			Out.Freed += W.TimesFreed;
			Out.GivenUp += W.TimesGivenUp;
			Out.Relocated += W.Teleports;
			Out.Squeezed += W.Used[static_cast<std::size_t>(rescue::Action::Squeeze)];
		}
		return Out;
	}

	// ------------------------------------------------ what RoundDirector asks
	double PathDistance(const rounds::SpawnPoint& Point, rounds::PlayerId Id) override
	{
		const int From = World.Map.NearestSurface({Point.Position.X, Point.Position.Y, Point.Position.Z}, 50, 250);
		const int To = Players[Id - 1].Surface;
		if (From < 0 || To < 0) { return -1; }
		const float Cost = World.Map.FieldTo(From).Cost[static_cast<std::size_t>(To)];
		return Cost < 1e9f ? Cost : -1;
	}
	bool HasLineOfSight(rounds::PlayerId Id, const rounds::Vec3& P) override
	{
		const Vec Eye = EyeOf(static_cast<int>(Id) - 1);
		return World.Map.SightClear(Eye, {P.X, P.Y, P.Z + 170}) || World.Map.SightClear(Eye, {P.X, P.Y, P.Z + 100}) || World.Map.SightClear(Eye, {P.X, P.Y, P.Z + 30});
	}
	bool CanCollect(rounds::PlayerId, const rounds::Vec3&) override { return true; }

private:
	static constexpr int Slots = MostZombies + 10, PaidHitsPerZombie = 6;

	struct Zombie
	{
		bool bAlive = false, bToldHorde = false, bReached = false, bRequested = false;
		rounds::EnemyId Id = 0;
		horde::Id Agent = 0;
		crowd::CharacterId Budgeted;
		crowd::TickLimiter MoveLimit, ThinkLimit;
		EngineTick MoveTick, ThinkTick;
		/** What RequestDirectMove was called with since the last movement tick. */
		Vec Requested;
		double Health = 1, HeldUntil = 0, HitAt = -1, HurtUntil = 0;
		int Prey = -1;
		int PaidHits[MostPlayers] = {};
		int FreedFrames = 0;
		double NoWay = 0;
		// The truth, from its movement and the boxes alone.
		double Born = 0, MovedAt = 0, NearAt = 0;
		/** For how long something solid has been in its way while it was asked to walk, all within 60 cm. */
		double Blocked = 0;
		/** For how long it has been meant to stand since it last got 120 cm further. */
		double Waited = 0, GaveUpAt = -1e9;
		std::string HeldBy;
		Vec MovedFrom, BlockedFrom;
	};
	enum class Mood { Roam, Hold, Hide, Shop };
	struct Player
	{
		rounds::PlayerCondition State = rounds::PlayerCondition::Absent;
		bool bPlays = false;
		int Buyer = -1;
		horde::Id Goal = 0;
		double Health = 100, HurtAt = -100, DownAt = 0, BackAt = 1e18;
		Mood Feels = Mood::Roam;
		double Until = 0, NextStep = 0, NextShot = 0, NextIdea = 0;
		Vec To, Next;
		double Yaw = 0;
		int Door = -1;
		/** Where and when it last stood still on purpose or got 60 cm further. */
		Vec MovedFrom;
		double MovedAt = 0;
		std::int64_t Points = 0;
		/** The last place on the navmesh, kept while the player climbs over something. */
		int Surface = -1;
	};

	const Map& Place;
	Setup How;
	sim::Random Random;
	sim::Crowd World;
	/** Where players can walk: a navmesh that closed doors cut. */
	Level Ways;
	horde::Horde Horde;
	std::vector<horde::Id> Gates;
	rounds::Director Rounds;
	crowd::CrowdManager Budget;
	arena::Economy Money;
	std::vector<Zombie> Zombies;
	Player Players[MostPlayers];
	double Time = 0, NextRounds = 0, NextTruth = 0, NextCount = 1, RoundAt = 0;
	std::int64_t Moves = 0, ZombieFrames = 0, SecondMoves = 0;
	double PlannedMs = 0;
	int PlannedFrames = 0;
	Result Out;

	std::size_t WalkerOf(int Slot) const { return static_cast<std::size_t>(MostPlayers + Slot); }
	sim::Walker& Body(int Slot) { return World.Walkers[WalkerOf(Slot)]; }
	static horde::Vec3 ToHorde(const Vec& P) { return {static_cast<float>(P.X), static_cast<float>(P.Y), static_cast<float>(P.Z)}; }
	static rounds::Vec3 ToRounds(const Vec& P) { return {P.X, P.Y, P.Z}; }
	static crowd::Vec3 ToBudget(const Vec& P) { return {P.X, P.Y, P.Z}; }
	static Vec Direction(double Yaw) { return {std::cos(Yaw), std::sin(Yaw), 0}; }
	bool Fights(int I) const { return Players[I].State == rounds::PlayerCondition::Fighting; }
	Vec EyeOf(int I) const { return World.Walkers[static_cast<std::size_t>(I)].Feet.Up(160); }
	void Mix(std::uint64_t V) { Out.Hash = (Out.Hash ^ V) * 0x100000001B3ull; }
	std::uint64_t NumberOf(int Slot) const { return static_cast<std::uint64_t>(Slot) + 1; }

	// ------------------------------------------------ setting up
	void StartHorde()
	{
		Horde.SetGraph(Place.MakeGraph());
		for (const DoorPlace& D : Place.Doors)
		{
			Gates.push_back(How.On.HordeNav ? Horde.AddGate({ToHorde(D.A), ToHorde(D.B), 220, false, 0}) : 0);
			if (How.On.HordeNav && !Horde.IsGateConnected(Gates.back())) { std::printf("gate %s leads nowhere\n", D.Id); }
		}
	}
	static rounds::ZoneId ZoneNumber(const std::string& Name) { return Name == "west" ? 1 : Name == "east" ? 2 : 0; }
	void StartRounds()
	{
		rounds::Tuning T;
		T.Budget = {8, 8, 1, 1, 400, 0.4};
		T.Concurrent = {24, 4, 1, 1, 62, 0.25};
		T.MaxConcurrent = MostZombies;
		T.SpawnInterval = {1.2, 0, 1, 0.9, 0.15, -0.1};
		T.Flow.WarmupSeconds = 3;
		T.Flow.IntermissionSeconds = 8;
		T.Flow.GameOverDelay = 12;
		T.ClosedZones = {1, 2};
		if (!How.On.Replacing) { T.Watch.StuckSeconds = T.Watch.UnengagedSeconds = 3600; }
		Rounds.Configure(T);
		for (std::size_t I = 0; I < Place.Spawns.size(); ++I)
		{
			rounds::SpawnPoint P;
			P.Id = I + 1;
			P.Position = ToRounds(Place.Spawns[I].P);
			P.Zone = static_cast<rounds::ZoneId>(Place.Spawns[I].Zone);
			Rounds.Points().Add(P);
		}
	}
	static crowd::CrowdConfig MakeBudget()
	{
		crowd::CrowdConfig C;
		C.ChannelCount = crowd::StandardChannels;
		for (int I = 0; I < C.ChannelCount; ++I) { C.Channels[static_cast<std::size_t>(I)] = crowd::DefaultChannel(static_cast<crowd::Standard>(I)); }
		C.Channels[static_cast<std::size_t>(crowd::Standard::Movement)].BudgetMs = 1.2f; // So that a hundred do not fit.
		C.Channels[static_cast<std::size_t>(crowd::Standard::Ai)].BudgetMs = 0.5f;
		return C;
	}
	void StartEconomy()
	{
		arena::Definition D;
		D.Zones = {{"start", true}, {"west", false}, {"east", false}};
		for (const DoorPlace& Each : Place.Doors)
		{
			D.Doors.push_back({Each.Id, Each.From, Each.To, false, false});
			arena::OfferDef O;
			O.Id = Each.Id;
			O.Price = std::to_string(Each.Price);
			O.Effects = {{arena::EffectKind::OpenDoor, Each.Id, 1, 0}};
			D.Offers.push_back(O);
		}
		arena::EarnDef Hit, Kill;
		Hit.Id = "hit"; Hit.Amount = "10"; Hit.When = arena::Trigger::Hit; Hit.MostPerTarget = PaidHitsPerZombie;
		Kill.Id = "kill"; Kill.Amount = "60"; Kill.When = arena::Trigger::Kill;
		D.Earnings = {Hit, Kill};
		std::vector<std::string> Problems;
		if (!Money.Configure(D, Problems)) { std::printf("economy: %s\n", Problems.empty() ? "?" : Problems[0].c_str()); }
		Rounds.Start(How.Seed);
		if (How.FirstRound > 1) { Rounds.SkipToRound(How.FirstRound); }
	}
	/** Where a door is, a navmesh that knows it has a hole. */
	void CutNavmesh(std::size_t Door, bool bClosed)
	{
		const sim::Box& Leaf = Place.Base.Boxes[Place.Doors[Door].Box];
		for (Level* L : {&Ways, How.On.HordeNav ? nullptr : &World.Map})
		{
			for (std::size_t S = 0; L && S < L->Surfaces.size(); ++S)
			{
				const Vec P = L->SurfacePoint(static_cast<int>(S));
				if (Leaf.Distance(P) < Map::Radius && std::fabs(P.Z - Place.Doors[Door].A.Z) < 100) { L->Closed[S] = bClosed; }
			}
			if (L) { L->Fields.clear(); }
		}
	}

	// ------------------------------------------------ players
	void SetState(int I, rounds::PlayerCondition State)
	{
		Player& P = Players[I];
		P.State = State;
		Rounds.SetPlayer(static_cast<rounds::PlayerId>(I + 1), State);
		// Nobody chases someone who is down, and nobody bumps into them: on a stair they would hold up a whole horde.
		World.Walkers[static_cast<std::size_t>(I)].bArrived = State != rounds::PlayerCondition::Fighting;
		if (P.Goal) { Horde.SetGoal(P.Goal, State == rounds::PlayerCondition::Fighting, 0); Horde.SetSolid(P.Goal, State == rounds::PlayerCondition::Fighting || !How.On.HordePassesDowned); }
	}
	void Join(int I)
	{
		Player& P = Players[I];
		sim::Walker& W = World.Walkers[static_cast<std::size_t>(I)];
		P.bPlays = true;
		P.Health = 100;
		W.bArrived = false;
		W.Size.Speed = 430;
		W.Acceleration = 2048;
		W.Feet = Vec{250.0 + 120 * I, 420.0 + 60 * (I % 2), 0}.Up(sim::Crowd::Hover);
		W.Velocity = {};
		W.bGrounded = true;
		P.Goal = How.On.HordeNav ? Horde.AddGoal(ToHorde(W.Feet)) : 0;
		P.Buyer = Money.AddPlayer("player" + std::to_string(I), Time);
		P.Points = Money.GetLedger().Balance(P.Buyer);
		P.To = W.Feet;
		P.BackAt = 1e18;
		SetState(I, rounds::PlayerCondition::Fighting);
		SendView(I);
	}
	void Leave(int I)
	{
		Player& P = Players[I];
		SetState(I, rounds::PlayerCondition::Absent);
		if (P.Goal) { Horde.RemoveGoal(P.Goal); }
		P.Goal = 0;
		Money.RemovePlayer(P.Buyer, Time);
		P.bPlays = false;
		World.Walkers[static_cast<std::size_t>(I)].bArrived = true;
		World.Walkers[static_cast<std::size_t>(I)].Feet = {-5000.0 - 200 * I, 0, 0};
	}
	void SendView(int I)
	{
		const sim::Walker& W = World.Walkers[static_cast<std::size_t>(I)];
		rounds::PlayerView V;
		V.Position = ToRounds(W.Feet);
		V.Eye = ToRounds(EyeOf(I));
		V.Forward = ToRounds(Direction(Players[I].Yaw));
		V.Velocity = ToRounds(W.Velocity);
		const int Surface = World.Map.NearestSurface(W.Feet, 50, 250);
		Players[I].Surface = Surface >= 0 ? Surface : Players[I].Surface;
		Rounds.SetPlayerView(static_cast<rounds::PlayerId>(I + 1), V);
	}
	double ClosestZombie(const Vec& At, int* Which = nullptr, double Within = 1e18) const
	{
		double Best = Within;
		for (int S = 0; S < Slots; ++S)
		{
			const double D = Zombies[static_cast<std::size_t>(S)].bAlive ? (World.Walkers[WalkerOf(S)].Feet - At).Length() : 1e18;
			if (D < Best) { Best = D; if (Which) { *Which = S; } }
		}
		return Best;
	}
	bool CanWalk(const Vec& From, const Vec& To) const
	{
		const int A = Ways.NearestSurface(From, 80, 250), B = Ways.NearestSurface(To, 80, 250);
		return A >= 0 && B >= 0 && Ways.FieldTo(B).Cost[static_cast<std::size_t>(A)] < 1e9f;
	}
	/** Somewhere else, away from the zombies if there are many here. */
	void ChoosePost(int I, bool bFlee)
	{
		Player& P = Players[I];
		const Vec Here = World.Walkers[static_cast<std::size_t>(I)].Feet;
		double Best = -1;
		for (int Try = 0; Try < (bFlee ? 5 : 2); ++Try)
		{
			const Spot& S = Place.Posts[static_cast<std::size_t>(Random.Below(static_cast<int>(Place.Posts.size())))];
			const double Score = bFlee ? std::min(ClosestZombie(S.P), 3000.0) : 1;
			if (Score > Best && (S.P - Here).Length() > 200 && CanWalk(Here, S.P)) { Best = Score; P.To = S.P; }
		}
		P.NextStep = 0;
	}
	void Think(int I)
	{
		Player& P = Players[I];
		const Vec Here = World.Walkers[static_cast<std::size_t>(I)].Feet;
		int Close = 0;
		for (int S = 0; S < Slots; ++S) { Close += Zombies[static_cast<std::size_t>(S)].bAlive && (World.Walkers[WalkerOf(S)].Feet - Here).Length() < 280; }
		if (Close >= 5 && P.Feels != Mood::Roam) { P.Feels = Mood::Roam; ChoosePost(I, true); }
		else if (Close >= 5 && (P.To - Here).Length2() < 150) { ChoosePost(I, true); }
		if (P.Feels == Mood::Shop)
		{
			const DoorPlace& D = Place.Doors[static_cast<std::size_t>(P.Door)];
			if (IsOpen(P.Door)) { P.Feels = Mood::Roam; }
			else if (Place.Base.Boxes[D.Box].Distance(Here) < 200 && std::fabs(Here.Z - D.A.Z) < 150)
			{
				const arena::Outcome Bought = Money.Purchase(P.Buyer, OfferOf(P.Door), 0, Money.LastRequest(P.Buyer) + 1, Time);
				if (Bought.Why == arena::Refusal::None) { P.Points -= Bought.Paid; }
				P.Feels = Mood::Roam;
			}
		}
		if (Time < P.Until && (P.To - Here).Length2() > 120) { return; }
		if (Time < P.Until && P.Feels != Mood::Roam) { return; }
		// Something new.
		const int Luck = Random.Below(100);
		P.Feels = Luck < 55 ? Mood::Roam : Luck < 90 ? Mood::Hold : Mood::Hide;
		P.Until = Time + (P.Feels == Mood::Roam ? 12 : P.Feels == Mood::Hold ? Random.In(8, 25) : Random.In(10, 30));
		ChoosePost(I, false);
		const int Door = Random.Below(static_cast<int>(Place.Doors.size()));
		if (!IsOpen(Door) && Money.GetQuote(P.Buyer, OfferOf(Door), Time).Why == arena::Refusal::None)
		{
			const DoorPlace& D = Place.Doors[static_cast<std::size_t>(Door)];
			const Vec Middle = (D.A + D.B) * 0.5, Side = (D.B - D.A).Unit2().Side() * 90;
			for (const Vec& At : {Middle + Side, Middle - Side})
			{
				if (CanWalk(Here, At)) { P.Feels = Mood::Shop; P.Door = Door; P.To = At; P.Until = Time + 30; }
			}
		}
	}
	int OfferOf(int Door) const { return Money.GetRules().Find(arena::Reading::Bought, Place.Doors[static_cast<std::size_t>(Door)].Id); }
	bool IsOpen(int Door) const { return Money.GetState().Open[static_cast<std::size_t>(Money.GetRules().Find(arena::Reading::Open, Place.Doors[static_cast<std::size_t>(Door)].Id))] != 0; }

	/** Whoever is wedged between two railings jumps. These players cannot, so they are put on the nearest floor with room. */
	void ClimbOut(sim::Walker& W)
	{
		Vec To;
		double Least = 400;
		for (std::size_t S = 0; S < Ways.Surfaces.size(); ++S)
		{
			const Vec At = Ways.SurfacePoint(static_cast<int>(S));
			const double Away = (At - W.Feet).Length();
			bool bRoom = Away < Least;
			for (const sim::Walker& Other : World.Walkers) { bRoom = bRoom && (&Other == &W || Other.bArrived || (Other.Feet - At).Length() > 75); }
			if (bRoom) { Least = Away; To = At; }
		}
		if (Least < 400) { W.Feet = To.Up(sim::Crowd::Hover); W.FloorTop = To.Z; W.Velocity = {}; ++Out.ClimbedOut; }
	}

	void MovePlayer(int I, double Dt)
	{
		Player& P = Players[I];
		sim::Walker& W = World.Walkers[static_cast<std::size_t>(I)];
		Vec Want;
		if (Fights(I))
		{
			if (Time >= P.NextIdea) { P.NextIdea = Time + 0.5; Think(I); }
			if (Time >= P.NextStep)
			{
				P.NextStep = Time + 0.2;
				P.Next = P.To;
				const int From = Ways.NearestSurface(W.Feet, 80, 250), Goal = Ways.NearestSurface(P.To, 80, 250);
				if (From >= 0 && Goal >= 0)
				{
					const Level::Field& F = Ways.FieldTo(Goal);
					int At = From;
					for (int K = 0; K < 14 && F.Next[static_cast<std::size_t>(At)] >= 0; ++K)
					{
						At = F.Next[static_cast<std::size_t>(At)];
						if (K > 1 && !Ways.NavLine(Ways.SurfacePoint(From), Ways.SurfacePoint(At))) { break; }
						P.Next = Ways.SurfacePoint(At);
					}
				}
			}
			const Vec Way = P.Next - W.Feet;
			if ((P.To - W.Feet).Length2() > 40) { Want = Way.Unit2() * W.Size.Speed; }
		}
		if (Want.Length2() < 1 || (W.Feet - P.MovedFrom).Length() > 60) { P.MovedFrom = W.Feet; P.MovedAt = Time; }
		if (Time - P.MovedAt > 20)
		{
			// On the floor, it is surrounded, and stays that way.
			if (Ways.NearestSurface(W.Feet, 30, 30) < 0) { ClimbOut(W); }
			P.MovedAt = Time;
		}
		for (double Left = std::min(Dt, 0.4); Left > 1e-9; Left -= 0.05)
		{
			World.MoveOne(static_cast<std::size_t>(I), {Want, true}, false, 100, std::min(Left, 0.05)); // They climb over clutter.
		}
	}
	void Fight(int I, double Dt)
	{
		Player& P = Players[I];
		const Vec Here = World.Walkers[static_cast<std::size_t>(I)].Feet;
		if (P.State == rounds::PlayerCondition::Down)
		{
			bool bHelp = Time > P.DownAt + 9; // Alone, one gets up by oneself.
			for (int J = 0; J < MostPlayers; ++J) { bHelp |= J != I && Fights(J) && Time > P.DownAt + 3 && (World.Walkers[static_cast<std::size_t>(J)].Feet - Here).Length() < 150; }
			if (Time > P.DownAt + 9 && Random.Below(100) < 25) { SetState(I, rounds::PlayerCondition::Dead); }
			else if (bHelp) { P.Health = 100; P.HurtAt = Time; SetState(I, rounds::PlayerCondition::Fighting); ChoosePost(I, true); }
			return;
		}
		if (!Fights(I)) { return; }
		if (Time > P.HurtAt + 3) { P.Health = std::min(100.0, P.Health + 25 * Dt); }
		const Vec Moving = World.Walkers[static_cast<std::size_t>(I)].Velocity;
		if (Moving.Length2() > 50) { P.Yaw = std::atan2(Moving.Y, Moving.X); }
		if (P.Feels == Mood::Hide || Time < P.NextShot) { return; }
		P.NextShot = Time + 0.16;
		// The closest in sight.
		std::pair<double, int> Near[8];
		int Num = 0;
		for (int S = 0; S < Slots; ++S)
		{
			if (!Zombies[static_cast<std::size_t>(S)].bAlive) { continue; }
			const std::pair<double, int> Each{(World.Walkers[WalkerOf(S)].Feet - Here).Length(), S};
			if (Each.first > 2500) { continue; }
			int At = std::min(Num, 7);
			if (Num == 8 && Near[7] <= Each) { continue; }
			for (; At > 0 && Near[At - 1] > Each; --At) { Near[At] = Near[At - 1]; }
			Near[At] = Each;
			Num = std::min(Num + 1, 8);
		}
		for (int K = 0; K < Num; ++K)
		{
			const int S = Near[K].second;
			const Vec Chest = Body(S).Feet.Up(120);
			if (!World.Map.SightClear(EyeOf(I), Chest)) { continue; }
			P.Yaw = std::atan2(Chest.Y - Here.Y, Chest.X - Here.X);
			if (Random.Below(100) < 75) { Hit(I, S); }
			return;
		}
	}
	void Hit(int I, int Slot)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		Z.Health -= 1.0 / (3 + Rounds.GetRound() / 3);
		Z.HurtUntil = Time + 3; // CrowdBudget sees the damage.
		Rounds.ReportEnemyActivity(Z.Id);
		const arena::Points Paid = Money.ReportHit(Players[I].Buyer, NumberOf(Slot), 10, "", Time);
		Out.WrongPoints += Paid != (Z.PaidHits[I]++ < PaidHitsPerZombie ? 10 : 0);
		Players[I].Points += Paid;
		if (Z.Health <= 0) { Die(Slot, I); }
	}

	// ------------------------------------------------ zombies
	int FreeSlot() const
	{
		for (int S = 0; S < Slots; ++S) { if (!Zombies[static_cast<std::size_t>(S)].bAlive) { return S; } }
		return -1;
	}
	bool Spawn(const rounds::Event& Order)
	{
		const Vec At{Order.Position.X, Order.Position.Y, Order.Position.Z};
		const int Slot = FreeSlot();
		for (const sim::Walker& W : World.Walkers)
		{
			if (Slot < 0 || (!W.bArrived && (W.Feet - At).Length() < 75)) { return false; }
		}
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		sim::Walker& W = Body(Slot);
		// From the pool. What the plugins remember about the last one is still there.
		Z = {};
		Z.bAlive = true;
		Z.Id = Order.Enemy;
		Z.Born = Z.MovedAt = Z.NearAt = Time;
		W.bArrived = false;
		W.bMoving = false;
		W.bWantsToMove = true;
		W.AskAt = 0;
		W.Path.clear();
		W.Answer = {};
		W.Feet = At.Up(sim::Crowd::Hover);
		W.Velocity = {};
		W.bGrounded = true;
		W.FloorTop = At.Z;
		W.Size.Speed = Order.Speed;
		W.NextHelp = Time + 0.01 * (Slot % 10);
		Z.MovedFrom = W.Feet;
		if (How.On.PoolForgetsPoints) { Money.ForgetTarget(NumberOf(Slot)); }
		if (How.On.HordeNav)
		{
			horde::AgentSetup A;
			A.Position = ToHorde(At);
			A.Radius = static_cast<float>(W.Size.Radius);
			A.MaxSpeed = static_cast<float>(W.Size.Speed);
			Z.Agent = Horde.AddAgent(A);
		}
		crowd::CharacterInput In;
		In.Position = ToBudget(At.Up(90));
		Z.Budgeted = How.On.CrowdBudget ? Budget.Add(In) : crowd::CharacterId{};
		++Out.Spawned;
		Out.SpawnedBehindDoors += Place.Spawns[static_cast<std::size_t>(Order.Point - 1)].Zone > 0;
		if (Order.Tier < rounds::SpawnTier::Visible && InView(At)) { ++Out.SeenAppearing; }
		return true;
	}
	/** Independent of the lines that the director tests: any part of the body, within the view of a player. */
	bool InView(const Vec& Feet) const
	{
		for (int I = 0; I < MostPlayers; ++I)
		{
			if (!Fights(I) && Players[I].State != rounds::PlayerCondition::Down) { continue; }
			const Vec To = Feet.Up(100) - EyeOf(I);
			if (To.Unit2().Dot2(Direction(Players[I].Yaw)) < 0.6) { continue; }
			for (const double Height : {30.0, 80.0, 120.0, 165.0}) { if (World.Map.SightClear(EyeOf(I), Feet.Up(Height))) { return true; } }
		}
		return false;
	}
	/** Everybody lets go, in any order. Killer is negative when it was not killed. */
	void Die(int Slot, int Killer)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		sim::Walker& W = Body(Slot);
		int Order[5] = {0, 1, 2, 3, 4};
		for (int I = 4; I > 0; --I) { std::swap(Order[I], Order[Random.Below(I + 1)]); }
		for (const int What : Order)
		{
			if (What == 0 && Killer >= 0) { Out.WrongCounts += !Rounds.EnemyKilled(Z.Id, static_cast<rounds::PlayerId>(Killer + 1), ToRounds(W.Feet), *this); }
			if (What == 1 && Killer >= 0) 
			{
				const arena::Points Paid = Money.ReportKill(Players[Killer].Buyer, NumberOf(Slot), "", Time);
				Out.WrongPoints += Paid != 60;
				Players[Killer].Points += Paid;
			}
			if (What == 2 && How.On.DeadLeaveHorde) { Horde.RemoveAgent(Z.Agent); }
			if (What == 3) { LetGo(Slot); }
			if (What == 4) { Budget.Remove(Z.Budgeted); }
		}
		EndBlock(Slot);
		Out.Kills += Killer >= 0;
		Z.bAlive = false;
		W.bArrived = true;
		W.Feet = {-5000.0 - 200 * Slot, 500, 0};
	}
	/** SetPaused of AntiStuck, or its EndPlay. */
	void LetGo(int Slot)
	{
		Body(Slot).Helper.Reset();
		Body(Slot).Order = {};
		Body(Slot).bLent = false;
		TellHorde(Slot);
	}
	void TellHorde(int Slot)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		const bool bLent = Body(Slot).bLent;
		if (Z.bToldHorde != bLent)
		{
			Z.bToldHorde = bLent;
			if (bLent ? How.On.HordeIsTold : How.On.HordeGetsBack) { Horde.LendAgent(Z.Agent, bLent); }
			else if (!bLent && How.On.HordeIsTold && Z.bAlive) { ++Out.LeftLent; }
		}
	}
	int PreyOf(int Slot)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		const Vec Here = Body(Slot).Feet;
		Z.Prey = -1;
		double Best = 1e18;
		const horde::Id Goal = How.On.HordeNav ? Horde.GoalOf(Z.Agent) : 0;
		for (int I = 0; I < MostPlayers; ++I)
		{
			const double D = (World.Walkers[static_cast<std::size_t>(I)].Feet - Here).Length();
			if (Fights(I) && (How.On.HordeNav ? Players[I].Goal == Goal : D < Best)) { Best = D; Z.Prey = I; }
		}
		return Z.Prey;
	}
	/** The game's own part: it attacks whom it can reach, and stands still meanwhile. Runs at the rate of the AI. */
	void Attack(int Slot)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		const Vec Here = Body(Slot).Feet;
		const auto Reaches = [&](int I)
		{
			const Vec To = World.Walkers[static_cast<std::size_t>(I)].Feet - Here;
			return Fights(I) && To.Length2() < 165 && std::fabs(To.Z) < 100;
		};
		if (Z.HitAt >= 0 && Time >= Z.HitAt)
		{
			Z.HitAt = -1;
			if (Z.Prey >= 0 && Reaches(Z.Prey) && Random.Below(100) < 16)
			{
				Player& P = Players[Z.Prey];
				P.Health -= 12;
				P.HurtAt = Time;
				Rounds.ReportDamage(static_cast<rounds::PlayerId>(Z.Prey + 1), 0.12);
				Rounds.ReportEnemyActivity(Z.Id);
				if (P.Health <= 0) { P.DownAt = Time; ++Out.Downs; SetState(Z.Prey, rounds::PlayerCondition::Down); }
			}
		}
		if (Time < Z.HeldUntil) { return; }
		const int Prey = PreyOf(Slot);
		const bool bAttack = Prey >= 0 && Reaches(Prey);
		if (bAttack) { Z.HitAt = Time + 0.4; Z.HeldUntil = Time + 0.9; }
		if (How.On.HordeNav) { Horde.HoldAgent(Z.Agent, bAttack); } // SetHeld
		Body(Slot).bWantsToMove = !bAttack && Prey >= 0;
	}
	/** Who steers it, and where to. */
	Vec Asked(int Slot, double Dt)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		sim::Walker& W = Body(Slot);
		if (Z.Prey >= 0) { W.Goal = World.Walkers[static_cast<std::size_t>(Z.Prey)].Feet; }
		if (!How.On.HordeNav) { return World.Follow(W, Dt).V; }
		horde::Vec2 Velocity;
		horde::Vec3 Next;
		float Remaining = 0;
		W.Answer.bWants = How.On.AntiStuckAsksHorde && Horde.WantedMove(Z.Agent, Velocity, Next, Remaining);
		W.Answer.Velocity = {Velocity.X, Velocity.Y, 0};
		W.Answer.Next = {Next.X, Next.Y, Next.Z};
		W.Answer.Remaining = Remaining;
		return W.Answer.bWants ? W.Answer.Velocity : Vec{};
	}
	void TickZombie(int Slot, double Dt)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		sim::Walker& W = Body(Slot);
		if (Z.ThinkTick.Run(Time, Dt) >= 0) { Attack(Slot); }
		const Vec Desired = Asked(Slot, Dt);
		if (!How.On.HordeNav && Desired.Length2() > 0.01) { Z.Requested = Desired; Z.bRequested = true; }
		if (W.bHelped && (Time >= W.NextHelp || W.Helper.IsRecovering()))
		{
			World.Help(WalkerOf(Slot), How.On.HordeNav ? Desired : Desired.Unit2() * W.Size.Speed);
			TellHorde(Slot);
			using Kind = rescue::Command::Kind;
			if (W.Order.What == Kind::Steer) { Z.Requested = W.Order.Velocity; Z.bRequested = true; }
			if (W.Order.What == Kind::Hold) { Z.Requested = {}; Z.bRequested = true; }
			if (W.Order.What == Kind::Launch) { W.Velocity = W.Order.Velocity; W.bGrounded = false; W.Order.What = Kind::Fly; }
		}
		Z.FreedFrames = W.Helper.IsRecovering() ? Z.FreedFrames + 1 : 0;
		const double Step = Z.MoveTick.Run(Time, Dt);
		Out.SlowWhileFreed += Z.FreedFrames > 3 && Step > 1.5 * Dt;
		++ZombieFrames;
		if (Step < 0) { return; }
		++Moves;
		++SecondMoves;
		const double StepHeight = W.Order.StepHeight > 0 ? W.Order.StepHeight : W.Size.StepHeight;
		for (double Left = std::min(Step, 0.4); Left > 1e-9; Left -= 0.05)
		{
			if (W.Order.What == rescue::Command::Kind::Fly && !W.bGrounded) { W.Velocity.X = W.Order.Velocity.X; W.Velocity.Y = W.Order.Velocity.Y; }
			World.MoveOne(WalkerOf(Slot), {Z.bRequested ? Z.Requested : Vec{}}, W.Order.bThroughCharacters, StepHeight, std::min(Left, 0.05));
		}
		Z.bRequested = false; // A request lasts for one movement tick.
	}

	// ------------------------------------------------ the systems
	void TickBudget(double Dt)
	{
		if (!How.On.CrowdBudget) { return; }
		for (int S = 0; S < Slots; ++S)
		{
			const Zombie& Z = Zombies[static_cast<std::size_t>(S)];
			if (!Z.bAlive) { continue; }
			const sim::Walker& W = Body(S);
			crowd::CharacterInput In;
			In.Position = ToBudget(W.Feet.Up(90));
			In.Velocity = ToBudget(W.Velocity);
			In.InCombat = Time < Z.HurtUntil || Time < Z.HeldUntil;
			In.Channels = 1 << int(crowd::Standard::Ai) | 1 << int(crowd::Standard::Movement) | 1 << int(crowd::Standard::Network);
			const bool bBest = !W.bGrounded || (How.On.FullRateWhileFreed && W.bHelped && W.Helper.IsRecovering());
			In.BestLevelChannels = bBest ? 1 << int(crowd::Standard::Movement) : 0;
			Budget.Update(Z.Budgeted, In);
		}
		std::vector<crowd::Viewer> Viewers;
		for (int I = 0; I < MostPlayers; ++I)
		{
			if (Players[I].State == rounds::PlayerCondition::Absent) { continue; }
			crowd::Viewer V;
			V.Id = static_cast<std::uint32_t>(I);
			V.Local = false; // A dedicated server.
			V.Eye = ToBudget(EyeOf(I));
			V.Forward = ToBudget(Direction(Players[I].Yaw));
			V.Body = ToBudget(EyeOf(I).Up(-70));
			Viewers.push_back(V);
		}
		Budget.SetViewers(Viewers);
		Budget.Tick(Dt);
		crowd::SightTest Tests[24];
		const int Num = Budget.PickSightTests(Tests);
		for (int T = 0; T < Num; ++T)
		{
			for (int S = 0; S < Slots; ++S)
			{
				if (Zombies[static_cast<std::size_t>(S)].bAlive && Zombies[static_cast<std::size_t>(S)].Budgeted == Tests[T].Who)
				{
					Budget.SetOccluded(Tests[T], !World.Map.SightClear(EyeOf(static_cast<int>(Tests[T].Viewer)), Body(S).Feet.Up(130)));
				}
			}
		}
		for (int S = 0; S < Slots; ++S)
		{
			Zombie& Z = Zombies[static_cast<std::size_t>(S)];
			if (!Z.bAlive) { continue; }
			const float Spread = static_cast<float>(S * 377 % 610) / 610.f;
			const auto Limit = [&](crowd::Standard Channel, crowd::TickLimiter& L, EngineTick& T)
			{
				const int C = static_cast<int>(Channel);
				const float Interval = Budget.GetConfig().Channels[static_cast<std::size_t>(C)].Levels[static_cast<std::size_t>(Budget.LevelOf(Z.Budgeted, C))].Interval;
				crowd::TickChange Change;
				if (L.Step(Time, static_cast<float>(Dt), true, T.Interval, Interval, Spread, Change)) { T.Apply(Change, Dt); }
			};
			Limit(crowd::Standard::Movement, Z.MoveLimit, Z.MoveTick);
			Limit(crowd::Standard::Ai, Z.ThinkLimit, Z.ThinkTick);
		}
		Budget.EndFrame(3);
		const crowd::ChannelReport Report = Budget.Report(static_cast<int>(crowd::Standard::Movement));
		PlannedMs += Report.PlannedMs;
		++PlannedFrames;
		Out.OverBudget += !Report.Overcommitted && Report.PlannedMs > 1.01 * Report.AllowedMs;
	}
	double ClosestPlayer(const Vec& At) const
	{
		double Best = 1e18;
		for (int I = 0; I < MostPlayers; ++I) { if (Fights(I)) { Best = std::min(Best, (World.Walkers[static_cast<std::size_t>(I)].Feet - At).Length()); } }
		return Best;
	}
	void TickRounds(double Dt)
	{
		for (int I = 0; I < MostPlayers; ++I) { if (Players[I].bPlays) { SendView(I); } }
		for (int S = 0; S < Slots; ++S)
		{
			const Zombie& Z = Zombies[static_cast<std::size_t>(S)];
			if (!Z.bAlive) { continue; }
			Rounds.SetEnemyPosition(Z.Id, ToRounds(Body(S).Feet));
			if (!How.On.DirectorKnowsWhy) { continue; }
			rounds::EnemySigns Signs;
			if (Rounds.GetStillSeconds(Z.Id) > 2)
			{
				horde::Vec2 V;
				horde::Vec3 Next;
				float Remaining = 0;
				Signs.bSteered = How.On.HordeNav;
				Signs.bWantsToMove = How.On.HordeNav && Horde.WantedMove(Z.Agent, V, Next, Remaining);
				Signs.Remaining = Remaining;
				Signs.bQueued = How.On.AntiStuck && Body(S).Helper.GetMotion() == rescue::Motion::Queued;
				Signs.bWatched = How.On.AntiStuck;
				Signs.bBeingFreed = How.On.AntiStuck && Body(S).Helper.IsRecovering();
				Signs.bGivenUp = How.On.AntiStuck && Body(S).Helper.HasGivenUp();
			}
			Rounds.SetStandReason(Z.Id, rounds::ReasonFrom(Signs));
		}
		Rounds.Tick(Dt, *this);
		rounds::Event E;
		while (Rounds.PopEvent(E)) { Handle(E); }
		if (Rounds.GetPhase() == rounds::RoundPhase::Active)
		{
			const double Lasted = Time - RoundAt;
			Out.EndlessRounds += Lasted > 600 && Lasted - Dt <= 600;
			Out.LongestRound = std::max(Out.LongestRound, Lasted);
		}
	}
	void Handle(const rounds::Event& E)
	{
		switch (E.Type)
		{
		case rounds::EventType::RoundStarted:
			RoundAt = Time;
			Money.StartRound(E.Round, Time);
			// Some leave, and some come back.
			for (int I = 0; I < How.Players; ++I)
			{
				if (I > 0 && Players[I].bPlays && Random.Below(12) == 0) { Leave(I); Players[I].BackAt = Time + Random.In(20, 90); }
			}
			break;
		case rounds::EventType::RoundEnded:
			for (int I = 0; I < MostPlayers; ++I)
			{
				if (Players[I].bPlays && !Fights(I)) { Players[I].Health = 100; SetState(I, rounds::PlayerCondition::Fighting); }
			}
			break;
		case rounds::EventType::SpawnEnemy:
			if (Spawn(E)) { Rounds.ConfirmSpawn(E.Enemy); }
			else { Rounds.SpawnFailed(E.Enemy); }
			break;
		case rounds::EventType::RemoveEnemy:
			for (int S = 0; S < Slots; ++S)
			{
				if (Zombies[static_cast<std::size_t>(S)].bAlive && Zombies[static_cast<std::size_t>(S)].Id == E.Enemy) { NoteReplaced(S); Die(S, -1); }
			}
			break;
		default: break;
		}
	}
	void TickHorde(double Dt)
	{
		if (!How.On.HordeNav) { return; }
		for (int I = 0; I < MostPlayers; ++I) { if (Players[I].Goal) { Horde.MoveGoal(Players[I].Goal, ToHorde(World.Walkers[static_cast<std::size_t>(I)].Feet)); } }
		for (int S = 0; S < Slots; ++S)
		{
			const Zombie& Z = Zombies[static_cast<std::size_t>(S)];
			if (!Z.bAlive) { continue; }
			const sim::Walker& W = Body(S);
			Horde.MoveAgent(Z.Agent, ToHorde(W.Feet), {static_cast<float>(W.Velocity.X), static_cast<float>(W.Velocity.Y)});
			Horde.SetSpeed(Z.Agent, static_cast<float>(W.Size.Speed), Z.MoveTick.Interval);
		}
		Horde.Tick(static_cast<float>(Dt), 6000);
		for (int S = 0; S < Slots; ++S)
		{
			Zombie& Z = Zombies[static_cast<std::size_t>(S)];
			if (!Z.bAlive || (Z.bToldHorde && How.On.HordeIsTold)) { continue; }
			const horde::Vec2 V = Horde.Velocity(Z.Agent);
			if (V.LengthSq() > 1e-4f) // The engine ignores a request of zero.
			{
				Z.Requested = {V.X, V.Y, 0};
				Z.bRequested = true;
				Out.MovedByTwo += Body(S).bLent;
			}
		}
	}
	/** The one place in the game that connects doors: OnDoorChanged and OnZoneReached of ArenaEconomy. */
	void TickDoors()
	{
		Money.Advance(Time);
		arena::Events Happened;
		Money.TakeEvents(Happened);
		for (const arena::Event& E : Happened)
		{
			if (E.Kind == arena::EventKind::ZoneReached && How.On.DoorTellsDirector)
			{
				for (const char* Zone : {"west", "east"})
				{
					if (Money.GetRules().Find(arena::Reading::Reachable, Zone) == E.Index) { Rounds.SetZoneOpen(ZoneNumber(Zone), true); }
				}
			}
			if (E.Kind != arena::EventKind::DoorOpened) { continue; }
			for (std::size_t D = 0; D < Place.Doors.size(); ++D)
			{
				if (Money.GetRules().Find(arena::Reading::Open, Place.Doors[D].Id) != E.Index) { continue; }
				++Out.Doors;
				sim::Box& Leaf = World.Map.Boxes[Place.Doors[D].Box];
				Leaf.Bottom = -20; // Down into the floor, and out of the way.
				Leaf.Top = -10;
				CutNavmesh(D, false);
				if (How.On.HordeNav && How.On.DoorTellsHorde) { Horde.UpdateGate(Gates[D], true); }
			}
		}
	}

	// ------------------------------------------------ the truth
	void EndBlock(int Slot)
	{
		Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		const double Lasted = Z.Blocked;
		if (Lasted >= 3) { ++Out.StuckOften; Out.StuckSeconds += Lasted; }
		if (Lasted >= 8 && How.bVerbose) { std::printf("%.1f held %.1f s by %s at %.0f %.0f %.0f, ", Time, Lasted, Z.HeldBy.c_str(), Z.BlockedFrom.X, Z.BlockedFrom.Y, Z.BlockedFrom.Z); Describe(Slot, ""); }
		Out.LongestStuck = std::max(Out.LongestStuck, Lasted);
		Z.Blocked = 0;
	}
	/** Something solid is right in front of it, on the way that it is told to go. */
	bool IsSolidAhead(int Slot)
	{
		const sim::Walker& W = Body(Slot);
		Vec To;
		if (How.On.HordeNav) { const horde::Vec3 H = Horde.Heading(Zombies[static_cast<std::size_t>(Slot)].Agent); To = Vec{H.X, H.Y, H.Z} - W.Feet; }
		else if (W.bMoving && W.Index < W.Path.size()) { To = W.Path[W.Index] - W.Feet; }
		Vec Normal;
		int Box = -1;
		// Lifted by what it can step on, so that stairs are no obstacle.
		const double Lift = W.Size.StepHeight + 1;
		const double T = World.SweepAll(WalkerOf(Slot), W.Feet.Up(Lift), To.Unit2() * 12, W.Size.Radius - 1, W.Size.Height - Lift - 1, false, Normal, Box);
		const bool bHeld = To.Length2() > 1 && T <= 1 && Normal.Dot2(To.Unit2()) < -0.4; // Not only along it.
		if (bHeld && Zombies[static_cast<std::size_t>(Slot)].Blocked <= 0) { Zombies[static_cast<std::size_t>(Slot)].HeldBy = World.Map.Boxes[static_cast<std::size_t>(Box)].Name; }
		return bHeld;
	}
	void CheckTruth()
	{
		for (int S = 0; S < Slots; ++S)
		{
			Zombie& Z = Zombies[static_cast<std::size_t>(S)];
			if (!Z.bAlive) { continue; }
			const sim::Walker& W = Body(S);
			const double Prey = ClosestPlayer(W.Feet);
			if (Prey < 300)
			{
				if (!Z.bReached) { Out.ArrivalSeconds += Time - Z.Born; ++Out.Arrivals; }
				Z.bReached = true;
			}
			if (Prey < 1000 || Prey > 1e17) { Z.NearAt = Time; }
			if ((W.Feet - Z.MovedFrom).Length() > 120) { Z.MovedFrom = W.Feet; Z.MovedAt = Time; Z.Waited = 0; }
			Z.GaveUpAt = W.Helper.HasGivenUp() ? Time : Z.GaveUpAt;
			for (int I = 0; I < MostPlayers; ++I)
			{
				const Vec Way = World.Walkers[static_cast<std::size_t>(I)].Feet - W.Feet;
				Out.OverDowned += Players[I].State == rounds::PlayerCondition::Down && Way.Length2() < 40 && std::fabs(Way.Z) < 60;
			}
			horde::Vec2 V;
			horde::Vec3 Next;
			float Remaining;
			const horde::AgentState State = How.On.HordeNav ? Horde.State(Z.Agent) : horde::AgentState::Idle;
			const bool bLost = State == horde::AgentState::NoRoute || State == horde::AgentState::OutOfReach;
			for (int I = 0; bLost && I < MostPlayers; ++I)
			{
				// Players who stand on a railing or a crate are out of reach for a reason.
				const Vec There = World.Walkers[static_cast<std::size_t>(I)].Feet;
				if (Fights(I) && Ways.NearestSurface(There, 30, 40) >= 0 && CanWalk(W.Feet, There)) { Z.NoWay += 0.1; break; }
			}
			Out.NoWaySeconds += Z.NoWay > 1; // It takes a moment to think of a new way.
			Z.NoWay = bLost && Z.NoWay <= 1 ? Z.NoWay : 0;
			const bool bWalks = How.On.HordeNav ? Horde.WantedMove(Z.Agent, V, Next, Remaining) : W.bMoving;
			// Path following does not say why it stands. Whoever has nothing solid ahead waits for others.
			Z.Waited += !bLost && !(How.On.HordeNav ? bWalks : Z.Blocked > 0) ? 0.1 : 0;
			if (How.bVerbose && Time - Z.MovedAt > 12 && int(Time * 10) % 20 == 0 && Prey > 300 && Prey < 1e17)
			{
				std::printf("%.1f ", Time); Describe(S, "slow");
				for (int T = 0; T < Slots; ++T) { if (T != S && Zombies[static_cast<std::size_t>(T)].bAlive && (Body(T).Feet - W.Feet).Length() < 90) { Describe(T, "      near"); } }
			}
			Out.LongestIdle = std::max(Out.LongestIdle, Time - std::max(Z.MovedAt, Z.NearAt));
			const bool bBlocked = bWalks && Prey > 200 && Prey < 1e17 && Time >= Z.HeldUntil && IsSolidAhead(S);
			if (Z.Blocked > 0 && (W.Feet - Z.BlockedFrom).Length() > 60) { EndBlock(S); }
			if (bBlocked && W.Velocity.Length2() < 0.3 * W.Size.Speed)
			{
				Z.BlockedFrom = Z.Blocked > 0 ? Z.BlockedFrom : W.Feet;
				Z.Blocked += 0.1;
			}
		}
	}
	void Describe(int Slot, const char* Lead)
	{
		const Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		const sim::Walker& W = Body(Slot);
		horde::Vec2 V;
		horde::Vec3 Next = How.On.HordeNav ? Horde.Heading(Z.Agent) : horde::Vec3{};
		float Remaining = 0;
		const bool bWants = How.On.HordeNav && Horde.WantedMove(Z.Agent, V, Next, Remaining);
		const horde::Vec2 Told = How.On.HordeNav ? Horde.Velocity(Z.Agent) : horde::Vec2{};
		std::printf("%s zombie %d at %.0f %.0f %.0f, speed %.0f of %.0f, prey %d, heads for %.0f %.0f %.0f at %.0f %.0f (%s), horde state %d, stood %.1f s, blocked %.1f s, still %.0f, %s %s %s\n",
			Lead, Slot, W.Feet.X, W.Feet.Y, W.Feet.Z, W.Velocity.Length2(), W.Size.Speed, Z.Prey, double(Next.X), double(Next.Y), double(Next.Z), double(Told.X), double(Told.Y), bWants ? "wants" : "waits",
			How.On.HordeNav ? int(Horde.State(Z.Agent)) : -1, Time - Z.MovedAt, Z.Blocked, Rounds.GetStillSeconds(Z.Id), rescue::NameOf(W.Helper.GetMotion()),
			W.Helper.IsRecovering() ? "recovering" : W.Helper.HasGivenUp() ? "given up" : "", rescue::NameOf(W.Helper.GetCause()));
	}
	void NoteReplaced(int Slot)
	{
		const Zombie& Z = Zombies[static_cast<std::size_t>(Slot)];
		const sim::Walker& W = Body(Slot);
		++Out.Replaced;
		Out.ReplacedInView += InView(W.Feet);
		// Without a way, asked to walk for long without getting anywhere, whatever holds it, or given up in this place a moment ago.
		const bool bStuck = Time - Z.MovedAt - Z.Waited > 12 || Z.GaveUpAt > std::max(Z.MovedAt, Time - 10);
		Out.WorkingReplaced += !bStuck;
		if (How.bVerbose)
		{
			std::printf("  %.1f s, round %d: replaced %s zombie at %.0f %.0f %.0f, stood %.0f s of which %.0f waiting, given up %.0f s ago, player %.0f cm away, horde state %d, motion %s\n", Time, Rounds.GetRound(), bStuck ? "a stuck" : "A WORKING",
				W.Feet.X, W.Feet.Y, W.Feet.Z, Time - Z.MovedAt, Z.Waited, Time - Z.GaveUpAt, ClosestPlayer(W.Feet), How.On.HordeNav ? int(Horde.State(Z.Agent)) : -1, rescue::NameOf(W.Helper.GetMotion()));
			Describe(Slot, "   ");
			for (int S = 0; S < Slots; ++S)
			{
				if (S != Slot && Zombies[static_cast<std::size_t>(S)].bAlive && (Body(S).Feet - W.Feet).Length() < 130) { Describe(S, "      near"); }
			}
		}
	}
	void CheckCounts()
	{
		int Alive = 0;
		for (int S = 0; S < Slots; ++S)
		{
			const Zombie& Z = Zombies[static_cast<std::size_t>(S)];
			Alive += Z.bAlive;
			if (Z.bAlive) { Mix(static_cast<std::uint64_t>(static_cast<std::int64_t>(Body(S).Feet.X * 64)) + static_cast<std::uint64_t>(static_cast<std::int64_t>(Body(S).Feet.Y * 64)) * 7919); }
		}
		Out.MostAlive = std::max(Out.MostAlive, Alive);
		Out.WrongCounts += Rounds.GetLedger().Alive != Alive || !Rounds.IsConsistent();
		Out.WrongCounts += How.On.HordeNav && Horde.AgentCount() != Alive;
		Out.WrongCounts += How.On.CrowdBudget && Budget.Num() != Alive;
		for (int I = 0; I < MostPlayers; ++I)
		{
			if (!Players[I].bPlays) { continue; }
			Out.WrongPoints += Money.GetLedger().Balance(Players[I].Buyer) != Players[I].Points;
			Mix(static_cast<std::uint64_t>(Players[I].Points));
		}
		// What the ticks that really happened in this second cost, against what was planned.
		const double Planned = PlannedMs / std::max(1, PlannedFrames), Ms = Budget.GetConfig().Channels[static_cast<std::size_t>(crowd::Standard::Movement)].UpdateMs;
		Out.OverBudget += How.On.CrowdBudget && double(SecondMoves) * Ms / std::max(1, PlannedFrames) > 1.25 * Planned + 0.2;
		PlannedMs = PlannedFrames = 0;
		SecondMoves = 0;
	}

	void Step(double Dt)
	{
		Time += Dt;
		World.Time = Time;
		World.MostSpent = std::max(World.MostSpent, World.Spent);
		World.Spent = 0;
		World.IndexWalkers();
		World.Players.clear();
		for (int I = 0; I < MostPlayers; ++I)
		{
			if (Players[I].BackAt < Time) { Join(I); }
			if (Players[I].bPlays) { World.Players.push_back(EyeOf(I)); }
		}

		TickBudget(Dt); // Before the actors.
		for (int I = 0; I < MostPlayers; ++I) { if (Players[I].bPlays) { MovePlayer(I, Dt); } }
		for (int S = 0; S < Slots; ++S)
		{
			if (!Zombies[static_cast<std::size_t>(S)].bAlive) { continue; }
			Out.ZombieSeconds += Dt;
			TickZombie(S, Dt);
		}
		if (Time >= NextRounds)
		{
			TickRounds(std::min(0.1 + Time - NextRounds, 1.0));
			NextRounds = Time + 0.1;
		}
		for (int I = 0; I < MostPlayers; ++I) { if (Players[I].bPlays) { Fight(I, Dt); } }
		TickDoors();
		TickHorde(Dt); // World subsystems tick after the actors, for the next frame.
		if (Time >= NextTruth) { NextTruth = Time + 0.1; CheckTruth(); }
		if (Time >= NextCount) { NextCount = Time + 1; CheckCounts(); }
	}
};
}
