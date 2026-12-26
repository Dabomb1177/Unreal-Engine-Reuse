// A small shooter on a grid: walls, low cover, line of sight, bullets, suppression and noise.
#pragma once

#include "Core/TacticalBattle.h"

#include <memory>

namespace arena
{
using namespace reuse::tacticalai;

#if defined(__SANITIZE_ADDRESS__)
inline constexpr bool Sanitized = true;
#else
inline constexpr bool Sanitized = false;
#endif

inline constexpr double Cell = 150.0;

class Arena final : public WorldQuery
{
public:
	Arena(int InWidth, int InHeight) : Width(InWidth), Height(InHeight), Blocks(std::size_t(InWidth * InHeight), 0.0f) {}

	/** One character per cell: '#' wall, 'o' low cover, anything else is free. */
	static Arena Parse(const std::vector<std::string>& Rows)
	{
		Arena Made(int(Rows[0].size()), int(Rows.size()));
		for (int Y = 0; Y < Made.Height; ++Y)
		{
			for (int X = 0; X < Made.Width; ++X)
			{
				Made.Put(X, Y, Rows[std::size_t(Y)][std::size_t(X)] == '#' ? 300.0f : Rows[std::size_t(Y)][std::size_t(X)] == 'o' ? 115.0f : 0.0f);
			}
		}
		return Made;
	}

	/** Rooms, pillars and low cover, the same for both ends so that neither side has an advantage. */
	static Arena Generate(std::uint64_t Seed, int InWidth = 40, int InHeight = 28)
	{
		Arena Made(InWidth, InHeight);
		Random Dice(Seed);
		const auto Both = [&](int X, int Y, float High)
		{
			Made.Put(X, Y, High);
			Made.Put(InWidth - 1 - X, InHeight - 1 - Y, High);
		};
		for (int I = 0; I < 9; ++I)
		{
			const int X = 5 + Dice.Below(InWidth / 2 - 5);
			const int Y = 1 + Dice.Below(InHeight - 2);
			const int Size = 3 + Dice.Below(6);
			const bool bAcross = Dice.Below(2) == 0;
			for (int J = 0; J < Size; ++J)
			{
				Both(std::min(InWidth - 2, X + (bAcross ? J : 0)), std::min(InHeight - 2, Y + (bAcross ? 0 : J)), 300.0f);
			}
		}
		for (int I = 0; I < 16; ++I)
		{
			const int X = 4 + Dice.Below(InWidth / 2 - 4);
			const int Y = 1 + Dice.Below(InHeight - 2);
			Both(X, Y, 115.0f);
			Both(X, std::min(InHeight - 2, Y + 1), 115.0f);
		}
		return Made;
	}

	void Put(int X, int Y, float High) { if (IsInside(X, Y)) { Blocks[std::size_t(Y * Width + X)] = High; } }
	bool IsInside(int X, int Y) const { return X >= 0 && Y >= 0 && X < Width && Y < Height; }
	bool IsFree(int X, int Y) const { return IsInside(X, Y) && Blocks[std::size_t(Y * Width + X)] == 0.0f; }
	float HeightAt(int X, int Y) const { return IsInside(X, Y) ? Blocks[std::size_t(Y * Width + X)] : 300.0f; }
	static Vec3 At(int X, int Y) { return {X * Cell, Y * Cell, 0.0}; }

	bool IsClear(const Vec3& From, const Vec3& To) override
	{
		++Traces;
		return Clear(From, To);
	}

	bool Clear(const Vec3& From, const Vec3& To) const
	{
		// Walk the cells the line crosses and compare its height with theirs.
		const double X0 = From.X / Cell + 0.5, Y0 = From.Y / Cell + 0.5;
		const double DX = (To.X - From.X) / Cell, DY = (To.Y - From.Y) / Cell;
		int X = int(std::floor(X0)), Y = int(std::floor(Y0));
		const int EndX = int(std::floor(X0 + DX)), EndY = int(std::floor(Y0 + DY));
		const int StepX = DX > 0 ? 1 : -1, StepY = DY > 0 ? 1 : -1;
		double NextX = DX != 0.0 ? ((StepX > 0 ? std::floor(X0) + 1.0 : std::floor(X0)) - X0) / DX : Infinite;
		double NextY = DY != 0.0 ? ((StepY > 0 ? std::floor(Y0) + 1.0 : std::floor(Y0)) - Y0) / DY : Infinite;
		double Entered = 0.0;
		for (int Guard = 0; Guard < 1000; ++Guard)
		{
			const double Leaves = std::min({NextX, NextY, 1.0});
			const double Lowest = std::min(From.Z + (To.Z - From.Z) * Entered, From.Z + (To.Z - From.Z) * Leaves);
			if (HeightAt(X, Y) > Lowest)
			{
				return false;
			}
			if ((X == EndX && Y == EndY) || Leaves >= 1.0)
			{
				return true;
			}
			Entered = Leaves;
			if (NextX < NextY)
			{
				X += StepX;
				NextX += std::fabs(1.0 / DX);
			}
			else
			{
				Y += StepY;
				NextY += std::fabs(1.0 / DY);
			}
		}
		return false;
	}

