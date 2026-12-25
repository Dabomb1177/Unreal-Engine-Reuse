// A small game played against the director: simple players, enemies that walk and bite, and a host that misbehaves.
#pragma once

#include "Core/RoundDirectorCore.h"
#include "coretest.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

using namespace reuse::rounddirector;

struct SimPlayer
{
	PlayerId Id = 0;
	/** 0 misses and stands in the way, 1 rarely gets hit. */
	double Skill = 0.5;
	bool bImmortal = false;
	/** Never fights, never comes close. */
	bool bHides = false;
	/** Runs in circles with a horde behind and does not shoot. */
	bool bKites = false;
	PlayerCondition Condition = PlayerCondition::Fighting;
	Vec3 Position, Goal, Velocity;
	double Yaw = 0;
	double Health = 1;
	double Since = 0;
	double Aim = 0;
	double Ammo = 1;
};

struct SimEnemy
{
	Vec3 Position;
	double Shots = 1;
	double Speed = 100;
	int Archetype = 0;
	bool bFrozen = false;
	bool bVanished = false;
};

struct Faults
{
	double Vanish = 0, Fall = 0, Freeze = 0, RefuseSpawn = 0, IgnoreSpawn = 0;
	/** Chance per second that somebody joins, leaves, rejoins or changes state. */
	double Churn = 0;
};

struct MatchSim : WorldQuery
{
	Director D;
	RandomStream Random;
	std::vector<SimPlayer> Players;
	std::map<EnemyId, SimEnemy> Enemies;
	std::map<PointId, SpawnPoint> Points;
	std::set<PointId> Unreachable;
	/** This player stands where no path leads. */
	PlayerId Island = 0;
	Faults Fault;
	double Size = 5000;
	double Time = 0;
	/** Share of places hidden from any given player. */
	double Cover = 0.6;
	bool bCanCollect = true;
	int ShotsToKill = 3;

	int Spawns = 0, Kills = 0, Losses = 0, RoundsEnded = 0, GamesOver = 0, Drops = 0, Starved = 0, Removed = 0;
	int BadSpawns = 0, OverLimit = 0, Inconsistent = 0, Mismatched = 0;
	int Tiers[4] = {};
	std::set<int> ChurnPhases;
	std::vector<Event> Log;
	bool bKeepLog = false;
	double RoundSeconds = 0, LongestRound = 0;
	std::uint64_t PathQueries = 0, SightQueries = 0;

	explicit MatchSim(std::uint64_t Seed) : Random(Seed, 77) {}

	Vec3 Anywhere() { return {Random.Unit() * Size, Random.Unit() * Size, 0}; }

	void AddPoints(int Count)
	{
		for (int i = 0; i < Count; ++i)
		{
			SpawnPoint P;
			P.Id = Random.Next();
			P.Position = Anywhere();
			Points[P.Id] = P;
			D.Points().Add(P);
		}
	}
	SimPlayer& AddPlayer(double Skill)
	{
		SimPlayer P;
		P.Id = 1000 + Players.size();
		P.Skill = Skill;
		P.Position = P.Goal = Anywhere();
		Players.push_back(P);
		D.SetPlayer(P.Id, P.Condition);
		return Players.back();
	}
	SimPlayer* Find(PlayerId Id)
	{
		for (SimPlayer& P : Players)
		{
			if (P.Id == Id) return &P;
		}
		return nullptr;
	}
	void Set(SimPlayer& P, PlayerCondition Condition)
	{
		P.Condition = Condition;
		P.Since = Time;
		D.SetPlayer(P.Id, Condition);
	}

	double PathDistance(const SpawnPoint& Point, PlayerId Player) override
	{
		++PathQueries;
		const SimPlayer* P = Find(Player);
		return !P || Player == Island || Unreachable.count(Point.Id) ? -1 : 1.15 * Distance(Point.Position, P->Position);
	}
	bool Sees(const SimPlayer& P, const Vec3& At) const
	{
		const auto Cell = [](double V) { return std::uint64_t(std::int64_t(std::floor(V / 500)) + 1000); };
		return RandomStream::ToUnit(RandomStream::Mix(Cell(At.X) * 7919 + Cell(At.Y) + 104729 *
			(Cell(P.Position.X) * 7919 + Cell(P.Position.Y)))) >= Cover;
	}
	bool HasLineOfSight(PlayerId Player, const Vec3& At) override
	{
		++SightQueries;
		const SimPlayer* P = Find(Player);
		return P && Sees(*P, At);
	}
	bool CanCollect(PlayerId, const Vec3&) override { return bCanCollect; }

