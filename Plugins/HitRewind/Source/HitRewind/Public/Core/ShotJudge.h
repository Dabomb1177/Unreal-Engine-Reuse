#pragma once

#include "Core/NetClock.h"
#include "Core/PoseHistory.h"

namespace reuse::hitrewind
{
enum class WeaponKind : std::uint8_t { Bullet, Melee, Projectile };

struct Weapon
{
	WeaponKind Kind = WeaponKind::Bullet;
	double Interval = 0.1; // seconds between shots
	double Range = 20000;
	double Radius = 0;     // of the bullet, blade or projectile
	std::int32_t Pellets = 1; // up to 32
	double SpreadDegrees = 0; // half angle of the cone
	std::int32_t MostTargets = 1; // how many bodies one pellet, swing or projectile can hit
	double PierceScale = 0.7;     // damage left after each body
	double ArcDegrees = 90;       // melee: the blade sweeps this arc, from right to left
	double TiltDegrees = 0;       // melee: 90 turns the sweep into one from top to bottom
	double SwingSeconds = 0.15;   // melee: the swing that ends when Fire is called
	double Speed = 5000;          // projectile
	double Gravity = 0;           // projectile: downwards, 980 for a thrown thing
};

struct Rules
{
	/** Never look further back than this. Leaves room for a round trip of 250 ms, 100 ms of
	 *  interpolation and some of the delay of a packet that had to be sent twice. */
	double MostRewind = 0.5;
	/** How far behind the newest update clients draw other actors. */
	double InterpolationDelay = 0;
	/** How much a claimed moment may differ from the one the measured round trip implies. The jitter
	 *  measured for the connection is added on the late side. */
	double JitterTolerance = 0.04;
	/** Older claims (a resent packet) draw on a reserve that refills by this many seconds per second. */
	double LateRefill = 0.15;
	/** Search this far around the claimed moment for the one that puts the target where it was seen. */
	double SeenWindow = 0.05;
	/** A target the shooter saw being hit may be missed by this much: bones differ a little. */
	double ClaimTolerance = 6;
	/** Believe that such a target was drawn up to MostOvershoot off its path, if moving it on from news
	 *  up to OvershootWindow old puts it there. */
	double OvershootWindow = 0.3;
	double MostOvershoot = 50;
	/** How far the shot may start from where the server had the shooter in the last OriginWindow. */
	double OriginTolerance = 80;
	double OriginWindow = 0.25;
	/** Shots may arrive this much ahead of the fire rate, plus one round trip: that is how long shots
	 *  pile up behind a lost packet. The average rate stays exact. */
	double FireRateTolerance = 0.1;
	/** A projectile starts at most this far along its way. Limits how close to a victim it appears. */
	double MostCatchUp = 0.35;
};

/** What the shooter saw being hit. A hint: it can only choose within the tolerances above. */
struct Claim
{
	TargetHandle Target;
	std::uint8_t Shape = NoShape;
	std::uint32_t Pellets = 0; // bit per pellet
	Vec3 Root;                 // where the target's root was drawn
};

struct ShotRequest
{
	std::uint32_t Sequence = 0; // counts up from 1
	std::uint8_t WeaponIndex = 0;
	Vec3 Origin;
	Vec3 Direction;
	/** ClientClock::NewestSeen minus the interpolation delay. Exactly 0 while the clock is not ready: the
	 *  measured round trip then decides alone. */
	double ViewTime = 0;
	Claim Seen;
};

enum class Verdict : std::uint8_t { Accepted, Malformed, Replayed, NotAllowed, TooFast, NoAmmo, OriginTooFar, OriginBlocked };
constexpr std::size_t VerdictCount = 8;

enum class HitOutcome : std::uint8_t
{
	Damage,
	AlreadyDead,  // it died between the moment shown to the shooter and now
	ReachedCover, // it has been behind cover for longer than its cover grace
};

/** Everything one shot did to one target. */
struct ShotHit : Hit
{
	HitOutcome Outcome = HitOutcome::Damage;
	std::uint32_t Pellets = 0; // bit per pellet
	/** Sum over the pellets of shape scale times what piercing left. Multiply with the base damage. */
	double Scale = 0;
	Vec3 Direction;
};

/** Who a shot passes through. */
struct Friends
{
	TargetHandle Self;
	std::uint8_t Team = 0;
};

struct Projectile
{
	Weapon Settings;
	Friends Spared;
	Vec3 Start, Position, Velocity;
	double Time = 0;
	double Travelled = 0;
	double Scale = 1;
	bool bFlying = false;
	bool bHitWorld = false;
	TargetHandle Struck[8]; // not hit twice
	std::int32_t StruckCount = 0;
};

struct ShotResult
{
	Verdict Decision = Verdict::Malformed;
	double Time = 0;             // the moment the shot was judged at
	std::uint32_t SpreadIndex = 0;
	std::vector<ShotHit> Hits;
	Projectile Flight;           // for a projectile: where it is now
};

/** The game's walls. */
class WorldGeometry
{
public:
	/** How far a sphere travels before something solid, at most Length. Ignores targets. */
	virtual double ClearDistance(const Vec3& Origin, const Vec3& Direction, double Length, double Radius) const = 0;

protected:
	~WorldGeometry() = default;
};

/** Facts about one player for a person to look at. Nothing here changes how shots are judged. */
struct ShooterReport
{
	enum Flag : std::uint32_t
	{
		ManyRefused = 1,     // more than 1 in 5 shots
		ShiftsTime = 2,      // more than 1 in 4 claimed moments impossible or unusual for the connection
		NeverMisses = 4,     // more than 97 in 100 shots hit
		OnlyWeakSpots = 8,   // more than 80 in 100 hits have a damage scale above 1
	};

