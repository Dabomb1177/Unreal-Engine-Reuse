#include "Core/Examiner.h"

#include <map>

/** Turns a broken way across the map into one cause, the numbers that prove it and what to change. */
namespace reuse::mapdoctor
{
std::string SetAgentSize(const char* What, double Value)
{
	return Format("set Nav Agent %s to %.0f in Project Settings > Navigation System > Supported Agents, delete the map's RecastNavMesh actor and build paths again", What, std::ceil(Value));
}

namespace
{
/** Why a navmesh leads through a place that its agent should not fit through either. */
constexpr const char* OldNavmesh = "The navmesh should not lead there for its own agent either: it is out of date, or what is in the way has 'Can Ever Affect Navigation' off.";
constexpr const char* BuildAgain = ", or build paths again and turn on 'Can Ever Affect Navigation' for what is in the way, so that paths avoid this place";
}

/** The door or barricade that the way leads through, if there is one. */
const Opening* Examiner::DoorAlong(const std::vector<std::int32_t>& Path) const
{
	const double Beside = Map.NavAgent.Radius + Map.Cell;
	for (const Opening& One : Input.Opened)
	{
		for (const std::int32_t I : Path)
		{
			const Vec At = Map.Position(I);
			if (At.X > One.Low.X - Beside && At.Y > One.Low.Y - Beside && At.X < One.High.X + Beside && At.Y < One.High.Y + Beside && At.Z < One.High.Z
				&& At.Z + Map.Character.Height > One.Low.Z)
			{
				return &One;
			}
		}
	}
	return nullptr;
}

/** The width from which the navmesh is sure to lead through an opening. Cells that a wall touches are full, and
 *  the agent radius is rounded up to whole cells on both sides of at least one that stays free. */
double Examiner::NeededWidth(double CellSize) const
{
	const double Radius = Map.NavAgent.Radius;
	return CellSize > 0 ? std::max((2 * std::ceil(Radius / CellSize - 0.001) + 2) * CellSize, 2 * Radius + 2 * Margin) : 2 * Radius + 2 * Margin;
}

/** The object that blocks most of the way. */
std::int32_t Examiner::MainObject(const std::vector<std::int32_t>& Path, bool& bHidden) const
{
	std::map<std::int32_t, int> Votes;
	for (const std::int32_t I : Path)
	{
		if (!Map[I].Fits() && Map[I].Object >= 0)
		{
			++Votes[Map[I].Object];
		}
	}
	std::int32_t Winner = -1;
	int Most = 0;
	for (const auto& [Object, Count] : Votes)
	{
		if (Count > Most)
		{
			Winner = Object;
			Most = Count;
		}
	}
	bHidden = Winner >= 0 && World.Describe(Winner).bHidden;
	return Winner;
}

/** The first object on a line that stops a character although it cannot be seen, or -1. */
std::int32_t Examiner::UnseenObject(const std::vector<Vec>& Line) const
{
	const Body& Who = Map.Character;
	const Vec Lift{0, 0, Who.StepHeight + Skin};
	// A thin probe tells what is in the way, a wide one also what reaches into it.
	for (const double Radius : {std::min(5.0, Who.Radius / 2), Who.Radius / 2})
	{
		for (std::size_t I = 0; I + 1 < Line.size(); ++I)
		{
			const auto Hit = [&](Geometry Shapes) {
				return World.Sweep(Line[I] + Lift, Line[I + 1] + Lift, Radius, std::max(Who.Height - Who.StepHeight, 2 * Radius), Shapes);
			};
			const Contact Touch = Hit(Geometry::Collision);
			if (Touch.bHit && !Hit(Geometry::Visible).bHit)
			{
				return Touch.Object;
			}
		}
	}
	return -1;
}

/** Nothing blocks the way but the height of its steps. */
bool Examiner::IsRise(const std::vector<std::int32_t>& Path) const
{
	const auto [Low, High] = std::minmax_element(Path.begin(), Path.end(), [this](std::int32_t A, std::int32_t B) { return Map[A].Z < Map[B].Z; });
	const bool bFree = std::all_of(Path.begin(), Path.end(), [this](std::int32_t I) { return Map[I].Fits(); });
	return bFree || (Map[*High].Z - Map[*Low].Z > 8
		&& std::all_of(Path.begin(), Path.end(), [this](std::int32_t I) { return Map[I].Fits() || Map[I].Body == Fit::TooHigh; }));
}

std::vector<Vec> Examiner::LineOf(const std::vector<std::int32_t>& Path) const
{
	std::vector<Vec> Line;
	for (const std::int32_t I : Path)
	{
		Line.push_back(Map.Position(I));
	}
	return Line;
}

Steps Examiner::StepsAlong(const std::vector<std::int32_t>& Path, double Beyond) const
{
	std::vector<Vec> Line = LineOf(Path);
	const Vec Along = Line.back() - Line.front();
	const double Length = Length2D(Along);
	if (Length > 1)
	{
		const Vec Extra = Vec{Along.X, Along.Y, 0} * (Beyond / Length);
		Line.insert(Line.begin(), Line.front() - Extra);
		Line.push_back(Line.back() + Extra);
	}
	return CountSteps(World, Line, Map.MaxRise);
}

/** The way is free, but some step on it is too high. */
void Examiner::ExplainRise(Finding& Found, const std::vector<std::int32_t>& Path)
{
	const double Limit = Map.Character.StepHeight;
	const Steps Walked = StepsAlong(Path, 150);
	const std::int32_t Upper = Map[Path.back()].Z > Map[Path.front()].Z ? Path.back() : Path.front();
	Found.Unit = "cm";
	Found.Required = Limit;
	Found.Measured = Walked.Highest;
	Found.Object = NameOf(Walked.Object >= 0 ? Walked.Object : Map[Upper].Object);
	const double AgentStep = Map.NavAgent.StepHeight, CellHeight = std::max(Input.NavCellHeight, 0.0);
	// Heights are rounded up to whole cells on both sides of a ledge.
	const double Crossed = CellHeight > 0 ? (std::ceil(AgentStep / CellHeight - 0.001) + 1) * CellHeight : AgentStep;
	std::string Navmesh;
	if (AgentStep > Limit + 1)
	{
		Navmesh = Format(" The navmesh allows steps of %.0f cm: set Agent Max Step Height to %.0f on the map's RecastNavMesh actor.", AgentStep, std::floor(Limit));
	}
	else if (Walked.Count < 2 && Walked.Highest > Limit && Walked.Highest < Crossed)
	{
		const double Safe = std::max((std::floor(Limit / CellHeight) - 1) * CellHeight, CellHeight);
		Navmesh = Format(" The navmesh rounds heights to %.0f cm, so with an Agent Max Step Height of %.0f it crosses ledges of nearly %.0f: set it to %.0f on the map's "
			"RecastNavMesh actor.", CellHeight, AgentStep, Crossed, Safe);
	}
	if (Walked.Count >= 2)
	{
		Found.Why = Cause::StairStepTooHigh;
		if (Walked.Highest <= Limit)
		{
			Found.Evidence.push_back(Format("The %d steps are at most %.0f cm high, but only about %.0f cm deep. A capsule %.0f cm wide rests on the edges ahead of it "
				"and has to climb more than %.0f cm at once.", Walked.Count, Walked.Highest, Walked.Tread, 2 * Map.Character.Radius, Limit));
			Found.Fix = Format("Make the steps of %s lower or deeper, or lay an invisible ramp over them, or raise the character's Max Step Height by 5 cm.", Found.Object.c_str());
			return;
		}
		Found.Evidence.push_back(Format("The highest of %d steps is %.0f cm at X=%.0f Y=%.0f Z=%.0f. The character climbs %.0f cm.", Walked.Count,
			Walked.Highest, Walked.HighestAt.X, Walked.HighestAt.Y, Walked.HighestAt.Z, Limit));
		Found.Fix = Format("Make every step of %s at most %.0f cm high, or lay an invisible ramp over it, or raise the character's Max Step Height to %.0f.%s",
			Found.Object.c_str(), Limit, std::ceil(Walked.Highest) + 1, Navmesh.c_str());
		return;
	}
	Found.Why = Cause::LedgeTooHigh;
	Found.Evidence.push_back(Format("The navmesh crosses a ledge of %.0f cm. The character climbs %.0f cm, so it can drop down here but not come back up.",
		Walked.Highest, Limit));
	Found.Fix = Format("Lower the ledge of %s to %.0f cm, add a step in front of it, or build paths again so that the navmesh does not cross.%s",
		Found.Object.c_str(), Limit, Navmesh.c_str());
}

void Examiner::ExplainBlocked(Finding& Found, const std::vector<std::int32_t>& Path)
{
	if (IsRise(Path))
	{
		ExplainRise(Found, Path);
		return;
	}
	std::vector<std::int32_t> Blocked;
	bool bOnNav = false;
	std::int32_t NoFloor = 0, Steep = 0, LooksOpen = 0;
	double Slope = 0, Rest = 0;
	for (const std::int32_t I : Path)
	{
		const Sample& Spot = Map[I];
		if (!Spot.Fits())
		{
			Blocked.push_back(I);
			LooksOpen += Spot.bSight;
			bOnNav |= Spot.OnNav();
			NoFloor += Spot.Body == Fit::NoFloor;
			Steep += Spot.Body == Fit::TooSteep;
			Slope = std::max<double>(Slope, Spot.Slope);
			Rest = std::max<double>(Rest, Spot.Body == Fit::TooHigh ? Spot.Contact - Spot.Z : 0);
		}
	}
	const auto Count = static_cast<std::int32_t>(Blocked.size());
	const double Across = Distance(Map.Position(Path.back()), Map.Position(Path.front()));
	const Body& Nav = Map.NavAgent;
	bool bHidden = false;
	const std::int32_t Object = MainObject(Blocked, bHidden);
	Found.Object = NameOf(Object);
	const char* Name = Found.Object.c_str();
	if (NoFloor * 2 > Count)
	{
		Found.Why = Cause::NavmeshWithoutFloor;
		Found.Object = "RecastNavMesh";
		Found.Evidence.push_back(Format("The navmesh spans %.0f cm where there is no floor.", Across));
		Found.Fix = "Build paths again: the floor changed after the navmesh was built. If the floor appears during play, keep AI off it until then.";
		return;
	}
	if (Steep * 2 > Count)
	{
		Found.Why = Cause::SlopeTooSteep;
		Found.Measured = Slope;
		Found.Required = Map.Character.MaxSlopeDegrees;
		Found.Unit = "degrees";
		Found.Evidence.push_back(Format("The slope is %.0f degrees. The character walks up to %.0f, the navmesh allows %.0f.", Slope,
			Map.Character.MaxSlopeDegrees, Map.NavAgent.MaxSlopeDegrees));
		Found.Fix = Format("Flatten %s to %.0f degrees", Name, std::floor(Map.Character.MaxSlopeDegrees))
			+ (bOnNav ? Format(", or set Agent Max Slope to %.0f on the map's RecastNavMesh actor and build paths again, so that paths avoid this place.",
				std::floor(Map.Character.MaxSlopeDegrees)) : ".");
		return;
	}
	if (LooksOpen * 2 > Count && UnseenObject(LineOf(Path)) >= 0)
	{
		ExplainClosed(Found, Path);
		return;
	}

	Tightness Tightest;
	Tightest.Radius = Tightest.Height = 1e30;
	for (std::size_t I = 0; I < Blocked.size(); I += Blocked.size() / 15 + 1)
	{
		const Tightness Here = MeasureFit(World, Map.Position(Blocked[I]), Map.Roomy, Map.Cell);
		if (Here.Radius < Tightest.Radius)
		{
			Tightest.Radius = Here.Radius;
			Tightest.Where = Here.Where;
			Tightest.Object = Here.Object;
		}
		Tightest.Height = std::min(Tightest.Height, Here.Height);
	}
	Found.Unit = "cm";
	if (Tightest.Height > 0 && Tightest.Height < Map.Roomy.Height)
	{
		std::int32_t Ceiling = -1;
		const double Free = std::min(LowestAlong(World, LineOf(Path), Ceiling), Map.Character.Height);
		Found.Object = NameOf(Ceiling >= 0 ? Ceiling : Object);
		Name = Found.Object.c_str();
		Found.Why = Cause::CeilingTooLow;
		Found.Measured = Free;
		Found.Required = Map.Character.Height;
		Found.Evidence.push_back(Format("The character is %.0f cm tall and only %.0f cm are free under %s.", Map.Character.Height, Free, Name));
		const bool bTooLow = Nav.Height < Map.Character.Height - 1;
		if (bOnNav)
		{
			Found.Evidence.push_back(bTooLow ? Format("The navmesh leads there because it was built for a height of %.0f cm.", Nav.Height) : std::string(OldNavmesh));
		}
		Found.Fix = Format("Raise %s by at least %.0f cm", Name, std::ceil(Map.Character.Height + Margin - Free))
			+ (!bOnNav ? "." : bTooLow ? ", or " + SetAgentSize("Height", Map.Character.Height) + ", so that paths avoid this place." : BuildAgain + std::string("."));
		return;
	}
	if (!bOnNav || PassingRadius(World, LineOf(Path), Map.Roomy) > 3)
	{
		const double Needed = 2 * Map.Character.Radius + Margin;
		const double Clear = ClearWidth(World, Tightest.Where, Map.Character, Geometry::Collision);
		Found.Why = Cause::PassageTooNarrow;
		Found.Object = NameOf(Tightest.Object >= 0 ? Tightest.Object : Object);
		Found.Measured = Clear > 0 && Clear < Needed ? Clear : 2 * Tightest.Radius;
		Found.Required = Needed;
		Found.Position = Tightest.Where;
		Found.Evidence.push_back(Format("The passage is %.0f cm wide. The character is %.0f cm wide and needs %.0f.", Found.Measured,
			2 * Map.Character.Radius, Needed));
		Found.Fix = Format("Widen the passage beside %s by %.0f cm", Found.Object.c_str(), std::ceil(Needed - Found.Measured));
		if (bOnNav)
		{
			const bool bTooThin = Nav.Radius < Map.Character.Radius - 1;
			Found.Evidence.push_back(bTooThin ? Format("The navmesh leads there because it was built for a radius of %.0f cm.", Nav.Radius) : std::string(OldNavmesh));
			Found.Fix += bTooThin ? ", or " + SetAgentSize("Radius", Map.Character.Radius) + ", so that paths avoid this place" : std::string(BuildAgain);
		}
		Found.Fix += ".";
		return;
	}
	Found.Why = Cause::ObstacleIgnoredByNavmesh;
	Found.Measured = Rest;
	Found.Required = Map.Character.StepHeight;
	Found.Evidence.push_back(Rest > 0 ? Format("%s stands on the navmesh and is %.0f cm high, too high to step on.", Name, Rest)
										  : Format("%s stands on the navmesh, so paths lead into it.", Name));
	Found.Evidence.push_back(Format("Going round it is a detour of more than 100 cm from a way that is %.0f cm long.", Across));
	Found.Fix = Format("Turn on 'Can Ever Affect Navigation' for the collision of %s, check that it blocks Pawn and that its mesh has navigation data, and build paths again. "
		"If it moves in play, set Runtime Generation of the map's RecastNavMesh actor to Dynamic.", Name);
}

void Examiner::ExplainClosed(Finding& Found, const std::vector<std::int32_t>& Path)
{
	if (IsRise(Path))
	{
		ExplainRise(Found, Path);
		return;
	}
	std::vector<std::int32_t> Blocked;
	std::copy_if(Path.begin(), Path.end(), std::back_inserter(Blocked), [this](std::int32_t I) { return !Map[I].Fits(); });
	bool bHidden = false;
	const std::int32_t Guess = MainObject(Blocked, bHidden), Unseen = UnseenObject(LineOf(Path));
	bHidden = Unseen >= 0 ? World.Describe(Unseen).bHidden : bHidden;
	Found.Object = NameOf(Unseen >= 0 ? Unseen : Guess);
	Found.Unit = "cm";
	const char* Name = Found.Object.c_str();
	const std::int32_t Middle = Blocked[Blocked.size() / 2];
	const Vec Here = Map.Position(Middle);
	const double Visible = ClearWidth(World, Here, Map.Character, Geometry::Visible);
	Found.Measured = std::floor(2 * PassingRadius(World, LineOf(Path), Map.Roomy));
	Found.Required = 2 * Map.Character.Radius + Margin;
	Found.Position = Here;
	const std::string View = Visible < 900 ? Format("The opening is %.0f cm wide to the eye", Visible) : std::string("The place is wide open to the eye");
	if (bHidden)
	{
		Found.Why = Cause::InvisibleWall;
		Found.Evidence.push_back(Format("%s, but %s blocks it and is hidden in game.", View.c_str(), Name));
		const bool bOnNav = std::any_of(Blocked.begin(), Blocked.end(), [this](std::int32_t I) { return Map[I].OnNav(); });
		Found.Fix = Format("Delete %s, or set its collision response to Pawn to Ignore. If it is meant to stop AI, %s.", Name,
			bOnNav ? "turn on 'Can Ever Affect Navigation' on it and build paths again, so that paths do not lead into it" : "leave it: paths go round it already");
		return;
	}
	Found.Why = Cause::CollisionFillsOpening;
	Found.Evidence.push_back(Format("%s, but the collision of %s leaves %.0f cm. The character needs %.0f.", View.c_str(), Name, Found.Measured, Found.Required));
	Found.Fix = Format("Replace the simple collision of the mesh used by %s: in the Static Mesh Editor remove the shape that spans the opening and add one box per solid part, "
		"or set Collision Complexity to 'Use Complex Collision As Simple'. Then build paths again.", Name);
}

/** The character could walk here. Find out what kept the navmesh away. */
void Examiner::ExplainMissing(Finding& Found, const std::vector<std::int32_t>& Path)
{
	const Body& Nav = Map.NavAgent;
	const Steps Walked = StepsAlong(Path, 0);
	Vec Tightest;
	const double Narrowest = NarrowestAlong(World, LineOf(Path), Map.Character, Tightest);
	std::int32_t Ceiling = -1;
	const double Lowest = LowestAlong(World, LineOf(Path), Ceiling);
	double Slope = 0;
	for (const std::int32_t I : Path)
	{
		Slope = std::max<double>(Slope, Map[I].Slope);
	}
	const bool bStairs = Walked.Count >= 2;
	Found.Why = bStairs ? Cause::StairsNavmeshBroken : Cause::NavmeshGap;
	Found.Object = NameOf(Map[Path[Path.size() / 2]].Object);
	Found.Unit = "cm";
	const double Gap = Distance(Map.Position(Path.front()), Map.Position(Path.back()));
	Found.Evidence.push_back(bStairs ? Format("The character can walk these %d steps of up to %.0f cm, but the navmesh is interrupted for %.0f cm.",
		Walked.Count, Walked.Highest, Gap) : Format("The character can walk here, but the navmesh is interrupted for %.0f cm.", Gap));
	const double CellSize = std::max(Input.NavCellSize, 0.0), CellHeight = std::max(Input.NavCellHeight, 0.0);
	const double Needed = NeededWidth(CellSize);
	// Recast drops floor where the steps to either side add up to more than one step height.
	const double Climb = CellHeight > 0 ? std::ceil(Nav.StepHeight / CellHeight - 0.001) * CellHeight : Nav.StepHeight;
	const auto RiseOver = [&](double Size) { return Walked.Highest * (std::floor(2 * Size / Walked.Tread) + 1); };
	if (const Opening* Closed = DoorAlong(Path))
	{
		Found.Object = Closed->Name;
		Found.Measured = Gap;
		Found.Evidence.push_back(Format("%s counts as open here, but the navmesh was built while it was closed.", Closed->Name.c_str()));
		Found.Fix = Format("Set Runtime Generation to Dynamic on the map's RecastNavMesh actor if %s opens in play, so that the navmesh follows. Or turn off 'Can Ever Affect Navigation' "
			"on the part that moves and build paths again: paths then lead through it even while it is closed.", Closed->Name.c_str());
	}
	else if (Walked.Highest > Nav.StepHeight)
	{
		Found.Measured = Walked.Highest;
		Found.Required = Nav.StepHeight;
		Found.Evidence.push_back(Format("The navmesh allows steps of %.0f cm.", Nav.StepHeight));
		Found.Fix = Format("Set Agent Max Step Height to %.0f on the map's RecastNavMesh actor and build paths again, or make the steps lower than %.0f cm.",
			std::min(std::ceil(Walked.Highest) + 1, Map.Character.StepHeight), Nav.StepHeight);
	}
	else if (Slope > Nav.MaxSlopeDegrees)
	{
		Found.Measured = Slope;
		Found.Required = Nav.MaxSlopeDegrees;
		Found.Unit = "degrees";
		Found.Evidence.push_back(Format("The slope is %.0f degrees and the navmesh allows %.0f.", Slope, Nav.MaxSlopeDegrees));
		Found.Fix = Format("Set Agent Max Slope to %.0f on the map's RecastNavMesh actor and build paths again, or flatten the slope.", std::ceil(Slope));
	}
	else if (Narrowest < Needed)
	{
		Found.Measured = Narrowest;
		Found.Position = Tightest;
		Found.Required = Needed;
		Found.Fix = Format("Widen the way by %.0f cm", std::ceil(Needed - Narrowest));
		double Finer = std::floor(CellSize);
		while (Finer >= 5 && NeededWidth(Finer) > Narrowest)
		{
			--Finer;
		}
		if (Narrowest < NeededWidth(0))
		{
			Found.Evidence.push_back(Format("The way is %.0f cm wide. An agent radius of %.0f cm needs at least %.0f.", Narrowest, Nav.Radius, NeededWidth(0)));
			Found.Required = NeededWidth(0);
			Found.Fix = Format("Widen the way by %.0f cm", std::ceil(Found.Required - Narrowest));
			if (Nav.Radius > Map.Character.Radius + 1)
			{
				Found.Fix += Format(", or, as the character is only %.0f cm wide, ", 2 * Map.Character.Radius) + SetAgentSize("Radius", Map.Character.Radius);
			}
		}
		else
		{
			Found.Evidence.push_back(Format("The way is %.0f cm wide. With cells of %.0f cm the navmesh is only sure to lead through from %.0f cm, for an agent radius of %.0f.", Narrowest,
				CellSize, Needed, Nav.Radius));
			Found.Fix += Finer >= 5 ? Format(", or lower the Cell Size of the map's RecastNavMesh actor to %.0f cm and build paths again", Finer) : std::string();
		}
		Found.Fix += ".";
	}
	else if (Lowest < Nav.Height)
	{
		Found.Measured = Lowest;
		Found.Required = Nav.Height;
		Found.Evidence.push_back(Format("The ceiling is %.0f cm high and the navmesh needs %.0f.", Lowest, Nav.Height));
		Found.Fix = Nav.Height > Map.Character.Height + 1 ? "Raise the ceiling, or " + SetAgentSize("Height", Map.Character.Height) + "." : "Raise the ceiling.";
	}
	else if (bStairs && CellSize > 0 && Walked.Tread > 1 && RiseOver(CellSize) > Climb)
	{
		Found.Measured = Walked.Highest;
		Found.Required = Nav.StepHeight;
		Found.Evidence.push_back(Format("The navmesh is built from cells of %.0f cm. Across two of them these stairs rise up to %.0f cm, more than the step height of %.0f, "
			"and the navmesh leaves out floor that is so uneven.", CellSize, RiseOver(CellSize), Nav.StepHeight));
		const double Finer = std::floor(0.4 * Walked.Tread);
		Found.Fix = std::string("On the map's RecastNavMesh actor set Ledge Slope Filter Mode to None")
			+ (Finer >= 5 ? Format(" or Cell Size to %.0f", Finer) : std::string()) + Format(", then build paths again. Or lay an invisible ramp over %s.", Found.Object.c_str());
	}
	else
	{
		Found.Measured = Gap;
		Found.Evidence.push_back("Nothing about its shape explains that: the navmesh settings allow it.");
		Found.Fix = Format("Build paths again. If the gap stays, look for a NavModifierVolume or an object with a larger navigation shape near %s, or lower the Cell Size of the "
			"map's RecastNavMesh actor to %.0f cm.", Found.Object.c_str(), std::max(5.0, std::floor(Map.Character.Radius / 4)));
	}
}
}
