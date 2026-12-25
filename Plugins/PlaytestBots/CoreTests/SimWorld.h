// A small 3D game for testing the bots: solid blocks of 50 cm, a player body that walks, steps, jumps and falls, and
// enemies that find their way over the floor. Knows nothing about the bots; Play() connects the two.
#pragma once

#include "Core/Session.h"

#include <algorithm>
#include <cstdio>
#include <functional>

namespace sim
{
using namespace reuse::playtestbots;

constexpr double Block = 50;
constexpr double HalfWidth = 24, Tall = 170, Low = 110;
constexpr double StepUp = 51, JumpSpeed = 470, Gravity = 980; // Gets onto 100 cm, not onto 150.
constexpr double Tick = 0.05;

struct Body
{
	Vec3 At;
	double Fall = 0; // Upward speed.
	bool bGrounded = false;
	bool bCrouched = false;
	double Height() const { return bCrouched ? Low : Tall; }
};

class Level
{
public:
	Level(int InX, int InY, int InZ) : X(InX), Y(InY), Z(InZ), Solid(std::size_t(InX * InY * InZ), 0) {}

	/** Fills or clears blocks from A up to but not including B. */
	void Fill(int X0, int Y0, int Z0, int X1, int Y1, int Z1, bool bSolid = true)
	{
		for (int I = std::max(X0, 0); I < std::min(X1, X); ++I)
			for (int J = std::max(Y0, 0); J < std::min(Y1, Y); ++J)
				for (int K = std::max(Z0, 0); K < std::min(Z1, Z); ++K)
					Solid[Index(I, J, K)] = bSolid;
	}
	bool IsSolid(int I, int J, int K) const { return I >= 0 && J >= 0 && K >= 0 && I < X && J < Y && K < Z && Solid[Index(I, J, K)]; }

	bool Overlaps(const Vec3& Feet, double Height, double Half = HalfWidth) const
	{
		const int I0 = Cell(Feet.X - Half), I1 = Cell(Feet.X + Half - 1e-9), J0 = Cell(Feet.Y - Half), J1 = Cell(Feet.Y + Half - 1e-9);
		const int K0 = Cell(Feet.Z + 1e-6), K1 = Cell(Feet.Z + Height - 1e-6);
		for (int I = I0; I <= I1; ++I)
			for (int J = J0; J <= J1; ++J)
				for (int K = K0; K <= K1; ++K)
					if (IsSolid(I, J, K))
						return true;
		return false;
	}
	/** Height of the highest floor below these feet, or false if there is only void. */
	bool FloorUnder(const Vec3& Feet, double& Height, double Half = HalfWidth) const
	{
		for (int K = std::min(Cell(Feet.Z + 1e-6), Z); K >= 0; --K)
		{
			for (int I = Cell(Feet.X - Half); I <= Cell(Feet.X + Half - 1e-9); ++I)
				for (int J = Cell(Feet.Y - Half); J <= Cell(Feet.Y + Half - 1e-9); ++J)
					if (IsSolid(I, J, K - 1))
					{
						Height = K * Block;
						return true;
					}
		}
		return false;
	}
	bool Sees(const Vec3& From, const Vec3& To) const
	{
		const int Steps = int(Distance(From, To) / 25) + 1;
		for (int I = 0; I <= Steps; ++I)
		{
			const Vec3 P = From + (To - From) * (double(I) / Steps);
			if (IsSolid(Cell(P.X), Cell(P.Y), Cell(P.Z)))
				return false;
		}
		return true;
	}
	/** Moves a body for one tick; stairs are climbed, walls stop it. */
	void Move(Body& Who, double Vx, double Vy, bool bJump) const
	{
		if (Who.bGrounded && bJump)
		{
			Who.Fall = JumpSpeed;
			Who.bGrounded = false;
		}
		Slide(Who, {Vx * Tick, 0, 0});
		Slide(Who, {0, Vy * Tick, 0});
		if (!Who.bGrounded)
		{
			Who.Fall = std::max(Who.Fall - Gravity * Tick, -4000.0);
			const double Goal = Who.At.Z + Who.Fall * Tick;
			if (Who.Fall > 0)
			{
				Vec3 Up = Who.At;
				Up.Z = Goal;
				if (Overlaps(Up, Who.Height()))
					Who.Fall = 0;
				else
					Who.At = Up;
				return;
			}
			double Floor = 0;
			if (FloorUnder(Who.At, Floor) && Goal <= Floor)
			{
				Who.At.Z = Floor;
				Who.Fall = 0;
				Who.bGrounded = true;
			}
			else
				Who.At.Z = Goal;
			return;
		}
		double Floor = 0;
		if (FloorUnder(Who.At, Floor) && Who.At.Z - Floor <= StepUp)
			Who.At.Z = Floor;
		else
		{
			Who.bGrounded = false;
			Who.Fall = 0;
		}
	}