	/** One node for each free cell, linked to its neighbours without cutting corners. */
	void Fill(TacticalMap& Map) const
	{
		std::vector<NodeId> Ids(Blocks.size(), NoId);
		for (int Y = 0; Y < Height; ++Y)
		{
			for (int X = 0; X < Width; ++X)
			{
				if (IsFree(X, Y))
				{
					Ids[std::size_t(Y * Width + X)] = Map.AddNode(At(X, Y));
				}
			}
		}
		for (int Y = 0; Y < Height; ++Y)
		{
			for (int X = 0; X < Width; ++X)
			{
				for (const auto [DX, DY] : {std::pair{1, 0}, {0, 1}, {1, 1}, {1, -1}})
				{
					if (IsFree(X, Y) && IsFree(X + DX, Y + DY) && IsFree(X + DX, Y) && IsFree(X, Y + DY))
					{
						const double Away = Cell * std::hypot(DX, DY);
						Map.Link(Ids[std::size_t(Y * Width + X)], Ids[std::size_t((Y + DY) * Width + X + DX)], Away, Away);
					}
				}
			}
		}
	}

	/** A map of the whole place, read at once. */
	const TacticalMap& Read()
	{
		if (Known.All().Slots() == 0)
		{
			Fill(Known);
			Tracer Plenty(*this, 1 << 30);
			Known.Update(Plenty, 1 << 30);
		}
		return Known;
	}

	int Width;
	int Height;
	long long Traces = 0;

private:
	std::vector<float> Blocks;
	TacticalMap Known;
};

struct Fighter
{
	Vec3 Position;
	Vec3 Velocity;
	Vec3 Facing{1.0, 0.0, 0.0};
	double Health = 1.0;
	int Ammo = 24;
	double ReloadsUntil = Never;
	double NextShot = 0.0;
	double Suppression = 0.0;
	bool bCrouched = false;
	AgentId Brain = NoId;
	std::vector<Vec3> Path; // to Goal, last first
	Vec3 Goal{1.0e8, 0.0, 0.0};
	int HitsTaken = 0;
	std::array<double, 16> SeenFor{}; // the script's own reaction time, for each opponent

	bool IsAlive() const { return Health > 0.0; }
	double Tall() const { return bCrouched ? 90.0 : 180.0; }
	Vec3 Eye() const { return Raised(Position, bCrouched ? 70.0 : 150.0); }
};

/** Squad and Loners are the whole AI with and without coordination. Chargers have the same senses and guns but only know
 * how to run at the closest enemy and shoot. Rushers are a script that does so while always knowing where everybody is.
 * Defenders are a script too, for good players: they stay behind low cover and shoot whoever they see. */
enum class Side { Squad, Loners, Chargers, Rushers, Defenders };

inline Archetype Charger()
{
	Archetype Kind;
	Kind.Name = "Charger";
	const auto Keep = [](auto& List, std::initializer_list<const char*> Names)
	{
		std::erase_if(List, [&](const auto& Each) { return std::find(Names.begin(), Names.end(), Each.Name) == Names.end(); });
	};
	Keep(Kind.Rules.Actions, {"Approach", "FireInOpen", "ReloadInOpen", "Search"});
	Keep(Kind.Rules.Goals, {"Eliminate", "Search", "Rearm"});
	return Kind;
}

struct SkirmishSettings
{
	int Sizes[2]{5, 5};
	double Toughness[2]{1.0, 1.0};
	double Limit = 100.0;
	double Tick = 0.1;
	double Reaction = 0.35;
	TokenSettings Tokens{0, 0, 3.0, 0.25}; // both sides are machines, so nobody needs to be spared
};

/** Two teams fight; a team is run by a Battle or by a simple script that knows where everybody is. */
class Skirmish
{
public:
	Skirmish(Arena& InGround, Side Left, Side Right, std::uint64_t Seed, const SkirmishSettings& InSettings = {})
		: Ground(InGround), Settings(InSettings), Dice(Seed)
	{
		for (int T = 0; T < 2; ++T)
		{
			Kinds[T] = T ? Right : Left;
			const int Row = 1 + Dice.Below(Ground.Height - 13); // a team starts together
			for (int I = 0; I < Settings.Sizes[T];)
			{
				const int X = T ? Ground.Width - 2 - Dice.Below(4) : 1 + Dice.Below(4);
				const int Y = Row + Dice.Below(12);
				if (Ground.IsFree(X, Y))
				{
					Fighter Made;
					Made.Position = Arena::At(X, Y);
					Made.Facing = {T ? -1.0 : 1.0, 0.0, 0.0};
					Made.Position = Kinds[T] == Side::Defenders ? Shelter(T, Made.Position) : Made.Position;
					Teams[T].push_back(Made);
					++I;
				}
			}
			if (Kinds[T] < Side::Rushers)
			{
				BattleSettings Options;
				Options.bCoordinate = Kinds[T] == Side::Squad;
				Options.Tokens = Settings.Tokens;
				Options.SightTraces = 150;
				Options.MapTraces = 300;
				Options.Seed = Seed * 31 + std::uint64_t(T);
				Brains[T] = std::make_unique<Battle>(Options);
				Brains[T]->Map() = Ground.Read();
				Archetype Soldier = Kinds[T] == Side::Chargers ? Charger() : Archetype::Soldier();
				Soldier.HintEvery = 15.0; // both sides come looking for a fight
				Soldier.HintError = 900.0;
				const int Kind = Brains[T]->AddArchetype(Soldier);
				for (Fighter& Each : Teams[T])
				{
					Each.Brain = Brains[T]->AddAgent(Kind, 0, InputOf(Each));
				}
			}
		}
	}

