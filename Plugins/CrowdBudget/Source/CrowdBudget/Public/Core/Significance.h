#pragma once

#include "Core/CrowdConfig.h"

namespace reuse::crowdbudget
{
struct Vec3
{
	double X = 0;
	double Y = 0;
	double Z = 0;
};

/** A place players see from, or are at. On a server that is every player, on a client its own. */
struct Viewer
{
	std::uint32_t Id = 0;  // the same player keeps the same id, so that what it saw is remembered
	bool Local = true;     // the picture is drawn on this machine
	bool HasEyes = true;   // false for another player seen from a client: only its body matters
	bool HasBody = true;   // false for a spectator
	Vec3 Eye;
	Vec3 Forward{1, 0, 0};
	double TanHalfFov = 1; // of a cone that covers the whole screen
	Vec3 Body;
	Vec3 Velocity;
};

enum class Rendered : std::uint8_t { Unknown, No, Yes };

/** What the host tells about a character every frame. */
struct CharacterInput
{
	Vec3 Position; // centre
	Vec3 Velocity;
	float Radius = 90;                    // cm, of a sphere around it
	float Importance = 1;                 // 2 = worth twice as much as an ordinary character
	float CostWeight = 1;                 // 2 = costs twice as much
	Rendered OnLocalScreen = Rendered::Unknown; // what the renderer knows, better than a test here
	bool InCombat = false;                // attacking or being attacked
	bool Critical = false;                // gameplay depends on it
	std::uint8_t Channels = 0xff;         // bit N: channel N exists for this character
	std::uint8_t BestLevelChannels = 0;   // bit N: channel N must run at level 0 now
};

/** What one viewer remembers about one character. */
struct Sight
{
	float SinceSeen = 1e6f;  // seconds
	float SinceTested = 1e6f; // seconds since a line of sight test
	bool Occluded = false;
	bool OnScreen = false;
};

struct Significance
{
	float Visual = 0;      // 0..1, how much a change in the picture would be noticed
	float LocalVisual = 0; // the same for viewers on this machine only
	float Gameplay = 0;    // 0..1, how much a change in behaviour would matter
	bool InMelee = false;

	/** Several players notice more than one, but never more than 1. */
	void Add(const Significance& Other);
};

/** A viewer with everything that is the same for all characters worked out. */
class PreparedViewer
{
public:
	/** Previous is the direction of the frame before, to know how fast the view turns. */
	PreparedViewer(const SignificanceConfig& Config, const Viewer& View, const Vec3& Previous, float Seconds);

	Significance Judge(const CharacterInput& Character, Sight& Memory) const;
	const Vec3& Direction() const { return View.Forward; }

private:
	SignificanceConfig Config;
	Viewer View;
	float Seconds;
	double TurnRate; // radians per second
	double CosHalf;
	double SinHalf;
};

bool IsUsable(const Vec3& Value);
bool IsUsable(const Viewer& Value);
/** Same facts without values that cannot be. */
CharacterInput Sanitized(const CharacterInput& Input);
}
