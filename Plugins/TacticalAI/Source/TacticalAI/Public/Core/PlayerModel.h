#pragma once

#include "Core/TacticalTypes.h"

namespace reuse::tacticalai
{
struct AdaptationSettings
{
	bool bEnabled = true;
	double Strength = 0.6;      // the most any habit may shift a decision, 0 to 1
	double SecondsToLearn = 60.0; // of watching a player before habits count for half
	double ChangePerSecond = 0.02; // how fast tactics may shift
	double HalfLife = 240.0;    // seconds after which old habits count for half
};

/** Tactical leanings from -1 to 1, already limited by the settings. Zero means no opinion. */
struct Leaning
{
	double Camping = 0.0;
	double Rushing = 0.0;
	double Flanking = 0.0;
	double Range = 0.0; // positive when the player prefers to fight from far away
};

/**
 * Learns how one player fights, only from what agents see and feel. Shifts are slow and limited, so that the
 * enemies adjust instead of reading minds.
 */
class PlayerModel
{
public:
	/** An agent sees the player. Distance is to the closest agent that does; Elapsed is the time since the last report. */
	void Watch(const Vec3& Position, const Vec3& Velocity, double Distance, const Vec3& Closest, double Elapsed);
	/** The player hit an agent; bFromSide when that agent was not facing the player at all. */
	void TakeHit(bool bFromSide);
	/** The player went through a choke point. */
	void UsePassage(NodeId Choke);
	/** Moves the leaning towards what has been learned. */
	void Update(double Elapsed, const AdaptationSettings& Settings);

	const Leaning& Get() const { return Current; }
	/** The choke point that at least Share of the player's traffic went through, or NoId. */
	NodeId FavouritePassage(double Share) const;
	double SecondsWatched() const { return Watched; }

private:
	struct Passage { NodeId Choke = NoId; double Count = 0.0; };

	Leaning Current;
	Vec3 Anchor;               // where the player has been staying
	double Watched = 0.0;      // seconds, fading
	double Still = 0.0;        // seconds spent close to the anchor, fading
	double Closing = 0.0;      // seconds spent moving at an agent, fading
	double RangeSum = 0.0;     // distance multiplied by seconds, fading
	double Hits = 0.0;
	double SideHits = 0.0;
	double AtAnchor = 0.0;
	std::vector<Passage> Passages;
};
}