	static AgentInput InputOf(const Fighter& Each)
	{
		AgentInput Input;
		Input.Position = Each.Position;
		Input.Facing = Each.Facing;
		Input.Health = Each.Health;
		Input.Ammo = Each.Ammo / 24.0;
		return Input;
	}

	int Alive(int Team) const { return int(std::count_if(Teams[Team].begin(), Teams[Team].end(), [](const Fighter& Each) { return Each.IsAlive(); })); }
	double HealthLeft(int Team) const
	{
		double Sum = 0.0;
		for (const Fighter& Each : Teams[Team]) { Sum += std::max(0.0, Each.Health); }
		return Sum;
	}
	bool IsOver() const { return !Alive(0) || !Alive(1) || Time >= Settings.Limit; }
	/** 1 when the left team won, 0 when the right one did, 0.5 for a draw. */
	double Result() const
	{
		const double L = HealthLeft(0), R = HealthLeft(1);
		return !Alive(1) || (Alive(0) && L > R + 0.5) ? 1.0 : !Alive(0) || R > L + 0.5 ? 0.0 : 0.5;
	}
	double Run()
	{
		while (!IsOver()) { Step(); }
		return Result();
	}

	void Step()
	{
		Time += Settings.Tick;
		for (int T = 0; T < 2; ++T)
		{
			if (Brains[T])
			{
				Feed(T);
				Brains[T]->Step(Time, Ground);
			}
		}
		for (int T = 0; T < 2; ++T)
		{
			for (std::size_t I = 0; I < Teams[T].size(); ++I)
			{
				if (Teams[T][I].IsAlive())
				{
					Kinds[T] >= Side::Rushers ? RunScript(T, I) : Obey(T, I);
				}
			}
		}
		for (auto& Team : Teams)
		{
			for (Fighter& Each : Team) { Each.Suppression = std::max(0.0, Each.Suppression - 0.35 * Settings.Tick); }
		}
	}

	void Feed(int T)
	{
		for (const Fighter& Each : Teams[T])
		{
			if (Each.IsAlive()) { Brains[T]->SetAgent(Each.Brain, InputOf(Each)); }
		}
		for (std::size_t I = 0; I < Teams[1 - T].size(); ++I)
		{
			const Fighter& Foe = Teams[1 - T][I];
			if (Foe.IsAlive()) { Brains[T]->SetEnemy(EnemyId(I), {Foe.Position, Foe.Velocity, Foe.Tall()}); }
		}
	}

	double ShownPart(const Vec3& Eye, const Fighter& Target) const
	{
		double Part = 0.0;
		for (const double High : {0.9, 0.6, 0.25})
		{
			Part += Ground.Clear(Eye, Raised(Target.Position, High * Target.Tall())) ? 1.0 / 3.0 : 0.0;
		}
		return Part;
	}