	static int Cell(double Value) { return int(std::floor(Value / Block)); }
	int X, Y, Z;

private:
	std::size_t Index(int I, int J, int K) const { return std::size_t((K * Y + J) * X + I); }
	void Slide(Body& Who, const Vec3& By) const
	{
		Vec3 Next = Who.At + By;
		if (!Overlaps(Next, Who.Height()))
		{
			Who.At = Next;
			return;
		}
		Next.Z += StepUp;
		if (Who.bGrounded && !Overlaps(Next, Who.Height()))
			Who.At = Next; // Settles onto the step in Move.
	}
	std::vector<char> Solid;
};

struct Spot { Vec3 At; double Radius; };

struct Rules
{
	int Enemies = 0;            // At the same time, in the first round.
	double PlayerSpeed = 400, SprintSpeed = 550, EnemySpeed = 270;
	double EnemyDamage = 0.2, EnemyReach = 110;
	bool bRounds = true;        // Each round brings more and faster enemies.
	std::vector<Vec3> EnemySpawns;
	std::vector<Vec3> PlayerSpawns;
	Vec3 AmmoBox;
	bool bAmmoBox = false;
	std::vector<Spot> Sticky;   // Geometry that holds the player fast.
	std::vector<Spot> EnemySnag;// Enemies that come here stop.
	std::vector<Spot> Slow;     // Frames take long here.
	Spot Turret{{}, 0};         // Takes 90% of the health at once.
	double LeakPerMinute = 0;
	int Hunted = 1000;          // Enemies only know the first so many players, like those that ask for player 0.
	bool bWander = false;       // Enemies that hunt nobody stroll about.
	int LostInRound = 0;        // The last enemy of this round appears in a sealed room.
	Vec3 SealedRoom;
};

struct Enemy
{
	Body Who;
	std::uint32_t Id;
	int Hits = 3;
	double Cooldown = 0;
	bool bSnagged = false;
};

struct Player
{
	Body Who;
	double Health = 1, Ammo = 1, SinceHurt = 100, Trigger = 0, Dead = 0, TurretIn = 0, Protected = 2;
	bool bAlive = false;
	int Lives = 0;
	Vec3 RouteTo; // Where enemies believe the player to be.
};

class Game
{
public:
	Game(const Level& InMap, const Rules& InRules, int Count, std::uint64_t Seed) : Map(InMap), Rule(InRules), Random(Seed), Players(std::size_t(Count))
	{
		Standable.resize(std::size_t(Map.X * Map.Y * (Map.Z + 1)));
		for (int I = 0; I < Map.X; ++I)
			for (int J = 0; J < Map.Y; ++J)
				for (int K = 1; K <= Map.Z; ++K)
					Standable[std::size_t(Place(I, J, K))] = Map.IsSolid(I, J, K - 1) && !Map.IsSolid(I, J, K) && !Map.IsSolid(I, J, K + 1) && !Map.IsSolid(I, J, K + 2) && !Map.IsSolid(I, J, K + 3);
		StartRound(1);
	}

