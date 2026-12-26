// A few agents of one side on a small map, with enemies that go where the test puts them.
#pragma once

#include "Arena.h"

#include <algorithm>
#include <atomic>
#include <thread>

namespace arena
{
/** Agents only move when Run is told to let them walk. */
struct Stage
{
	explicit Stage(const std::vector<std::string>& Rows, BattleSettings Options = {}) : Ground(Arena::Parse(Rows)), Side(Options)
	{
		Side.Map() = Ground.Read();
	}
	explicit Stage(const Arena& InGround, BattleSettings Options = {}) : Ground(InGround), Side(Options) { Side.Map() = Ground.Read(); }

	AgentId Add(int X, int Y, const Vec3& Facing = {1.0, 0.0, 0.0}, const Archetype& Kind = Archetype::Soldier(), int SquadId = 0)
	{
		AgentInput Input;
		Input.Position = Arena::At(X, Y);
		Input.Facing = Facing;
		const AgentId Id = Side.AddAgent(Side.AddArchetype(Kind), SquadId, Input);
		Inputs.push_back({Id, Input});
		return Id;
	}
	void Enemy(EnemyId Id, int X, int Y) { Side.SetEnemy(Id, {Arena::At(X, Y), {}, 180.0}); }
	void Run(double Seconds, bool bWalk = false)
	{
		for (const double End = Time + Seconds; Time < End - 1.0e-9;)
		{
			Time += 0.05;
			Side.Step(Time, Ground);
			for (auto& [Id, Input] : Inputs)
			{
				const Order* Now = Side.GetOrder(Id);
				if (!bWalk || !Now) { continue; }
				const Vec3 Left = Now->bMove ? Now->Destination - Input.Position : Vec3{};
				Input.Position = Input.Position + Left * std::min(1.0, 450.0 * 0.05 / std::max(1.0, Length(Left)));
				const Vec3 Look = FlatDirection(Now->LookAt - Input.Position);
				Input.Facing = Look == Vec3{} ? Input.Facing : Look;
				Side.SetAgent(Id, Input);
			}
		}
	}
	/** Seconds until the agent sees the enemy, at most Limit. */
	double TimeToSee(AgentId Who, EnemyId Foe, double Limit)
	{
		const double Start = Time;
		while (Time - Start < Limit && !Sees(Who, Foe)) { Run(0.05); }
		return Time - Start;
	}
	const Belief* Mind(AgentId Who, EnemyId Foe) const { return Side.View(Who).Mind->Find(Foe); }
	bool Sees(AgentId Who, EnemyId Foe) const { const Belief* Known = Mind(Who, Foe); return Known && Known->bVisible; }

	Arena Ground;
	Battle Side;
	double Time = 0.0;
	std::vector<std::pair<AgentId, AgentInput>> Inputs;
};

/** Independent experiments on several threads. */
template <class Fn>
void ForEachInParallel(int Count, Fn&& Do)
{
	std::atomic<int> Next{0};
	const auto Work = [&] { for (int I = Next++; I < Count; I = Next++) { Do(I); } };
	std::thread Second(Work);
	std::thread Third(Work);
	Work();
	Second.join();
	Third.join();
}

inline int CountOf(const std::vector<Callout>& Said, CalloutKind Kind)
{
	return int(std::count_if(Said.begin(), Said.end(), [&](const Callout& Each) { return Each.Kind == Kind; }));
}
}
