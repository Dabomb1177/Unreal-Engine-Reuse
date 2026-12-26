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
inline constexpr double Storey = 320.0; // from one floor to the next; the slab between them is 20 cm thick

/** Kinds of places, so that nothing is only good where it was tuned: that was done in Mixed ones alone. */
enum class Style { Mixed, Field, Corridors, Rooms, OneEntrance, Storeys, Count };
inline const char* NameOf(Style Value)
{
	constexpr const char* Names[] = {"mixed", "open field", "long corridors", "tight rooms", "one entrance", "three storeys"};
	return Names[std::size_t(Value)];
}

class Arena final : public WorldQuery
{
public:
	Arena(int InWidth, int InHeight, int InLevels = 1)
		: Width(InWidth), Height(InHeight), Levels(InLevels), Cells(std::size_t(InWidth * InHeight * InLevels)) {}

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
		for (int I = 0; I < 9; ++I)
		{
			const int X = 5 + Dice.Below(InWidth / 2 - 5);
			const int Y = 1 + Dice.Below(InHeight - 2);
			const int Size = 3 + Dice.Below(6);
			const bool bAcross = Dice.Below(2) == 0;
			for (int J = 0; J < Size; ++J)
			{
				Made.PutBoth(std::min(InWidth - 2, X + (bAcross ? J : 0)), std::min(InHeight - 2, Y + (bAcross ? 0 : J)), 300.0f);
			}
		}
		for (int I = 0; I < 16; ++I)
		{
			const int X = 4 + Dice.Below(InWidth / 2 - 4);
			const int Y = 1 + Dice.Below(InHeight - 2);
			Made.PutBoth(X, Y, 115.0f);
			Made.PutBoth(X, std::min(InHeight - 2, Y + 1), 115.0f);
		}
		return Made;
	}

	/** Turned by half a turn it looks the same, and all of it can be reached. */
	static Arena Generate(Style Kind, std::uint64_t Seed)
	{
		for (;; Seed += 1000003)
		{
			Arena Made = Kind == Style::Mixed ? Generate(Seed) : Build(Kind, Seed);
			if (Kind == Style::Mixed || Made.IsConnected()) { return Made; }
		}
	}

	/** Height is that of the obstacle in the cell: 0 none, 115 low cover, 300 a wall. */
	void Put(int X, int Y, float High, int Level = 0) { if (IsInside(X, Y)) { Of(X, Y, Level).Block = High; } }
	bool IsInside(int X, int Y) const { return X >= 0 && Y >= 0 && X < Width && Y < Height; }
	bool IsFree(int X, int Y, int Level = 0) const
	{
		return IsInside(X, Y) && Level >= 0 && Level < Levels && Of(X, Y, Level).Block == 0.0f && !Of(X, Y, Level).bHole;
	}
	float HeightAt(int X, int Y, int Level = 0) const { return IsInside(X, Y) ? Of(X, Y, Level).Block : 300.0f; }
	static Vec3 At(int X, int Y) { return {X * Cell, Y * Cell, 0.0}; }
	Vec3 Floor(int X, int Y, int Level) const { return {X * Cell, Y * Cell, Level * Storey + Of(X, Y, Level).Rise}; }
	/** The free cell a character stands in, or -1. Cells are numbered level by level and row by row. */
	int CellAt(const Vec3& Feet) const
	{
		const int X = int(std::lround(Feet.X / Cell)), Y = int(std::lround(Feet.Y / Cell));
		int Best = -1;
		for (int L = 0; L < Levels; ++L)
		{
			if (IsFree(X, Y, L) && std::fabs(Floor(X, Y, L).Z - Feet.Z) < (Best < 0 ? 0.5 * Storey : std::fabs(Middle(Best).Z - Feet.Z))) { Best = Index(X, Y, L); }
		}
		return Best;
	}
	Vec3 Middle(int Number) const { return Floor(Number % Width, Number / Width % Height, Number / (Width * Height)); }
	int Count() const { return int(Cells.size()); }
	/** The cell one step away, on whichever level that is, or -1. Corners cannot be cut. */
	int Step(int From, int DX, int DY) const
	{
		if (DX && DY && (Step(From, DX, 0) < 0 || Step(From, 0, DY) < 0)) { return -1; }
		const int X = From % Width + DX, Y = From / Width % Height + DY, Level = From / (Width * Height);
		for (const int L : {Level, Level + 1, Level - 1})
		{
			if (IsFree(X, Y, L) && std::fabs(Floor(X, Y, L).Z - Middle(From).Z) < 80.0) { return Index(X, Y, L); }
		}
		return -1;
	}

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
			const double A = From.Z + (To.Z - From.Z) * Entered, B = From.Z + (To.Z - From.Z) * Leaves;
			if (Blocks(X, Y, std::min(A, B), std::max(A, B)))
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
		std::vector<NodeId> Ids(Cells.size(), NoId);
		for (int I = 0; I < Count(); ++I)
		{
			Ids[std::size_t(I)] = IsFree(I % Width, I / Width % Height, I / (Width * Height)) ? Map.AddNode(Middle(I)) : NoId;
		}
		for (int I = 0; I < Count(); ++I)
		{
			for (const auto [DX, DY] : {std::pair{1, 0}, {0, 1}, {1, 1}, {1, -1}})
			{
				const int Other = Ids[std::size_t(I)] == NoId ? -1 : Step(I, DX, DY);
				if (Other >= 0)
				{
					const double Away = Distance(Middle(I), Middle(Other));
					Map.Link(Ids[std::size_t(I)], Ids[std::size_t(Other)], Away, Away);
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
	int Levels;
	long long Traces = 0;

private:
	struct Content
	{
		float Block = 0.0f;
		float Rise = 0.0f;  // of the ground, for ramps
		bool bHole = false; // no ground at all
	};
	int Index(int X, int Y, int Level) const { return (Level * Height + Y) * Width + X; }
	const Content& Of(int X, int Y, int Level) const { return Cells[std::size_t(Index(X, Y, Level))]; }
	Content& Of(int X, int Y, int Level) { return Cells[std::size_t(Index(X, Y, Level))]; }
	void PutBoth(int X, int Y, float High, int Level = 0)
	{
		Put(X, Y, High, Level);
		Put(Width - 1 - X, Height - 1 - Y, High, Level);
	}
	bool Blocks(int X, int Y, double Low, double High) const
	{
		if (!IsInside(X, Y)) { return Low < 300.0 || Levels > 1; }
		for (int L = 0; L < Levels; ++L)
		{
			const Content& Here = Of(X, Y, L);
			const double Ground = L * Storey;
			if (!Here.bHole && Low < Ground + std::max(Here.Block, Here.Rise) && (L == 0 || High > Ground - 20.0)) { return true; }
		}
		return false;
	}
	bool IsConnected() const
	{
		std::vector<char> bReached(Cells.size());
		std::vector<int> Line;
		int Free = 0;
		for (int I = 0; I < Count(); ++I)
		{
			if (!IsFree(I % Width, I / Width % Height, I / (Width * Height))) { continue; }
			++Free;
			if (Line.empty()) { Line.push_back(I); bReached[std::size_t(I)] = 1; }
		}
		for (std::size_t I = 0; I < Line.size(); ++I)
		{
			for (const auto [DX, DY] : {std::pair{1, 0}, {0, 1}, {-1, 0}, {0, -1}})
			{
				const int Next = Step(Line[I], DX, DY);
				if (Next >= 0 && !bReached[std::size_t(Next)]) { bReached[std::size_t(Next)] = 1; Line.push_back(Next); }
			}
		}
		return int(Line.size()) == Free;
	}

	static Arena Build(Style Kind, std::uint64_t Seed)
	{
		Random Dice(Seed * 977 + std::uint64_t(Kind));
		const auto Crates = [&](Arena& Made, int Count, int From, int Level)
		{
			for (int I = 0; I < Count; ++I)
			{
				const int X = From + Dice.Below(Made.Width / 2 - From), Y = 1 + Dice.Below(Made.Height - 3);
				for (const int Side : {0, Dice.Below(2)})
				{
					if (Made.IsFree(X, Y + Side, Level) && Made.Of(X, Y + Side, Level).Rise == 0.0f) { Made.PutBoth(X, Y + Side, 115.0f, Level); }
				}
			}
		};
		if (Kind == Style::Field)
		{
			Arena Made(46, 32);
			Crates(Made, 14, 4, 0);
			for (int I = 0; I < 2; ++I) { Made.PutBoth(6 + Dice.Below(16), 2 + Dice.Below(28), 300.0f); }
			return Made;
		}
		if (Kind == Style::Corridors)
		{
			// Three long corridors with a few openings between them.
			Arena Made(48, 17);
			for (int X = 0; X < 48; ++X) { Made.PutBoth(X, 5, 300.0f); }
			for (int I = 0; I < 5; ++I)
			{
				const int X = 2 + Dice.Below(43);
				Made.PutBoth(X, 5, 0.0f);
				Made.PutBoth(X + 1, 5, 0.0f);
			}
			Crates(Made, 12, 4, 0);
			return Made;
		}
		if (Kind == Style::Rooms)
		{
			// Rooms of five by five cells with a door of one or two cells in most walls.
			Arena Made(37, 25);
			for (int Y = 0; Y < 25; ++Y)
			{
				for (int X = 0; X < 37; ++X) { Made.Put(X, Y, X % 6 == 0 || Y % 6 == 0 ? 300.0f : 0.0f); }
			}
			for (int RoomY = 0; RoomY < 4; ++RoomY)
			{
				for (int RoomX = 0; RoomX < 6; ++RoomX)
				{
					for (const bool bRight : {true, false})
					{
						if ((bRight ? RoomX > 4 : RoomY > 2) || Dice.Below(5) == 0) { continue; }
						const int Along = 1 + Dice.Below(5), Wide = 1 + Dice.Below(2);
						for (int I = 0; I < Wide; ++I)
						{
							const int Place = std::min(5, Along + I);
							Made.PutBoth(RoomX * 6 + (bRight ? 6 : Place), RoomY * 6 + (bRight ? Place : 6), 0.0f);
						}
					}
				}
			}
			Crates(Made, 12, 1, 0);
			return Made;
		}
		if (Kind == Style::OneEntrance)
		{
			// Each end is a bunker with a single door and nothing else.
			Arena Made(44, 24);
			for (int Y = 0; Y < 24; ++Y) { Made.PutBoth(10, Y, 300.0f); }
			const int Door = 5 + Dice.Below(13);
			Made.PutBoth(10, Door, 0.0f);
			Made.PutBoth(10, Door + 1, 0.0f);
			for (int I = 0; I < 5; ++I) { Made.PutBoth(4 + Dice.Below(5), 1 + Dice.Below(22), 115.0f); }
			for (int I = 0; I < 9; ++I)
			{
				const int X = 13 + Dice.Below(9), Y = 1 + Dice.Below(21);
				const float High = Dice.Below(3) ? 115.0f : 300.0f;
				Made.PutBoth(X, Y, High);
				Made.PutBoth(X, Y + 1, High);
			}
			return Made;
		}
		// Three floors, each open in the middle, with two stairs from each floor to the next.
		Arena Made(38, 26, 3);
		for (int L = 0; L < 3; ++L)
		{
			for (int X = 13; L > 0 && X < 25; ++X)
			{
				for (int Y = 8; Y < 18; ++Y) { Made.Of(X, Y, L).bHole = true; }
			}
			for (int I = 0; I < 5; ++I)
			{
				const int X = 6 + Dice.Below(12), Y = 1 + Dice.Below(23), Size = 3 + Dice.Below(4);
				const bool bAcross = Dice.Below(2) == 0;
				for (int J = 0; J < Size; ++J)
				{
					const int WX = X + (bAcross ? J : 0), WY = std::min(24, Y + (bAcross ? 0 : J));
					if (!Made.Of(WX, WY, L).bHole) { Made.PutBoth(WX, WY, 300.0f, L); }
				}
			}
			Crates(Made, 10, 4, L);
		}
		for (int L = 0; L < 2; ++L)
		{
			const int X = L ? 5 : 14, Y = 2 + Dice.Below(4);
			for (int I = -1; I <= 6; ++I)
			{
				for (int J = 0; J < 2; ++J)
				{
					Made.PutBoth(X + I, Y + J, 0.0f, L);
					Made.PutBoth(X + I, Y + J, 0.0f, L + 1);
					if (I < 0 || I == 6) { continue; }
					for (const bool bOther : {false, true})
					{
						const int CX = bOther ? Made.Width - 1 - X - I : X + I, CY = bOther ? Made.Height - 1 - Y - J : Y + J;
						Made.Of(CX, CY, L).Rise = float((I + 1) * Storey / 7.0);
						Made.Of(CX, CY, L + 1).bHole = true;
					}
				}
			}
		}
		return Made;
	}

	std::vector<Content> Cells;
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
	Vec3 Noise;                       // the last shot a player heard, and when
	double NoiseAt = Never;

	bool IsAlive() const { return Health > 0.0; }
	double Tall() const { return bCrouched ? 90.0 : 180.0; }
	Vec3 Eye() const { return Raised(Position, bCrouched ? 70.0 : 150.0); }
};

/** Squad and Loners are the whole AI with and without coordination. Chargers have the same senses and guns but only know
 * how to run at the closest enemy and shoot. Rushers are a script that does so while always knowing where everybody is.
 * Defenders are a script too: they stay behind low cover and shoot whoever is in line of sight, on all sides at once.
 * Players do the same with the eyes of people: they see what is in front of them, and turn to shots and hits. */
enum class Side { Squad, Loners, Chargers, Rushers, Defenders, Players };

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

inline constexpr double BodyWidth = 84.0; // as wide as the capsule of a character in Unreal's templates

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
			const int Level = Ground.Levels > 1 ? Dice.Below(Ground.Levels) : 0;
			for (int I = 0; I < Settings.Sizes[T];)
			{
				const int X = T ? Ground.Width - 2 - Dice.Below(4) : 1 + Dice.Below(4);
				const int Y = Row + Dice.Below(12);
				if (Ground.IsFree(X, Y, Level))
				{
					Fighter Made;
					Made.Position = Ground.Floor(X, Y, Level);
					Made.Facing = {T ? -1.0 : 1.0, 0.0, 0.0};
					Made.Position = Kinds[T] >= Side::Defenders ? Shelter(T, Made.Position) : Made.Position;
					Teams[T].push_back(Made);
					++I;
				}
			}
			if (Kinds[T] < Side::Rushers)
			{
				BattleSettings Options;
				Options.bCoordinate = Kinds[T] == Side::Squad;
				Options.Tokens = Settings.Tokens;
				Options.ExpectedEnemies = Settings.Sizes[1 - T];
				Options.SightTraces = 150;
				Options.MapTraces = 300;
				Options.NodesPerStep = 9000; // like the traces: a step here is as long as three frames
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
		Input.EyeHeight = Each.Eye().Z - Each.Position.Z;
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
		Separate();
		for (auto& Team : Teams)
		{
			for (Fighter& Each : Team) { Each.Suppression = std::max(0.0, Each.Suppression - 0.35 * Settings.Tick); }
		}
	}

	/** Two characters cannot stand in the same place. Without this, agents who do not coordinate would share the best cover. */
	void Separate()
	{
		std::vector<Fighter*> Bodies;
		for (auto& Team : Teams)
		{
			for (Fighter& Each : Team)
			{
				if (Each.IsAlive()) { Bodies.push_back(&Each); }
			}
		}
		for (std::size_t I = 0; I < Bodies.size(); ++I)
		{
			for (std::size_t J = 0; J < I; ++J)
			{
				const Vec3 Offset = Bodies[I]->Position - Bodies[J]->Position;
				const double Away = Length(Flat(Offset));
				if (Away >= BodyWidth || std::fabs(Offset.Z) > 150.0) { continue; }
				// Slightly to the side, so that two who meet head on get past each other.
				const Vec3 Out = Away > 1.0 ? FlatDirection(Offset) : Vec3{I % 2 ? 1.0 : 0.0, I % 2 ? 0.0 : 1.0, 0.0};
				const Vec3 Push = (Out + Vec3{-Out.Y, Out.X, 0.0} * 0.5) * (0.5 * (BodyWidth - Away));
				Shove(*Bodies[I], Push);
				Shove(*Bodies[J], Push * -1.0);
			}
		}
	}
	void Shove(Fighter& Each, const Vec3& Push)
	{
		const Vec3 To = Each.Position + Push;
		const int Next = Ground.CellAt(To);
		if (Next >= 0) { Each.Position = {To.X, To.Y, Ground.Middle(Next).Z}; }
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
		const int First = Ground.CellAt(From), Last = Ground.CellAt(To);
		Path.clear();
		Came.assign(std::size_t(Ground.Count()), -1);
		Line.assign(1, Last);
		if (First < 0 || Last < 0) { return; }
		Came[std::size_t(Last)] = Last;
		for (std::size_t I = 0; I < Line.size() && Came[std::size_t(First)] < 0; ++I)
		{
			for (const auto [DX, DY] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}})
			{
				const int Next = Ground.Step(Line[I], DX, DY);
				if (Next >= 0 && Came[std::size_t(Next)] < 0)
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
			Path.push_back(Ground.Middle(At));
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
		for (Fighter& Other : Teams[1 - T])
		{
			if (&Other == &Foe || (Distance(Other.Position, Each.Position) < 3500.0 && Time - Other.NoiseAt > 1.0))
			{
				Other.Noise = Each.Position;
				Other.NoiseAt = Time;
			}
		}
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
				const Vec3 Offset = Foe.Position - Each.Position;
				const bool bInView = Kinds[T] != Side::Players || Length(Offset) < 300.0 || Dot(FlatDirection(Offset), Each.Facing) > 0.64; // 100 degrees
				const double Shown = bInView ? ShownPart(Each.Eye(), Foe) : 0.0;
				double& Seen = Each.SeenFor[I];
				Seen = Shown > 0.0 ? Seen + Settings.Tick : std::max(0.0, Seen - Settings.Tick);
				const double Value = Distance(Foe.Position, Each.Position) * (Shown > 0.0 ? 0.3 : 1.0);
				if (Value < Closest) { Closest = Value; Best = I; Part = Shown; }
			}
		}
		if (Closest == Infinite) { return; }
		const Fighter& Foe = Teams[1 - T][Best];
		if (Kinds[T] != Side::Players || Part > 0.0) { Each.Facing = FlatDirection(Foe.Position - Each.Position); }
		else if (Time - Each.NoiseAt > 0.3 && Time - Each.NoiseAt < 4.0) { Each.Facing = FlatDirection(Each.Noise - Each.Position); }
		const double Range = Distance(Foe.Position, Each.Position);
		const bool bStays = Kinds[T] >= Side::Defenders || (Part > 0.3 && Range < 1500.0);
		Walk(Each, bStays ? Each.Position : Foe.Position, 450.0);
		if (Each.Ammo <= 0) { Reload(Each); }
		Each.bCrouched = Kinds[T] >= Side::Defenders && Each.ReloadsUntil != Never;
		if (Part > 0.0 && !Each.bCrouched && Each.SeenFor[Best] > Settings.Reaction) { Shoot(T, Each, Best, true); }
	}

	/** The closest free place behind low cover that faces the other team. */
	Vec3 Shelter(int T, const Vec3& Start) const
	{
		Vec3 Best = Start;
		double Closest = 2000.0;
		for (int I = 0; I < Ground.Count(); ++I)
		{
			const int X = I % Ground.Width, Y = I / Ground.Width % Ground.Height, Level = I / (Ground.Width * Ground.Height);
			if (X < 1 || Y < 1 || X >= Ground.Width - 1 || Y >= Ground.Height - 1 || !Ground.IsFree(X, Y, Level)) { continue; }
			const float Front = Ground.HeightAt(X + (T ? -1 : 1), Y, Level);
			const Vec3 Here = Ground.Middle(I);
			if (Front > 0.0f && Front < 200.0f && Distance(Here, Start) < Closest
				&& std::none_of(Teams[T].begin(), Teams[T].end(), [&](const Fighter& Each) { return Distance(Each.Position, Here) < 10.0; }))
			{
				Closest = Distance(Here, Start);
				Best = Here;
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