	Level Map;
	Rules Rule;
	Rng Random;
	std::vector<Player> Players;
	std::vector<Enemy> Enemies;
	int Round = 0, Kills = 0, ToSpawn = 0, Deaths = 0;
	double Time = 0, NextSpawn = 0;
	bool bRespawn = true, bPeaceful = false;

	Player& Spawn(int Index, const Vec3& Where)
	{
		Player& Who = Players[std::size_t(Index)];
		const int Lives = Who.Lives;
		Who = {};
		Who.Lives = Lives + 1;
		Who.bAlive = true;
		Who.Who.At = Where;
		return Who;
	}

	void Step(std::span<const Action> Inputs)
	{
		Time += Tick;
		for (std::size_t I = 0; I < Players.size(); ++I)
		{
			Player& Who = Players[I];
			if (!Who.bAlive)
			{
				Who.Dead += Tick;
				if (bRespawn && (Who.Dead > 3 || Who.Lives == 0))
					Spawn(int(I), Rule.PlayerSpawns[std::size_t(Random.Below(int(Rule.PlayerSpawns.size())))]);
				continue;
			}
			UpdatePlayer(Who, Inputs[I]);
		}
		if (!bPeaceful)
			UpdateEnemies();
	}

	void See(int Index, Observation& Seen, std::vector<Threat>& Threats, std::vector<Interest>& Interests, std::vector<Ally>& Allies) const
	{
		const Player& Me = Players[std::size_t(Index)];
		Seen = {};
		Threats.clear();
		Interests.clear();
		Allies.clear();
		Seen.bAlive = Me.bAlive;
		Seen.Position = Me.Who.At;
		if (!Me.bAlive)
			return;
		Seen.bGrounded = Me.Who.bGrounded;
		Seen.Health = Me.Health;
		Seen.Ammo = Me.Ammo;
		double Floor = 0;
		Seen.bFloorBelow = Map.FloorUnder(Me.Who.At, Floor);
		for (int D = 0; D < Sectors; ++D)
			Seen.Probes[std::size_t(D)] = ProbeAt(Me.Who.At, D);
		for (const Enemy& Each : Enemies)
			if (!bPeaceful)
				Threats.push_back({Each.Id, Each.Who.At, Rule.EnemyReach, true, Map.Sees(Me.Who.At + Vec3{0, 0, 150}, Each.Who.At + Vec3{0, 0, 120})});
		if (Rule.bAmmoBox)
			Interests.push_back({1, InterestKind::Ammo, Rule.AmmoBox, 1, true});
		for (std::size_t I = 0; I < Players.size(); ++I)
			if (int(I) != Index && Players[I].bAlive)
				Allies.push_back({Players[I].Who.At, false});
		Seen.Threats = Threats;
		Seen.Interests = Interests;
		Seen.Allies = Allies;
	}

private:
	Probe ProbeAt(const Vec3& Feet, int D) const
	{
		const Vec3 Direction = SectorDirection(D);
		const double Length = D % 2 ? 141.4 : 100;
		Probe Result;
		const auto Clear = [&](double Lift)
		{
			for (double Along = 0; Along <= Length; Along += Length / 4)
				if (Map.Overlaps(Feet + Direction * Along + Vec3{0, 0, Lift}, Tall))
					return false;
			return true;
		};
		// Walking may climb one step after another along the way.
		Body Walker;
		Walker.At = Feet;
		Walker.bGrounded = true;
		for (int Stride = 0; Stride < 4 && Walker.bGrounded; ++Stride)
			Map.Move(Walker, Direction.X * Length / 4 / Tick, Direction.Y * Length / 4 / Tick, false);
		const Vec3 Target = Feet + Direction * Length;
		Result.bBlocked = Walker.bGrounded && Distance2D(Walker.At, Target) > 20;
		if (!Result.bBlocked)
		{
			Vec3 From = Target;
			From.Z = std::max(Walker.At.Z, Feet.Z);
			Result.bFloor = Map.FloorUnder(From, Result.FloorZ);
			return Result;
		}
		Result.bBlockedAbove = !Clear(105);
		if (!Result.bBlockedAbove)
			Result.bFloor = Map.FloorUnder(Target + Vec3{0, 0, 105}, Result.FloorZ);
		return Result;
	}