	void SendViews()
	{
		for (SimPlayer& P : Players)
		{
			PlayerView View;
			View.Position = P.Position;
			View.Eye = {P.Position.X, P.Position.Y, 160};
			View.Forward = {std::cos(P.Yaw), std::sin(P.Yaw), 0};
			View.Velocity = P.Velocity;
			D.SetPlayerView(P.Id, View);
			D.SetPlayerAmmo(P.Id, P.Ammo);
		}
	}

	void Handle(const Event& E)
	{
		if (bKeepLog) Log.push_back(E);
		switch (E.Type)
		{
		case EventType::RoundStarted: RoundSeconds = 0; break;
		case EventType::RoundEnded:
			++RoundsEnded;
			for (SimPlayer& P : Players)
			{
				if (E.bWon && P.Condition == PlayerCondition::Dead) { P.Health = 1; Set(P, PlayerCondition::Fighting); }
			}
			break;
		case EventType::SpawnEnemy:
		{
			++Tiers[int(E.Tier)];
			for (const SimPlayer& P : Players)
			{
				if (P.Condition != PlayerCondition::Fighting && P.Condition != PlayerCondition::Down) continue;
				Viewer V;
				V.Position = P.Position;
				V.Eye = {P.Position.X, P.Position.Y, 160};
				V.Forward = {std::cos(P.Yaw), std::sin(P.Yaw), 0};
				const SpawnTuning& Rules = D.GetTuning().Spawning;
				const bool bSeen = InViewCone(V, E.Position, Rules) && Sees(P, E.Position);
				BadSpawns += Distance(P.Position, E.Position) < Rules.MinDistance ||
					(bSeen && E.Tier != SpawnTier::Exposed &&
						(E.Tier != SpawnTier::Visible || Distance(V.Eye, E.Position) < Rules.VisibleMinDistance));
			}
			BadSpawns += Unreachable.count(E.Point) != 0 || !(E.Health >= 1) || !(E.Speed > 0);
			const double Roll = Random.Unit();
			if (Roll < Fault.RefuseSpawn) { D.SpawnFailed(E.Enemy); break; }
			if (Roll < Fault.RefuseSpawn + Fault.IgnoreSpawn) break;
			D.ConfirmSpawn(E.Enemy);
			++Spawns;
			SimEnemy Foe;
			Foe.Position = E.Position;
			Foe.Speed = E.Speed;
			Foe.Archetype = E.Archetype;
			Foe.Shots = ShotsToKill;
			Foe.bFrozen = Random.Unit() < Fault.Freeze;
			Enemies[E.Enemy] = Foe;
			break;
		}
		case EventType::RemoveEnemy: ++Removed; Enemies.erase(E.Enemy); break;
		case EventType::Drop: ++Drops; break;
		case EventType::Starved: ++Starved; break;
		case EventType::GameOver: ++GamesOver; break;
		}
	}

	void MovePlayers(double Dt)
	{
		for (SimPlayer& P : Players)
		{
			if (P.Condition == PlayerCondition::Down)
			{
				const bool bHelp = std::any_of(Players.begin(), Players.end(), [](const SimPlayer& Q)
					{ return Q.Condition == PlayerCondition::Fighting && Q.Skill > 0.3; });
				if (bHelp && Time - P.Since > 6) { P.Health = 1; Set(P, PlayerCondition::Fighting); }
				else if (Time - P.Since > 20) Set(P, PlayerCondition::Dead);
			}
			if (P.Condition != PlayerCondition::Fighting) { P.Velocity = Vec3(); continue; }
			const double Gap = Distance(P.Position, P.Goal);
			if (Gap < 100) P.Goal = Anywhere();
			else if (!P.bHides)
			{
				const double Speed = 350;
				P.Velocity = {(P.Goal.X - P.Position.X) / Gap * Speed, (P.Goal.Y - P.Position.Y) / Gap * Speed, 0};
				P.Position.X += P.Velocity.X * Dt;
				P.Position.Y += P.Velocity.Y * Dt;
			}
			P.Yaw += (Random.Unit() - 0.5) * 2 * Dt;
			P.Health = std::min(1.0, P.Health + 0.05 * Dt);
		}
	}

