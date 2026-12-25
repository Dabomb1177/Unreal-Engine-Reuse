#pragma once

#include "Core/AntiStuckTypes.h"

#include <array>

namespace reuse::antistuck
{
/** What stands in the way of a character that looks stuck. */
struct Contact
{
	bool bKnown = false;
	/** Something solid blocks the direction it wants to go. */
	bool bWorld = false;
	bool bInside = false;
	/** Another character is directly in front of it. */
	bool bPeer = false;
	bool bPeerParked = false;
	/** Everyone in front has a longer way to go, so it is not this character that should wait. */
	bool bGoesFirst = false;
	int PeerDepth = 0;
};

/**
 * Judges from a short history of its own movement whether a character is stuck.
 *
 * Time is credited in small pieces (see MaxCredit), so a long frame or a low tick rate delays a
 * verdict and never causes one. Movement of a platform under the character is not counted.
 */
class Detector
{
public:
	explicit Detector(const Settings& InSettings = {}) : Config(InSettings.Sanitized()) {}

	void Reset();
	/** Call at any rate. Pass a Contact whenever WantsContact() was true after the last call. */
	Motion Update(const Sample& Now, const Contact& Touch);

	Motion GetMotion() const { return State; }
	/** True while it is slow enough to be worth looking at its surroundings. */
	bool WantsContact() const { return bSuspicious; }
	/** It is slow, against something solid, for long enough to act when a way out is already known. */
	bool IsHeldAtOnce() const;
	/** 0 when it waits for nobody, otherwise 1 more than the character it waits for. */
	int QueueDepth() const { return Depth; }
	/** It hangs in the air without falling. */
	bool IsWedgedInAir() const { return State == Motion::Stuck && bInAir; }

private:
	/** History is kept as sums over at least BucketTime of credited time. */
	struct Bucket
	{
		float Time, Demand, Travel, Along, Gain, GoalTravel, Turn, SolidTime, QueueTime;
		float X, Y, Z;
		int Flips;
	};
	struct Totals : Bucket
	{
		bool bFull = false;
		double Net() const { return std::sqrt(double(X) * X + double(Y) * Y + double(Z) * Z); }
		double Progress() const;
		bool IsPushed() const { return Along <= 0 && Net() >= 0.35 * Demand; }
	};

	static constexpr int Capacity = 128;

	Totals Sum(double Seconds) const;
	void CloseBucket();
	Motion Judge(const Contact& Touch);
	Motion JudgeAir(const Sample& Now, const Vec& Own, double Credit);
	bool JudgeQueue(const Contact& Touch, double Credit);

	Settings Config;
	std::array<Bucket, Capacity> Buckets{};
	int Head = 0, Count = 0, SinceLongCheck = 0;
	Bucket Open{};
	Sample Last;
	bool bStarted = false, bSuspicious = false, bInAir = false;
	Motion State = Motion::Standing;
	int Depth = 0;
	double PeerGone = 0, ParkedFor = 0, FirstFor = 0, AirStill = 0, IdleTime = 0;
	Vec AirDrift;
};
}