	void StartRound(int Next)
	{
		Round = Next;
		ToSpawn = Rule.Enemies <= 0 ? 0 : Rule.bRounds ? Rule.Enemies + 2 * (Round - 1) : 1000000;
	}

	void UpdatePlayer(Player& Who, const Action& Input)
	{
		Who.Who.bCrouched = Input.Buttons & ButtonCrouch || (Who.Who.bCrouched && Map.Overlaps(Who.Who.At, Tall));
		double Speed = Input.Move == 0 ? 0 : Who.Who.bCrouched ? 180 : Input.Buttons & ButtonSprint ? Rule.SprintSpeed : Rule.PlayerSpeed;
		bool bJump = Input.Buttons & ButtonJump;
		for (const Spot& Each : Rule.Sticky)
			if (Distance(Each.At, Who.Who.At) < Each.Radius)
			{
				Speed = 0;
				bJump = false;
			}
		const double Yaw = Input.MoveYaw() / DegreesPerRadian;
		Map.Move(Who.Who, std::cos(Yaw) * Speed, std::sin(Yaw) * Speed, bJump);
		Who.SinceHurt += Tick;
		Who.Protected -= Tick;
		if (Who.SinceHurt > 4)
			Who.Health = std::min(1.0, Who.Health + 0.2 * Tick);
		if (Rule.Turret.Radius > 0 && !bPeaceful)
		{
			Who.TurretIn = Distance(Rule.Turret.At, Who.Who.At) < Rule.Turret.Radius ? Who.TurretIn + Tick : 0;
			if (Who.TurretIn > 1)
			{
				Hurt(Who, 0.9);
				Who.TurretIn = -6;
			}
		}
		if (Who.Who.At.Z < -8000)
			Die(Who);
		if (Rule.bAmmoBox && Input.Buttons & ButtonInteract && Distance(Who.Who.At, Rule.AmmoBox) < 200)
			Who.Ammo = 1;
		Who.Trigger -= Tick;
		if (Who.bAlive && Input.Buttons & ButtonFire && Who.Trigger <= 0 && Who.Ammo > 0)
		{
			Who.Trigger = 0.2;
			Who.Ammo = std::max(0.0, Who.Ammo - 1.0 / 150);
			Shoot(Who, Input.YawDegrees());
		}
	}

	void Shoot(const Player& Who, double Yaw)
	{
		Enemy* Best = nullptr;
		double Closest = 3000;
		for (Enemy& Each : Enemies)
		{
			const double Gap = Distance2D(Each.Who.At, Who.Who.At);
			const double Off = std::fabs(std::remainder(YawOf(Each.Who.At - Who.Who.At) - Yaw, 360.0));
			if (Gap < Closest && Off < std::atan2(35.0, std::max(Gap, 1.0)) * DegreesPerRadian && Map.Sees(Who.Who.At + Vec3{0, 0, 150}, Each.Who.At + Vec3{0, 0, 120}))
			{
				Best = &Each;
				Closest = Gap;
			}
		}
		if (Best && --Best->Hits <= 0)
		{
			++Kills;
			Enemies.erase(Enemies.begin() + (Best - Enemies.data()));
		}
	}

	void Hurt(Player& Who, double Damage)
	{
		if (Who.Protected > 0)
			return;
		Who.Health -= Damage;
		Who.SinceHurt = 0;
		if (Who.Health <= 1e-9)
			Die(Who);
	}
	void Die(Player& Who)
	{
		Who.bAlive = false;
		Who.Dead = 0;
		++Deaths;
	}