	void Fight(double Dt)
	{
		for (auto It = Enemies.begin(); It != Enemies.end();)
		{
			SimEnemy& Foe = It->second;
			if (Foe.bVanished) { ++It; continue; }
			if (Random.Unit() < Fault.Vanish * Dt) { Foe.bVanished = true; ++It; continue; }
			if (Random.Unit() < Fault.Fall * Dt)
			{
				Mismatched += !D.EnemyLost(It->first);
				++Losses;
				It = Enemies.erase(It);
				continue;
			}
			SimPlayer* Prey = nullptr;
			double Gap = 1e18;
			for (SimPlayer& P : Players)
			{
				if (P.Condition != PlayerCondition::Fighting || P.bHides) continue;
				const double G = Distance(P.Position, Foe.Position);
				if (G < Gap) { Gap = G; Prey = &P; }
			}
			if (Prey && !Foe.bFrozen && Gap > 100)
			{
				const double Step = std::min(Foe.Speed * Dt, Gap - 90);
				Foe.Position.X += (Prey->Position.X - Foe.Position.X) / Gap * Step;
				Foe.Position.Y += (Prey->Position.Y - Foe.Position.Y) / Gap * Step;
			}
			D.SetEnemyPosition(It->first, Foe.Position);
			if (Prey && Gap < 130 && Random.Unit() < Dt)
			{
				if (Random.Unit() < Prey->Skill) D.ReportNearMiss(Prey->Id);
				else
				{
					D.ReportDamage(Prey->Id, 0.2);
					D.ReportEnemyActivity(It->first);
					Prey->Health -= Prey->bImmortal ? 0 : 0.2;
					if (Prey->Health <= 0) Set(*Prey, PlayerCondition::Down);
				}
			}
			++It;
		}
		for (SimPlayer& P : Players)
		{
			if (P.Condition != PlayerCondition::Fighting || P.bHides || P.bKites) continue;
			P.Aim = std::min(P.Aim + Dt * (1 + 7 * P.Skill), 2.0);
			while (P.Aim >= 1)
			{
				P.Aim -= 1;
				auto Closest = Enemies.end();
				double Gap = 2500;
				for (auto It = Enemies.begin(); It != Enemies.end(); ++It)
				{
					const double G = Distance(P.Position, It->second.Position);
					if (!It->second.bVanished && G < Gap) { Gap = G; Closest = It; }
				}
				if (Closest == Enemies.end()) break;
				D.ReportEnemyActivity(Closest->first);
				if (--Closest->second.Shots <= 0)
				{
					Mismatched += !D.EnemyKilled(Closest->first, P.Id, Closest->second.Position, *this);
					Mismatched += D.EnemyKilled(Closest->first, P.Id, Closest->second.Position, *this); // Reported twice.
					++Kills;
					Enemies.erase(Closest);
				}
			}
		}
	}

	void Churn(double Dt)
	{
		if (Random.Unit() >= Fault.Churn * Dt) return;
		ChurnPhases.insert(int(D.GetPhase()));
		SimPlayer& P = Players[Random.Below(int(Players.size()))];
		const PlayerCondition To[] = {PlayerCondition::Absent, PlayerCondition::Fighting, PlayerCondition::Down,
			PlayerCondition::Dead, PlayerCondition::Spectating, PlayerCondition::Fighting};
		P.Health = 1;
		Set(P, To[Random.Below(6)]);
	}

	void Step(double Dt)
	{
		Time += Dt;
		RoundSeconds += Dt;
		MovePlayers(Dt);
		Churn(Dt);
		SendViews();
		D.Tick(Dt, *this);
		if (D.GetPhase() == RoundPhase::Active) LongestRound = std::max(LongestRound, RoundSeconds);
		const RoundLedger Before = D.GetLedger();
		OverLimit += Before.Pending > 0 && Before.Alive + Before.Pending > D.GetConcurrentLimit();
		OverLimit += Before.Alive + Before.Pending > D.GetTuning().MaxConcurrent;
		Event E;
		while (D.PopEvent(E)) Handle(E);
		Inconsistent += !D.IsConsistent();
		// The sim's own count of living enemies, kept without looking at the ledger.
		Mismatched += D.GetLedger().Alive != int(Enemies.size());
		Fight(Dt);
	}
};

inline void ExpectSound(const MatchSim& Sim)
{
	EXPECT_EQ(Sim.BadSpawns, 0);
	EXPECT_EQ(Sim.OverLimit, 0);
	EXPECT_EQ(Sim.Inconsistent, 0);
	EXPECT_EQ(Sim.Mismatched, 0);
}
