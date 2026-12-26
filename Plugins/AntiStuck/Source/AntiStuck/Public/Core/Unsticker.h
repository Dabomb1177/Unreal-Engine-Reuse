#pragma once

#include "Core/PlaceMemory.h"
#include "Core/StuckDetector.h"

#include <array>
#include <memory>

namespace reuse::antistuck
{
class Planner;
class WaySearch;
struct Diagnosis;
struct Plan;
struct Situation;

/** What the character must do until the next update. */
struct Command
{
	enum class Kind : std::uint8_t
	{
		Follow,		// do what the game wants
		Steer,		// move with Velocity instead of what the game wants
		Hold,		// ignore what the game wants and stand still
		Fly,		// in the air: keep the horizontal part of Velocity
		Launch,		// leave the ground with Velocity
		Teleport,	// appear at Destination
	};
	Kind What = Kind::Follow;
	Vec Velocity;
	Vec Destination;
	/** Step height to use, 0 for the character's own. */
	double StepHeight = 0;
	/** Do not collide with other characters. */
	bool bThroughCharacters = false;
	/** Compute the path again from here; it may no longer be where the path expects it. */
	bool bRepath = false;

	// What happened in this update.
	bool bBecameStuck = false;
	bool bStartedAction = false;
	bool bFreed = false;
	bool bGaveUp = false;
};

/**
 * Watches one character and frees it when it gets stuck. Call Update at any rate while
 * IsRecovering() is false, and every frame while it is true.
 */
class Unsticker
{
public:
	/** Characters should have different seeds, so that they do not all make the same choice. */
	explicit Unsticker(std::uint32_t InSeed = 0, const Settings& InSettings = {});
	~Unsticker();
	Unsticker(Unsticker&&) noexcept;
	Unsticker& operator=(Unsticker&&) noexcept;

	Command Update(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places);
	/** Forget everything about the present situation; use it when the game takes over the character. */
	void Reset();

	/** True while it controls the movement. */
	bool IsRecovering() const { return Phase == Stage::Planning || Phase == Stage::Acting; }
	bool HasGivenUp() const { return Phase == Stage::GivenUp; }
	/** Nothing is wrong, and nothing was a moment ago. */
	bool IsWatching() const { return Phase == Stage::Watching; }
	Motion GetMotion() const { return Watch.GetMotion(); }
	/** Of the present or the last time it was stuck. */
	Cause GetCause() const { return Why; }
	Action GetAction() const { return Doing; }
	/** Others read this to know whether waiting behind this character makes sense. */
	int QueueDepth() const;
	/** Length of the way it still has to go when last seen, negative when unknown. */
	double DistanceLeft() const { return Left; }
	/**
	 * For how many seconds it has been walking by itself although nothing asked it to. A push or a slide is over
	 * soon, so beyond a few seconds something moves it that the caller does not know about.
	 */
	double MovedUnasked() const { return Unasked; }

private:
	enum class Stage : std::uint8_t { Watching, Planning, Acting, Verifying, GivenUp };

	Contact Look(const Vec& Feet, const Vec& Heading, const Body& Size, World& Around) const;
	void Describe(const Sample& Now, const Body& Size, World& Around, Situation& Who);
	void Begin(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, Command& Result);
	void PlanNext(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, double Dt, Command& Result);
	bool TryRelocate(Planner& Plans, Command& Result);
	void Act(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, double Dt, Command& Result);
	void Verify(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, double Dt, Command& Result);
	void Wait(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, Command& Result);
	bool HasPassed(const Sample& Now, const Body& Size, World& Around) const;
	/** Everything it remembers about this place moves with the platform it is on. */
	void Ride(const Vec& Carried);
	bool FarFromNav(const Sample& Now, const Body& Size, World& Around);
	/** It is beyond the point where it was stuck, in the direction it wanted to go. */
	bool IsAhead(const Sample& Now, const Body& Size) const;
	/** Behaviors ask again after a while. What was tried here must not be tried again then. */
	void CallOff(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, Command& Result);
	void Finish(PlaceMemory& Places, bool bWorked, bool bSure, Command& Result);
	void Fail(PlaceMemory& Places, bool bCounts);
	void GiveUp(PlaceMemory& Places, Command& Result);
	/** The game stopped asking it to move, and not just while it asks again. */
	bool IsCalledOff() const { return IdleTime > 0.25 && !bIdleStart; }
	bool HasTried(Action What) const { return (Visits[Here].Tried >> static_cast<int>(What)) & 1u; }

	Settings Config;
	std::uint32_t Seed;
	Detector Watch;
	Stage Phase = Stage::Watching;
	double Clock = 0, Left = -1;
	bool bStarted = false;
	/** What it saw the last time it was allowed to look. */
	Contact Seen;
	/** Where it last walked well. */
	Vec Anchor;
	bool bHasAnchor = false;

	// The present episode.
	PlaceId Where;
	Cause Why = Cause::None;
	Action Doing = Action::None;
	std::unique_ptr<Diagnosis> Found;
	std::unique_ptr<WaySearch> Search;
	/** For a character without a path: how it could reach its goal. */
	std::vector<Vec> Route;
	Vec StartFeet, StartHeading, StartGoal;
	double StartTime = 0, StartRemaining = 0;
	bool bStartPath = false, bStartGoal = false;
	/** It stood off the navmesh, where no path starts, so nothing asks it to move. */
	bool bIdleStart = false;
	bool bWedged = false;

	// The present action.
	std::unique_ptr<Plan> Doable;
	std::size_t Leg = 0;
	double PhaseTime = 0, BestDistance = 0, SinceCloser = 0, Holding = 0, Airtime = 0, NextPeerLook = 0;
	bool bInFlight = false, bLeftGround = false;

	/** An episode at one place. When its success was not sure, coming back soon means it failed. */
	struct Visit
	{
		PlaceId Where;
		double End = -1e9;
		std::uint32_t Tried = 0;
		int Detours = 0;
		/** How often it came back. Two bad places can send it to each other for ever. */
		int Returns = 0;
		Action Did = Action::None;
		bool bSure = true;
		/** The game stopped asking before anything was decided. */
		bool bCutShort = false;
	};
	std::array<Visit, 4> Visits;
	/** The present or last one. */
	std::size_t Here = 0;

	// After giving up, and between relocations.
	double RetryAt = 0, NextLook = 0, Patience = 0, LastRelocated = -1e9;
	/** Where the search for a place to relocate to goes on. */
	int NextRefuge = 0;
	Vec LastGivenUp;
	/** It has followed a path before, so it belongs on the navmesh. */
	bool bHasWalked = false;
	/** How long nothing has asked it to move. */
	double IdleTime = 0, NextNavLook = 0;
	double Unasked = 0;
	Vec UnaskedFrom;
};
}