	void UpdateEnemies()
	{
		if (ToSpawn == 0 && Enemies.empty() && Rule.Enemies > 0)
			StartRound(Round + 1);
		const int AtOnce = Rule.bRounds ? std::min(24, Rule.Enemies + 2 * (Round - 1)) : Rule.Enemies;
		if (ToSpawn > 0 && int(Enemies.size()) < AtOnce && Time >= NextSpawn)
		{
			const bool bLost = ToSpawn == 1 && Round == Rule.LostInRound;
			Enemy& New = Enemies.emplace_back();
			New.Id = ++LastId;
			New.Who.At = bLost ? Rule.SealedRoom : Rule.EnemySpawns[std::size_t(Random.Below(int(Rule.EnemySpawns.size())))];
			NextSpawn = Time + 0.8;
			--ToSpawn;
		}
		if (Enemies.empty())
			return;
		if (Time >= NextRoute)
		{
			NextRoute = Time + 1;
			FindRoutes();
		}
		const double Speed = Rule.EnemySpeed * (Rule.bRounds ? std::min(1.0 + 0.05 * (Round - 1), 1.8) : 1);
		for (Enemy& Each : Enemies)
		{
			Player* Prey = nullptr;
			for (Player& Who : std::span(Players).first(std::min(Players.size(), std::size_t(Rule.Hunted))))
				if (Who.bAlive && (!Prey || Distance(Who.Who.At, Each.Who.At) < Distance(Prey->Who.At, Each.Who.At)))
					Prey = &Who;
			for (const Spot& Snag : Rule.EnemySnag)
				Each.bSnagged |= Distance(Snag.At, Each.Who.At) < Snag.Radius;
			Each.Cooldown -= Tick;
			if (Prey && Distance(Prey->Who.At, Each.Who.At) <= Rule.EnemyReach)
			{
				if (Each.Cooldown <= 0)
				{
					Each.Cooldown = 1;
					Hurt(*Prey, Rule.EnemyDamage);
				}
				continue;
			}
			if (Each.bSnagged)
				continue;
			const double Stroll = double((Each.Id * 7 + std::uint32_t(Time / 3)) % 16);
			const Vec3 Way = Rule.bWander && !Prey ? Vec3{std::cos(Stroll), std::sin(Stroll), 0} : Direction(Each.Who.At, Prey);
			Map.Move(Each.Who, Way.X * Speed, Way.Y * Speed, false);
		}
	}