	double Verdicts[VerdictCount] = {};
	double Hits = 0;
	double WeakSpotHits = 0;
	double ShiftedTimes = 0;
	double RewindSum = 0;
	double CorrectionSum = 0;
	double Corrections = 0;

	double Accepted() const { return Verdicts[0]; }
	double Shots() const;
	double AverageRewind() const { return Accepted() > 0 ? RewindSum / Accepted() : 0; }
	/** Average difference between the claimed moment and the one where the target was seen. If this
	 *  stays at -0.03, clients draw 0.03 s later than InterpolationDelay says. */
	double AverageCorrection() const { return Corrections > 0 ? CorrectionSum / Corrections : 0; }
	/** Set only when chance is a very unlikely explanation, so a few lucky shots raise nothing. */
	std::uint32_t Flags() const;
	/** Older shots fade, so the report describes the last thousand or two. */
	void Forget();
};

/** Server: everything known about one shooter. */
class Shooter
{
public:
	/** SpreadKey should be unpredictable. */
	explicit Shooter(std::uint64_t InSpreadKey = 0) : SpreadKey(InSpreadKey) {}

	/** Call every tick with the place shots start from. */
	void RecordOrigin(double Now, const Vec3& Origin);
	/** Rounds are counted once set; a negative number stops counting. Uncounted by default. */
	void SetAmmo(std::uint8_t WeaponIndex, std::int32_t Rounds);
	std::int32_t GetAmmo(std::uint8_t WeaponIndex) const { return WeaponIndex < Ammo.size() ? Ammo[WeaponIndex] : -1; }

	/** Its player or the clock has changed: forget what was measured. Ammunition and numbers stay. */
	void Restart();

	std::uint32_t LastSequence() const { return Highest; }
	std::uint32_t AcceptedShots() const { return Accepted; }

	LatencyMeter Latency;
	ShooterReport Report;
	Friends Spared;
	bool bMayFire = true;
	/** It shoots on the machine that judges, such as a listen server's host or a bot: no delay. */
	bool bLocal = false;

private:
	friend class ShotJudge;
	friend class ShotPredictor;
	struct Place
	{
		double Time = -std::numeric_limits<double>::infinity();
		Vec3 Position;
	};

	bool TakeSequence(std::uint32_t Sequence);
	Verdict CheckOrigin(const Vec3& Origin, double Now, const Rules& R, const WorldGeometry& World) const;
	double JudgedTime(const ShotRequest& Request, double Now, const Rules& R, const PoseHistory& History);

