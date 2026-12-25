#include "Core/PlaceMemory.h"

#include <algorithm>
#include <cstdio>

namespace reuse::antistuck
{
namespace
{
constexpr double SameSpot = 110;
constexpr double SameLevel = 90;
constexpr double SameHeading = 0.6;

const char* RepairAdvice(Cause Why)
{
	switch (Why)
	{
	case Cause::WallCorner: return "Paths cut this corner. Raise the navmesh agent radius to the capsule radius, or move the mesh.";
	case Cause::Wall: return "The path leads through something solid. Make this object affect navigation, then rebuild the navmesh.";
	case Cause::StepTooHigh: return "This ledge is higher than characters can step. Lower it, add a ramp, or lower the navmesh step height.";
	case Cause::LowObstacle: return "The path crosses a low obstacle. Make it affect navigation, or place a nav link over it.";
	case Cause::NarrowGap: return "This opening is narrower than the capsule. Widen it, or raise the navmesh agent radius so paths avoid it.";
	case Cause::CrowdJam: return "Characters block each other here. Widen the passage or offer a second route.";
	case Cause::GoalUnreachable: return "No complete route leads from here to the goal. Look for a break in the navmesh.";
	case Cause::OffNavmesh: return "Characters end up where there is no navmesh. Block the spot, or cover it with navmesh.";
	case Cause::TargetAbove: return "The path continues above without a way up. Rebuild the navmesh; check its step height and slope.";
	case Cause::TargetBelow: return "The path continues below, but characters do not walk down here. Add a nav link or a ramp.";
	case Cause::Embedded: return "Characters are inside or wedged between objects. Check collision and spawn points here.";
	case Cause::Orbiting: return "Characters circle a path point. Raise their acceleration or the acceptance radius.";
	default: return "Nothing visible explains this. Look for invisible collision.";
	}
}

void AppendQuoted(std::string& Json, const std::string& Text)
{
	Json += '"';
	for (const char C : Text)
	{
		const unsigned char Byte = static_cast<unsigned char>(C);
		if (C == '"' || C == '\\')
		{
			Json += '\\';
			Json += C;
		}
		else if (Byte < 0x20)
		{
			char Code[8];
			std::snprintf(Code, sizeof(Code), "\\u%04x", unsigned(Byte));
			Json += Code;
		}
		else
		{
			Json += C;
		}
	}
	Json += '"';
}

void AppendNumber(std::string& Json, double Value)
{
	const long long Tenths = std::llround(std::clamp(std::isfinite(Value) ? Value : 0.0, -1e14, 1e14) * 10);
	Json += std::to_string(Tenths / 10); // Not printf: its decimal separator depends on the locale.
	if (Tenths % 10 != 0)
	{
		if (Tenths < 0 && Tenths > -10)
		{
			Json.insert(Json.size() - 1, 1, '-');
		}
		Json += '.';
		Json += std::to_string(std::llabs(Tenths % 10));
	}
}
}

PlaceMemory::PlaceMemory(int InCapacity) : Capacity(std::clamp(InCapacity, 1, 1 << 16)) {}

const Place* PlaceMemory::Get(PlaceId Id) const
{
	return Id.Index >= 0 && Id.Index < Num() && Places[static_cast<std::size_t>(Id.Index)].Serial == Id.Serial
		? &Places[static_cast<std::size_t>(Id.Index)] : nullptr;
}

PlaceId PlaceMemory::Find(const Vec& Feet, const Vec& Heading) const
{
	PlaceId Best;
	double BestDistance = SameSpot;
	for (int I = 0; I < Num(); ++I)
	{
		const Place& P = Places[static_cast<std::size_t>(I)];
		if (std::fabs(P.Feet.X - Feet.X) > SameSpot || std::fabs(P.Feet.Z - Feet.Z) > SameLevel
			|| P.Heading.Dot2(Heading) < SameHeading)
		{
			continue;
		}
		const double Distance = (P.Feet - Feet).Length2();
		if (Distance < BestDistance)
		{
			BestDistance = Distance;
			Best = {I, P.Serial};
		}
	}
	return Best;
}

PlaceId PlaceMemory::Confirm(const Vec& Feet, const Vec& Heading, Cause Why, double Time)
{
	PlaceId Id = Find(Feet, Heading);
	if (!Get(Id))
	{
		if (Num() < Capacity)
		{
			Id.Index = Num();
			Places.emplace_back();
		}
		else
		{
			const auto Least = std::min_element(Places.begin(), Places.end(), [](const Place& A, const Place& B)
			{
				return A.TimesStuck != B.TimesStuck ? A.TimesStuck < B.TimesStuck : A.LastSeen < B.LastSeen;
			});
			*Least = {};
			Id.Index = static_cast<int>(Least - Places.begin());
		}
		Id.Serial = NextSerial++;
		Place& New = Places[static_cast<std::size_t>(Id.Index)];
		New.Serial = Id.Serial;
		New.Feet = Feet;
		New.Heading = Heading.Unit2();
		New.FirstSeen = Time;
	}
	Place& P = Places[static_cast<std::size_t>(Id.Index)];
	++P.TimesStuck;
	P.LastSeen = Time;
	P.Feet = P.Feet + (Feet - P.Feet) * (1.0 / std::min(P.TimesStuck, 20));
	int& Votes = P.CauseCounts[static_cast<std::size_t>(Why)];
	++Votes;
	if (P.Why == Cause::None || Votes > P.CauseCounts[static_cast<std::size_t>(P.Why)])
	{
		P.Why = Why;
	}
	return Id;
}

void PlaceMemory::Describe(PlaceId Id, double Height, double StepHeight, double Left, double Right, const std::string& Obstacle)
{
	if (Get(Id))
	{
		Place& P = Places[static_cast<std::size_t>(Id.Index)];
		P.ObstacleHeight = Height;
		P.StepHeight = StepHeight;
		P.WidthLeft = std::max(P.WidthLeft, Left);
		P.WidthRight = std::max(P.WidthRight, Right);
		if (!Obstacle.empty())
		{
			P.Obstacle = Obstacle;
		}
	}
}

void PlaceMemory::Learn(PlaceId Id, Action What, bool bWorked, const Vec* Hint)
{
	if (!Get(Id))
	{
		return;
	}
	ActionRecord& R = Places[static_cast<std::size_t>(Id.Index)].Actions[static_cast<std::size_t>(What)];
	R.Tries = R.Tries * 0.85 + 1;
	R.Wins = R.Wins * 0.85 + (bWorked ? 1 : 0);
	++R.TotalTries;
	if (bWorked)
	{
		++R.TotalWins;
		R.bHasHint = Hint != nullptr;
		R.Hint = Hint ? *Hint : Vec{};
	}
}

void PlaceMemory::RuleOut(PlaceId Id, Action What)
{
	if (Get(Id))
	{
		ActionRecord& R = Places[static_cast<std::size_t>(Id.Index)].Actions[static_cast<std::size_t>(What)];
		R.Tries = R.Tries * 0.85 + 1;
		R.Wins *= 0.85;
	}
}

void PlaceMemory::NoteEnd(PlaceId Id, bool bFreed)
{
	if (Get(Id))
	{
		Place& P = Places[static_cast<std::size_t>(Id.Index)];
		++(bFreed ? P.TimesFreed : P.TimesGivenUp);
	}
}

double PlaceMemory::Expect(PlaceId Id, Action What, double Prior) const
{
	const Place* P = Get(Id);
	if (!P)
	{
		return Prior;
	}
	const ActionRecord& R = P->Actions[static_cast<std::size_t>(What)];
	return (Prior * 1.5 + R.Wins) / (1.5 + R.Tries);
}

bool PlaceMemory::HasWayOut(PlaceId Id) const
{
	const Place* P = Get(Id);
	if (!P)
	{
		return false;
	}
	for (std::size_t I = 1; I < static_cast<std::size_t>(Action::Relocate); ++I)
	{
		if (P->Actions[I].Wins > 0.5 * P->Actions[I].Tries)
		{
			return true;
		}
	}
	return false;
}

bool PlaceMemory::CrossesPlace(const Place& At, const Vec& A, const Vec& B)
{
	constexpr double Gate = 25;
	const double From = (A - At.Feet).Dot2(At.Heading) - Gate;
	const double To = (B - At.Feet).Dot2(At.Heading) - Gate;
	if (From >= 0 || To < 0)
	{
		return false;
	}
	const Vec X = A + (B - A) * (From / (From - To)) - At.Feet;
	const double Left = X.Dot2(At.Heading.Side());
	return std::fabs(X.Z) < SameLevel && Left < std::max(At.WidthLeft, 45.0) && -Left < std::max(At.WidthRight, 45.0);
}

bool PlaceMemory::Crosses(PlaceId Id, const std::vector<Vec>& Route) const
{
	const Place* P = Get(Id);
	for (std::size_t I = 1; P && I < Route.size(); ++I)
	{
		if (CrossesPlace(*P, Route[I - 1], Route[I]))
		{
			return true;
		}
	}
	return false;
}

double PlaceMemory::RouteCost(const std::vector<Vec>& Route) const
{
	double Cost = 0;
	for (std::size_t I = 1; I < Route.size(); ++I)
	{
		Cost += (Route[I] - Route[I - 1]).Length();
	}
	for (const Place& P : Places)
	{
		for (std::size_t I = 1; I < Route.size(); ++I)
		{
			if (CrossesPlace(P, Route[I - 1], Route[I]))
			{
				Cost += 400.0 * std::min(P.TimesStuck, 10);
				break;
			}
		}
	}
	return Cost;
}

std::string PlaceMemory::Report(const std::string& Map) const
{
	std::vector<const Place*> Sorted;
	for (const Place& P : Places)
	{
		Sorted.push_back(&P);
	}
	std::stable_sort(Sorted.begin(), Sorted.end(), [](const Place* A, const Place* B)
	{
		return A->TimesStuck > B->TimesStuck;
	});

	std::string Json = "{\n\t\"map\": ";
	AppendQuoted(Json, Map);
	Json += ",\n\t\"spots\": [";
	const auto Number = [&Json](const char* Key, double Value)
	{
		Json += ", \"";
		Json += Key;
		Json += "\": ";
		AppendNumber(Json, Value);
	};
	for (const Place* P : Sorted)
	{
		Json += P == Sorted.front() ? "\n\t\t{\"location\": [" : ",\n\t\t{\"location\": [";
		AppendNumber(Json, P->Feet.X);
		Json += ", ";
		AppendNumber(Json, P->Feet.Y);
		Json += ", ";
		AppendNumber(Json, P->Feet.Z);
		Json += "], \"cause\": ";
		AppendQuoted(Json, NameOf(P->Why));
		Number("heading_degrees", std::atan2(P->Heading.Y, P->Heading.X) * 57.29577951308232);
		Number("times_stuck", P->TimesStuck);
		Number("times_freed", P->TimesFreed);
		Number("times_given_up", P->TimesGivenUp);
		Number("first_seen_s", P->FirstSeen);
		Number("last_seen_s", P->LastSeen);
		if (P->ObstacleHeight > 0)
		{
			Number("obstacle_height_cm", P->ObstacleHeight);
			Number("character_step_height_cm", P->StepHeight);
		}
		if (!P->Obstacle.empty())
		{
			Json += ", \"obstacle\": ";
			AppendQuoted(Json, P->Obstacle);
		}
		Json += ", \"actions\": {";
		bool bFirst = true;
		for (std::size_t I = 1; I < P->Actions.size(); ++I)
		{
			const ActionRecord& R = P->Actions[I];
			if (R.TotalTries > 0)
			{
				Json += bFirst ? "" : ", ";
				bFirst = false;
				AppendQuoted(Json, NameOf(static_cast<Action>(I)));
				Json += ": {\"tried\": " + std::to_string(R.TotalTries) + ", \"worked\": " + std::to_string(R.TotalWins) + "}";
			}
		}
		Json += "}, \"advice\": ";
		AppendQuoted(Json, RepairAdvice(P->Why));
		Json += "}";
	}
	Json += Sorted.empty() ? "]\n}\n" : "\n\t]\n}\n";
	return Json;
}
}