	// Routes: steps to a player from every place an enemy can stand, by breadth-first search.
	int Place(int I, int J, int K) const { return (K * Map.Y + J) * Map.X + I; }
	bool Inside(int I, int J, int K) const { return I >= 0 && J >= 0 && K >= 0 && I < Map.X && J < Map.Y && K <= Map.Z; }
	bool Stands(int I, int J, int K) const { return Inside(I, J, K) && Standable[std::size_t(Place(I, J, K))]; }
	void FindRoutes()
	{
		AllRoutes.resize(Players.size());
		for (std::size_t Index = 0; Index < Players.size(); ++Index)
			if (Player& Who = Players[Index]; Who.bAlive && Distance(Who.Who.At, Who.RouteTo) > 60)
			{
				Who.RouteTo = Who.Who.At;
				FindRoutes(Who.Who.At, AllRoutes[Index]);
			}
	}
	void FindRoutes(const Vec3& Goal, std::vector<int>& Routes) const
	{
		Routes.assign(std::size_t(Map.X * Map.Y * (Map.Z + 1)), -1);
		std::vector<std::array<int, 3>> Open;
		const auto Start = [&](int I, int J, int K, int Cost)
		{
			if (!Stands(I, J, K))
				return false;
			int& Known = Routes[std::size_t(Place(I, J, K))];
			if (Known < 0)
			{
				Known = Cost;
				Open.push_back({I, J, K});
			}
			return true;
		};
		// Standing on an edge, a player may be held up by any column under the body.
		for (int I = Level::Cell(Goal.X - HalfWidth); I <= Level::Cell(Goal.X + HalfWidth - 1e-9); ++I)
			for (int J = Level::Cell(Goal.Y - HalfWidth); J <= Level::Cell(Goal.Y + HalfWidth - 1e-9); ++J)
				Start(I, J, Level::Cell(Goal.Z + 1), 0);
		if (Flood(Open, Routes) >= 40)
			return;
		// Where the player stands is out of reach. Enemies gather as close as they can get.
		for (int Ring = 0; Ring <= 3; ++Ring)
			for (int I = Level::Cell(Goal.X) - Ring; I <= Level::Cell(Goal.X) + Ring; ++I)
				for (int J = Level::Cell(Goal.Y) - Ring; J <= Level::Cell(Goal.Y) + Ring; ++J)
					for (int K = Level::Cell(Goal.Z + 1); K >= 0 && !Start(I, J, K, Ring + 1); --K) {}
		Flood(Open, Routes);
	}
	int Flood(std::vector<std::array<int, 3>>& Open, std::vector<int>& Routes) const
	{
		for (std::size_t First = 0; First < Open.size(); ++First)
		{
			const auto [I, J, K] = Open[First];
			const int Cost = Routes[std::size_t(Place(I, J, K))];
			for (const auto& [DI, DJ] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
				for (int DK = -1; DK <= 1; ++DK) // At most one step up or down.
					if (Stands(I + DI, J + DJ, K + DK))
						if (int& Known = Routes[std::size_t(Place(I + DI, J + DJ, K + DK))]; Known < 0)
						{
							Known = Cost + 1;
							Open.push_back({I + DI, J + DJ, K + DK});
						}
		}
		const int Count = int(Open.size());
		Open.clear();
		return Count;
	}
	Vec3 Direction(const Vec3& From, const Player* Prey) const
	{
		if (!Prey || AllRoutes[std::size_t(Prey - Players.data())].empty())
			return {};
		const std::vector<int>& Routes = AllRoutes[std::size_t(Prey - Players.data())];
		const int I = Level::Cell(From.X), J = Level::Cell(From.Y), K = Level::Cell(From.Z + 1);
		int Best = 1 << 30;
		Vec3 Target = From;
		for (int DI = -1; DI <= 1; ++DI)
			for (int DJ = -1; DJ <= 1; ++DJ)
				for (int DK = -1; DK <= 1; ++DK)
				{
					const int A = I + DI, B = J + DJ, C = K + DK;
					if (!Inside(A, B, C) || (DI && DJ && (!Stands(A, J, K) || !Stands(I, B, K))))
						continue;
					const int Cost = Routes[std::size_t(Place(A, B, C))];
					if (Cost >= 0 && Cost < Best)
					{
						Best = Cost;
						Target = {(A + 0.5) * Block, (B + 0.5) * Block, C * Block};
					}
				}
		if (Best == 1 << 30)
			return {}; // No way: stand and wait.
		if (Best == 0)
			Target = Prey->Who.At;
		const double Gap = Distance2D(Target, From);
		return Gap < 1 ? Vec3{} : Vec3{(Target.X - From.X) / Gap, (Target.Y - From.Y) / Gap, 0};
	}

	std::vector<char> Standable;
	std::vector<std::vector<int>> AllRoutes; // One per player.
	std::uint32_t LastId = 0;
	double NextRoute = 0;
};

constexpr int Ground = 6; // Blocks of solid floor below the walkable height.
constexpr double GroundZ = Ground * Block;
/** The middle of a block column at floor height plus some blocks. */
inline Vec3 At(double I, double J, int Up = 0) { return {(I + 0.5) * Block, (J + 0.5) * Block, GroundZ + Up * Block}; }

/** 24 by 24 metres: rooms, corridors, stairs to an upper floor with a railing, low crates. Nothing wrong with it. */
inline Level CleanLevel()
{
	Level Map(48, 48, 24);
	Map.Fill(0, 0, 0, 48, 48, Ground);
	const auto Wall = [&](int X0, int Y0, int X1, int Y1, int High) { Map.Fill(X0, Y0, Ground, X1, Y1, Ground + High); };
	Wall(0, 0, 48, 1, 16);
	Wall(0, 47, 48, 48, 16);
	Wall(0, 0, 1, 48, 16);
	Wall(47, 0, 48, 48, 16);
	Wall(16, 1, 17, 12, 6); // Two rooms with doors along one side.
	Wall(1, 16, 6, 17, 6);
	Wall(9, 16, 24, 17, 6);
	Wall(32, 1, 33, 10, 6);
	Wall(32, 14, 33, 20, 6);
	// Upper floor with stairs of six steps and a railing too high to jump.
	Map.Fill(28, 30, Ground + 5, 47, 47, Ground + 6);
	for (int Step = 0; Step < 6; ++Step)
	{
		Map.Fill(16 + 2 * Step, 38, Ground, 18 + 2 * Step, 42, Ground + Step + 1);
	}
	Map.Fill(28, 30, Ground + 6, 29, 38, Ground + 9);
	Map.Fill(28, 42, Ground + 6, 29, 47, Ground + 9);
	Map.Fill(28, 30, Ground + 6, 47, 31, Ground + 9);
	Wall(8, 28, 11, 31, 1); // Crates low enough to step onto.
	Wall(22, 24, 25, 26, 1);
	return Map;
}

inline Rules CleanRules(int Enemies)
{
	Rules Rule;
	Rule.Enemies = Enemies;
	Rule.PlayerSpawns = {At(20, 21), At(22, 21), At(20, 19), At(22, 19)};
	Rule.EnemySpawns = {At(4, 4), At(42, 6), At(6, 42), At(42, 42, 6)};
	Rule.AmmoBox = At(28, 20);
	Rule.bAmmoBox = true;
	return Rule;
}

struct PlayOptions
{
	double Seconds = 300;
	bool bReduce = false;
	double BaseFrameMs = 10;
};

/** Connects a session to a game for some time, the way an engine would. */
inline void Play(Game& World, Session& Run, const PlayOptions& Options)
{
	const int Count = Run.BotCount();
	std::vector<Action> Inputs(std::size_t(Count), Action{});
	std::vector<Threat> Threats;
	std::vector<Interest> Interests;
	std::vector<Ally> Allies;
	Rng Noise(99);
	const auto Advance = [&]
	{
		Run.BeginStep(World.bPeaceful || World.Rule.Enemies == 0 ? -1 : World.Kills, World.Round);
		for (int I = 0; I < Count; ++I)
		{
			Observation Seen;
			World.See(I, Seen, Threats, Interests, Allies);
			const Command Order = Run.Step(I, Seen);
			Inputs[std::size_t(I)] = Order.Input;
			if (Order.bRelocate)
				World.Spawn(I, Order.RelocateTo);
		}
		Run.EndStep();
		World.Step(Inputs);
		World.Step(Inputs);
	};
	while (Run.Time() < Options.Seconds)
	{
		Advance();
		if (!World.Players[0].bAlive)
			continue;
		const Vec3 Eye = World.Players[0].Who.At;
		double Ms = Options.BaseFrameMs * (1 + 0.1 * Noise.Normal());
		for (const Spot& Each : World.Rule.Slow)
			Ms *= Distance2D(Each.At, Eye) < Each.Radius ? 5 : 1;
		Ms = Noise.Unit() < 0.0005 ? 180 : Ms; // Now and then the collector runs, wherever the player is.
		for (int I = 0; I < 6; ++I)
			Run.AddFrame(Eye, Ms);
		const double Minutes = Run.Time() / 60;
		Run.AddMemory(900 + 200 * (1 - std::exp(-Minutes)) + World.Rule.LeakPerMinute * Minutes + 60 * std::fmod(Minutes, 1.0) + 5 * Noise.Normal());
	}
	Run.Finish();
	World.bPeaceful = true;
	World.Enemies.clear();
	for (int Step = 0; Options.bReduce && Run.IsReducing() && Step < 400000; ++Step)
		Advance();
}
}