	void Walk(Fighter& Each, const Vec3& Goal, double Speed)
	{
		if (Distance(Goal, Each.Goal) > 1.0)
		{
			Each.Goal = Goal;
			FindPath(Each.Position, Goal, Each.Path);
		}
		double Left = Speed * Settings.Tick;
		const Vec3 Start = Each.Position;
		while (Left > 0.0 && !Each.Path.empty())
		{
			const double Away = Distance(Each.Position, Each.Path.back());
			if (Away <= Left)
			{
				Each.Position = Each.Path.back();
				Each.Path.pop_back();
				Left -= Away;
			}
			else
			{
				Each.Position = Each.Position + (Each.Path.back() - Each.Position) * (Left / Away);
				Left = 0.0;
			}
		}
		Each.Velocity = (Each.Position - Start) * (1.0 / Settings.Tick);
		const int T = &Each >= Teams[1].data() && &Each < Teams[1].data() + Teams[1].size() ? 1 : 0;
		if (Brains[1 - T] && Length(Each.Velocity) > 300.0)
		{
			Brains[1 - T]->ReportNoise(EnemyId(&Each - Teams[T].data()), Each.Position, 1200.0); // running feet
		}
	}

	/** Breadth first over free cells, then straightened where nothing is in the way. */
	void FindPath(const Vec3& From, const Vec3& To, std::vector<Vec3>& Path)
	{
		const auto CellOf = [](double Value) { return int(std::lround(Value / Cell)); };
		const int W = Ground.Width;
		const int First = CellOf(From.Y) * W + CellOf(From.X), Last = CellOf(To.Y) * W + CellOf(To.X);
		Path.clear();
		Came.assign(std::size_t(W * Ground.Height), -1);
		Line.assign(1, Last);
		if (!Ground.IsFree(CellOf(To.X), CellOf(To.Y))) { return; }
		Came[std::size_t(Last)] = Last;
		for (std::size_t I = 0; I < Line.size() && Came[std::size_t(First)] < 0; ++I)
		{
			const int X = Line[I] % W, Y = Line[I] / W;
			for (const auto [DX, DY] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}})
			{
				const int Next = (Y + DY) * W + X + DX;
				if (Ground.IsFree(X + DX, Y + DY) && Ground.IsFree(X + DX, Y) && Ground.IsFree(X, Y + DY) && Came[std::size_t(Next)] < 0)
				{
					Came[std::size_t(Next)] = Line[I];
					Line.push_back(Next);
				}
			}
		}
		if (Came[std::size_t(First)] < 0) { return; }
		for (int At = First; At != Last;)
		{
			At = Came[std::size_t(At)];
			Path.push_back(Arena::At(At % W, At / W));
		}
		if (!Path.empty()) { Path.back() = To; }
		std::reverse(Path.begin(), Path.end());
	}

	void Shoot(int T, Fighter& Each, std::size_t Target, bool bAim)
	{
		if (Time < Each.NextShot || Each.Ammo <= 0 || Time < Each.ReloadsUntil) { return; }
		Fighter& Foe = Teams[1 - T][Target];
		Each.NextShot = Time + 0.2;
		--Each.Ammo;
		++Shots[T];
		const double Range = Distance(Each.Position, Foe.Position);
		if (Brains[1 - T]) { Brains[1 - T]->ReportNoise(EnemyId(&Each - Teams[T].data()), Each.Position, 3500.0); }
		if (!Foe.IsAlive()) { return; }
		const double Part = ShownPart(Each.Eye(), Foe);
		const Vec3 Aim = FlatDirection(Foe.Position - Each.Position);
		double Chance = (0.5 - 0.42 * Bound01((Range - 500.0) / 2500.0)) * Part * (1.0 - 0.6 * Each.Suppression);
		Chance *= Length(Each.Velocity) > 50.0 ? 0.5 : 1.0;
		Chance *= Length(Foe.Velocity) > 200.0 ? 0.7 : 1.0;
		Chance *= Dot(Aim, Each.Facing) > 0.9 ? 1.0 : 0.0;
		if (Brains[1 - T]) { Brains[1 - T]->ReportNearMiss(Foe.Brain, 0.05); }
		Foe.Suppression = Bound01(Foe.Suppression + 0.05);
		if (bAim && Dice.Unit() < Chance)
		{
			++Hits[T];
			++Foe.HitsTaken;
			const double Damage = 0.1 / Settings.Toughness[1 - T];
			Foe.Health -= Damage;
			if (Brains[1 - T])
			{
				Brains[1 - T]->ReportHit(Foe.Brain, EnemyId(&Each - Teams[T].data()), Damage);
				if (!Foe.IsAlive()) { Brains[1 - T]->RemoveAgent(Foe.Brain, true); }
			}
			if (!Foe.IsAlive() && Brains[T]) { Brains[T]->RemoveEnemy(EnemyId(Target), true); }
		}
	}

	void Reload(Fighter& Each)
	{
		if (Each.ReloadsUntil == Never) { Each.ReloadsUntil = Time + 2.0; }
	}
	void Tend(Fighter& Each)
	{
		if (Each.ReloadsUntil != Never && Time >= Each.ReloadsUntil)
		{
			Each.Ammo = 24;
			Each.ReloadsUntil = Never;
		}
	}

	/** The baseline: always knows where the closest opponent is, runs at them and shoots as soon as it has reacted to seeing them. */
	void RunScript(int T, std::size_t Me)
	{
		Fighter& Each = Teams[T][Me];
		Tend(Each);
		std::size_t Best = 0;
		double Closest = Infinite;
		double Part = 0.0;
		for (std::size_t I = 0; I < Teams[1 - T].size(); ++I)
		{
			const Fighter& Foe = Teams[1 - T][I];
			if (Foe.IsAlive())
			{
				const double Shown = ShownPart(Each.Eye(), Foe);
				double& Seen = Each.SeenFor[I];
				Seen = Shown > 0.0 ? Seen + Settings.Tick : std::max(0.0, Seen - Settings.Tick);
				const double Value = Distance(Foe.Position, Each.Position) * (Shown > 0.0 ? 0.3 : 1.0);
				if (Value < Closest) { Closest = Value; Best = I; Part = Shown; }
			}
		}
		if (Closest == Infinite) { return; }
		const Fighter& Foe = Teams[1 - T][Best];
		Each.Facing = FlatDirection(Foe.Position - Each.Position);
		const double Range = Distance(Foe.Position, Each.Position);
		const bool bStays = Kinds[T] == Side::Defenders || (Part > 0.3 && Range < 1500.0);
		Walk(Each, bStays ? Each.Position : Foe.Position, 450.0);
		if (Each.Ammo <= 0) { Reload(Each); }
		Each.bCrouched = Kinds[T] == Side::Defenders && Each.ReloadsUntil != Never;
		if (Part > 0.0 && !Each.bCrouched && Each.SeenFor[Best] > Settings.Reaction) { Shoot(T, Each, Best, true); }
	}

	/** The closest free place behind low cover that faces the other team. */
	Vec3 Shelter(int T, const Vec3& Start) const
	{
		Vec3 Best = Start;
		double Closest = 2000.0;
		for (int Y = 1; Y < Ground.Height - 1; ++Y)
		{
			for (int X = 1; X < Ground.Width - 1; ++X)
			{
				const float Front = Ground.HeightAt(X + (T ? -1 : 1), Y);
				const Vec3 Here = Arena::At(X, Y);
				if (Ground.IsFree(X, Y) && Front > 0.0f && Front < 200.0f && Distance(Here, Start) < Closest
					&& std::none_of(Teams[T].begin(), Teams[T].end(), [&](const Fighter& Each) { return Distance(Each.Position, Here) < 10.0; }))
				{
					Closest = Distance(Here, Start);
					Best = Here;
				}
			}
		}
		return Best;
	}

	void Obey(int T, std::size_t Me)
	{
		Fighter& Each = Teams[T][Me];
		Tend(Each);
		const Order& Now = *Brains[T]->GetOrder(Each.Brain);
		Each.bCrouched = Now.bCrouch;
		Walk(Each, Now.bMove ? Now.Destination : Each.Position, Now.bCrouch ? 250.0 : 450.0);
		const Vec3 Look = FlatDirection(Now.LookAt - Each.Position);
		Each.Facing = Look == Vec3{} ? Each.Facing : Look;
		if (Now.Do == Verb::Reload || Each.Ammo <= 0) { Reload(Each); }
		if (Now.bMayFire && Now.Target >= 0)
		{
			// Bullets go where the agent believes the enemy to be; they only hit if that is right.
			Fighter& Foe = Teams[1 - T][std::size_t(Now.Target)];
			const bool bRight = Distance(Foe.Position, Now.LookAt) < 150.0;
			if (Ground.Clear(Each.Eye(), Raised(Now.LookAt, 100.0)) || ShownPart(Each.Eye(), Foe) > 0.0) { Shoot(T, Each, std::size_t(Now.Target), Now.bAimToHit && bRight); }
		}
	}

	Arena& Ground;
	SkirmishSettings Settings;
	Random Dice;
	double Time = 0.0;
	Side Kinds[2]{};
	std::vector<Fighter> Teams[2];
	std::unique_ptr<Battle> Brains[2];
	int Shots[2]{};
	int Hits[2]{};

private:
	std::vector<int> Came;
	std::vector<int> Line;
};
}
