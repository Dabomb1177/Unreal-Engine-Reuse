#include "Core/Examiner.h"

#include <map>

/** Turns a broken way across the map into one cause, the numbers that prove it and what to change. */
namespace reuse::mapdoctor
{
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
	bool bHidden = false;
	const std::int32_t Object = MainObject(Path, bHidden);
	Found.Unit = "cm";
	Found.Required = Limit;
	Found.Measured = Walked.Highest;
	Found.Object = NameOf(Object >= 0 ? Object : Map[Path.back()].Z > Map[Path.front()].Z ? Map[Path.back()].Object : Map[Path.front()].Object);
	const std::string Navmesh = Map.NavAgent.StepHeight > Limit + 1
		? Format(" The navmesh allows steps of %.0f cm: set Agent Max Step Height to %.0f.", Map.NavAgent.StepHeight, Limit) : std::string();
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
	Found.Fix = Format("Lower the ledge of %s to %.0f cm, add a step in front of it, or rebuild the navmesh so that it does not cross.%s",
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
	bool bHidden = false;
	const std::int32_t Object = MainObject(Blocked, bHidden);
	Found.Object = NameOf(Object);
	const char* Name = Found.Object.c_str();
	if (NoFloor * 2 > Count)
	{
		Found.Why = Cause::NavmeshWithoutFloor;
		Found.Object = "RecastNavMesh";
		Found.Evidence.push_back(Format("The navmesh spans %.0f cm where there is no floor.", Across));
		Found.Fix = "Rebuild navigation: the floor changed after the navmesh was built. If the floor appears during play, keep AI off it until then.";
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
			+ (bOnNav ? Format(", or set the navmesh Agent Max Slope to %.0f and rebuild it.", std::floor(Map.Character.MaxSlopeDegrees)) : ".");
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
		Found.Fix = Format("Raise %s by at least %.0f cm", Name, std::ceil(Map.Character.Height + Margin - Free)) + (bOnNav
			? Format(", or set the navmesh Agent Height to %.0f (now %.0f) and rebuild it so that paths avoid this place.", Map.Character.Height, Map.NavAgent.Height) : ".");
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
			Found.Evidence.push_back(Format("The navmesh goes through because it was built for a radius of %.0f cm.", Map.NavAgent.Radius));
			Found.Fix += Format(", or set the navmesh Agent Radius to %.0f and rebuild it so that paths avoid this place", std::ceil(Map.Character.Radius));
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
	Found.Fix = Format("Turn on 'Can Ever Affect Navigation' for the collision of %s and rebuild navigation. If it moves during play, set the navmesh "
		"to Dynamic Modifiers Only and give it a NavModifierComponent.", Name);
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
	const std::string Opening = Visible < 900 ? Format("The opening is %.0f cm wide to the eye", Visible) : std::string("The place is wide open to the eye");
	if (bHidden)
	{
		Found.Why = Cause::InvisibleWall;
		Found.Evidence.push_back(Format("%s, but %s blocks it and is hidden in game.", Opening.c_str(), Name));
		Found.Fix = Format("Delete %s, or set its collision response to Pawn to Ignore. If it is meant to stop AI, let it affect navigation and rebuild.", Name);
		return;
	}
	Found.Why = Cause::CollisionFillsOpening;
	Found.Evidence.push_back(Format("%s, but the collision of %s leaves %.0f cm. The character needs %.0f.", Opening.c_str(), Name, Found.Measured, Found.Required));
	Found.Fix = Format("Replace the simple collision of the mesh used by %s: remove the box that spans the opening and add one box per solid part, or use "
		"'Use Complex Collision As Simple'. Then rebuild navigation.", Name);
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
	if (Walked.Highest > Nav.StepHeight)
	{
		Found.Measured = Walked.Highest;
		Found.Required = Nav.StepHeight;
		Found.Evidence.push_back(Format("The navmesh allows steps of %.0f cm.", Nav.StepHeight));
		Found.Fix = Format("Set the navmesh Agent Max Step Height to %.0f and rebuild it, or make the steps lower than %.0f cm.",
			std::min(std::ceil(Walked.Highest) + 1, Map.Character.StepHeight), Nav.StepHeight);
	}
	else if (Slope > Nav.MaxSlopeDegrees)
	{
		Found.Measured = Slope;
		Found.Required = Nav.MaxSlopeDegrees;
		Found.Unit = "degrees";
		Found.Evidence.push_back(Format("The slope is %.0f degrees and the navmesh allows %.0f.", Slope, Nav.MaxSlopeDegrees));
		Found.Fix = Format("Set the navmesh Agent Max Slope to %.0f and rebuild it, or flatten the slope.", std::ceil(Slope));
	}
	else if (Narrowest < 2 * Nav.Radius + 2 * Margin)
	{
		Found.Measured = Narrowest;
		Found.Position = Tightest;
		Found.Required = 2 * Nav.Radius + 2 * Margin;
		Found.Evidence.push_back(Format("The way is %.0f cm wide. An agent radius of %.0f cm needs at least %.0f.", Narrowest, Nav.Radius, Found.Required));
		Found.Fix = Nav.Radius > Map.Character.Radius + 1
			? Format("Set the navmesh Agent Radius to %.0f, the radius of the character, and rebuild it, or widen the way by %.0f cm.", std::ceil(Map.Character.Radius), std::ceil(Found.Required - Narrowest))
			: Format("Widen the way by %.0f cm.", std::ceil(Found.Required - Narrowest));
	}
	else if (Lowest < Nav.Height)
	{
		Found.Measured = Lowest;
		Found.Required = Nav.Height;
		Found.Evidence.push_back(Format("The ceiling is %.0f cm high and the navmesh needs %.0f.", Lowest, Nav.Height));
		Found.Fix = Format("Set the navmesh Agent Height to %.0f and rebuild it, or raise the ceiling.", std::ceil(Map.Character.Height));
	}
	else
	{
		Found.Measured = Gap;
		Found.Evidence.push_back("Nothing about its shape explains that: the navmesh settings allow it.");
		Found.Fix = Format("Rebuild navigation. If the gap stays, look for a NavModifier or an object with a larger navigation shape near %s, and lower the navmesh "
			"Cell Size to %.0f cm.", Found.Object.c_str(), std::max(5.0, std::floor(Map.Character.Radius / 4)));
	}
}
}