	std::uint64_t SpreadKey;
	std::uint32_t Highest = 0;
	std::uint64_t Seen = 0;
	std::uint32_t Accepted = 0;
	double NextShot = -1e9; // by the fire rate, counted from the start of the tolerance
	double LateReserve = 0;
	double LastShot = -1e9;
	double LastView = -1e9;
	std::array<Place, 64> Places;
	std::uint32_t NextPlace = 0;
	std::vector<std::int32_t> Ammo;
};

/** Direction of one pellet. Client and server compute the same from the same key and shot number. */
Vec3 SpreadDirection(const Vec3& Forward, double HalfAngleDegrees, std::uint64_t Key, std::uint32_t ShotIndex,
	std::uint32_t Pellet);

/** Splits a swing into straight blade movements. Time runs from 0 to 1. */
struct BladeStep
{
	double From = 0, To = 0;
	MovingCapsule Blade;
};
void SwingBlade(const Weapon& W, const Vec3& Origin, const Vec3& Direction, std::vector<BladeStep>& Out);

/** Server: decides what a shot did. */
class ShotJudge
{
public:
	explicit ShotJudge(const Rules& InRules = {});

	/** Validates, rewinds and tests. Out keeps its memory, so reuse it. */
	Verdict Judge(Shooter& By, const Weapon& W, const ShotRequest& Request, double Now, const PoseHistory& History,
		const WorldGeometry& World, ShotResult& Out);

	/** Moves a projectile to Now and appends what it hit. Call every tick while bFlying. */
	void Advance(Projectile& Flight, double Now, const PoseHistory& History, const WorldGeometry& World,
		std::vector<ShotHit>& Out);

	const Rules& GetRules() const { return R; }

private:
	void Bullets(const Shooter& By, const Weapon& W, const ShotRequest& Request, const Leniency& Seen,
		const PoseHistory& History, const WorldGeometry& World, ShotResult& Out);
	void Swing(const Shooter& By, const Weapon& W, const ShotRequest& Request, const Leniency& Seen,
		const PoseHistory& History, const WorldGeometry& World, ShotResult& Out);
	HitOutcome OutcomeOf(const Hit& Struck, const Vec3& Origin, double Now, const PoseHistory& History,
		const WorldGeometry& World);

	Rules R;
	std::vector<Hit> Found;
	std::vector<BladeStep> Steps;
	std::vector<Capsule> Shapes;
};

/** Client: numbers its shots and predicts what the server will decide. */
class ShotPredictor
{
public:
	/** The server's key for this shooter. */
	std::uint64_t SpreadKey = 0;
	Friends Spared;

	/** Another world: its clock starts from somewhere else. */
	void Restart() { Ready = -1e9; }
	bool IsReady(double Now) const { return Now >= Ready - 1e-6; }
	/** Refuses while the weapon cannot fire yet. Otherwise returns the number for the request. */
	bool TryFire(double Now, const Weapon& W, std::uint32_t& OutSequence);
	/** The number of accepted shots the server will have when it judges this one. */
	std::uint32_t SpreadIndex(std::uint32_t Sequence) const { return Accepted + (Sequence - Judged - 1); }
	/** What the shot does on this client's screen, by the same code the server uses. Screen holds the
	 *  targets as drawn at Now. Returns what to claim in the request. */
	Claim Predict(ShotJudge& Judge, const Weapon& W, const ShotRequest& Request, double Now, const PoseHistory& Screen,
		const WorldGeometry& World, ShotResult& Out) const;
	/** The server's Shooter::LastSequence and AcceptedShots, read together. Also right for a client that
	 *  takes over a shooter somebody else has used. */
	void OnServerState(std::uint32_t LastSequence, std::uint32_t AcceptedShots);
	std::uint32_t LastJudged() const { return Judged; }

private:
	std::uint32_t Next = 1;
	std::uint32_t Judged = 0;
	std::uint32_t Accepted = 0;
	double Ready = -1e9;
};
}
