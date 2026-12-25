#pragma once

#include "Core/AntiStuckTypes.h"

#include <array>

namespace reuse::antistuck
{
struct ActionRecord
{
	/** Recent outcomes count more, so a place that changed (a door opened) is learned again. */
	double Tries = 0;
	double Wins = 0;
	int TotalTries = 0;
	int TotalWins = 0;
	/** Where the last success led to. */
	bool bHasHint = false;
	Vec Hint;
};

/** A spot where characters got stuck while they wanted to go in one direction. */
struct Place
{
	Vec Feet;
	Vec Heading;
	Cause Why = Cause::None;
	std::array<int, static_cast<std::size_t>(Cause::Count)> CauseCounts{};
	std::array<ActionRecord, static_cast<std::size_t>(Action::Count)> Actions{};
	int TimesStuck = 0;
	int TimesFreed = 0;
	int TimesGivenUp = 0;
	double FirstSeen = 0;
	double LastSeen = 0;
	/** How far the obstacle reaches to each side, and how high; 0 when that is not known. */
	double WidthLeft = 0;
	double WidthRight = 0;
	double ObstacleHeight = 0;
	/** Of the last character that got stuck here. */
	double StepHeight = 0;
	std::string Obstacle;
	std::uint32_t Serial = 0;
};

/** Refers to a place; stays harmless when that place has been forgotten. */
struct PlaceId
{
	int Index = -1;
	std::uint32_t Serial = 0;
};

/** What every character learned about the places where they got stuck. One per world. */
class PlaceMemory
{
public:
	explicit PlaceMemory(int InCapacity = 1024);

	PlaceId Find(const Vec& Feet, const Vec& Heading) const;
	const Place* Get(PlaceId Id) const;
	/** Someone is stuck here. Creates the place when it is new, and forgets the least useful one when full. */
	PlaceId Confirm(const Vec& Feet, const Vec& Heading, Cause Why, double Time);
	void Describe(PlaceId Id, double Height, double StepHeight, double Left, double Right, const std::string& Obstacle);
	void Learn(PlaceId Id, Action What, bool bWorked, const Vec* Hint);
	/** No way was found to do it here, so the next character should begin with something else. */
	void RuleOut(PlaceId Id, Action What);
	void NoteEnd(PlaceId Id, bool bFreed);

	/** Expected chance that an action works here; Prior is what to assume without experience. */
	double Expect(PlaceId Id, Action What, double Prior) const;
	/** An action other than Relocate has worked here, and still does more often than not. */
	bool HasWayOut(PlaceId Id) const;
	bool Crosses(PlaceId Id, const std::vector<Vec>& Route) const;
	/** Length of a route plus a penalty for every known bad place it leads through. */
	double RouteCost(const std::vector<Vec>& Route) const;

	int Num() const { return static_cast<int>(Places.size()); }
	const std::vector<Place>& All() const { return Places; }
	/** JSON for whoever repairs the map: worst places first. */
	std::string Report(const std::string& Map) const;

private:
	static bool CrossesPlace(const Place& At, const Vec& A, const Vec& B);

	std::vector<Place> Places;
	int Capacity;
	std::uint32_t NextSerial = 1;
};
}
