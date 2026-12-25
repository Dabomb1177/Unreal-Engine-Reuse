#include "Core/PlaytestTypes.h"

namespace reuse::playtestbots
{
void Action::MoveToward(double YawAngle)
{
	if (std::isfinite(YawAngle))
	{
		const double Turns = YawAngle / 360 - std::floor(YawAngle / 360);
		Move = std::uint8_t(1 + int(std::lround(Turns * 32)) % 32);
	}
}

void Action::Look(double YawAngle, double PitchAngle)
{
	if (std::isfinite(YawAngle) && std::isfinite(PitchAngle))
	{
		const double Turns = YawAngle / 360 - std::floor(YawAngle / 360);
		Yaw = std::int16_t(std::uint16_t(std::lround(Turns * 65536) & 0xffff));
		Pitch = std::int16_t(std::lround(std::fmin(std::fmax(PitchAngle, -89), 89) * (32768.0 / 180)));
	}
}

Vec3 SectorDirection(int Sector)
{
	constexpr double D = 0.70710678118654752;
	constexpr Vec3 Directions[Sectors] = {{1, 0, 0}, {D, D, 0}, {0, 1, 0}, {-D, D, 0}, {-1, 0, 0}, {-D, -D, 0}, {0, -1, 0}, {D, -D, 0}};
	return Directions[unsigned(Sector) % Sectors];
}

double YawOf(const Vec3& Direction)
{
	return std::atan2(Direction.Y, Direction.X) * DegreesPerRadian;
}

const ProblemInfo& Info(Problem Kind)
{
	static constexpr ProblemInfo Table[] = {
		{"Crash", 100, 0, "The game stopped during this run."},
		{"FellOutOfWorld", 85, 500, "A player can leave the level here and fall forever."},
		{"SoftLock", 90, 0, "The game stopped progressing although players were alive and playing."},
		{"Trapped", 75, 600, "A player who gets in here cannot get out again."},
		{"Stuck", 80, 250, "A player cannot move away from this spot by walking, jumping or crouching."},
		{"SafeSpot", 70, 300, "Enemies gather but cannot hurt a player who stands here."},
		{"Unreachable", 60, 200, "The level promises this place, but no way to it was found."},
		{"EnemyStuck", 55, 300, "Enemies hunting a player stop moving here."},
		{"UnfairDamage", 45, 800, "A healthy player lost most of their health faster than anyone can react."},
		{"DeadlyArea", 40, 1500, "Players die here far more often than elsewhere under the same pressure."},
		{"DifficultySpike", 40, 0, "Players die in this stage far more often than in the stages before and after it."},
		{"SlowArea", 45, 1500, "The frame rate is low here."},
		{"Hitches", 35, 1500, "The game keeps freezing briefly here."},
		{"SlowOverall", 50, 0, "The typical frame takes longer than the budget."},
		{"MemoryGrowth", 60, 0, "Memory use keeps growing."},
	};
	static constexpr ProblemInfo Unknown{"Unknown", 0, 0, ""};
	static_assert(std::size(Table) == std::size_t(Problem::Count));
	return Kind < Problem::Count ? Table[std::size_t(Kind)] : Unknown;
}

Problem ProblemFromName(std::string_view Name)
{
	for (int I = 0; I < int(Problem::Count); ++I)
	{
		if (Name == Info(Problem(I)).Name)
		{
			return Problem(I);
		}
	}
	return Problem::Count;
}

bool SameProblem(Problem KindA, const Vec3& A, Problem KindB, const Vec3& B)
{
	const double Radius = Info(KindA).MergeRadius;
	return KindA == KindB && (Radius <= 0 || Distance(A, B) <= Radius);
}

std::uint64_t Reproduction::Steps() const
{
	std::uint64_t Total = 0;
	for (const Segment& Part : Segments)
	{
		Total += Part.Steps;
	}
	return Total;
}
}
