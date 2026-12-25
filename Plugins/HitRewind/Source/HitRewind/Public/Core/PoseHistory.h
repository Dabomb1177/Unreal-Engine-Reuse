#pragma once

#include "Core/HitGeometry.h"

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace reuse::hitrewind
{
constexpr std::uint8_t NoShape = 255;
constexpr std::uint32_t MostShapes = 32;

/** Names a target. Stays harmless after the target is gone, even if its place is reused. */
struct TargetHandle
{
	std::uint32_t Slot = 0xFFFFFFFF;
	std::uint32_t Generation = 0;

	bool IsSet() const { return Slot != 0xFFFFFFFF; }
	bool operator==(const TargetHandle&) const = default;
};

struct ShapeInfo
{
	double Radius = 5;
	double DamageScale = 1;
	std::uint8_t Zone = 0;
};

struct HistoryConfig
{
	double KeepSeconds = 0.8;     // the longest rewind plus the longest swing
	double SamplesPerSecond = 30; // stored per target, whatever the rate Record is called at
	double TeleportSpeed = 5000;  // faster than this between two samples is a jump, not a movement
	std::uint32_t MostTargets = 2048;
};

/** Accept a shot that misses this one target, or this one shape of it, by up to Distance. */
struct Leniency
{
	TargetHandle Target;
	std::uint8_t Shape = NoShape;
	double Distance = 0;
	Vec3 Offset; // test the target this far from where it was, see PoseHistory::Overshoot
};

struct Hit
{
	TargetHandle Target;
	std::uint8_t Shape = 0;
	std::uint8_t Zone = 0;
	bool bEnded = false; // the target has died since
	double DamageScale = 1;
	double Distance = 0; // along the ray, or for a sweep the fraction of the step
	double Time = 0;
	Vec3 Point;
	Vec3 Normal;
};

/** Which of a target's shapes a ray meets. The part shared by the server and a client's prediction. */
bool PickShape(std::span<const ShapeInfo> Shapes, const Segment* Lines, const Vec3& Origin, const Vec3& Direction,
	double Length, double Radius, double Extra, std::uint8_t Preferred, std::uint8_t& OutShape, double& OutDistance);

/**
 * Where the hit shapes of every target were during the last moments.
 *
 * Each target has a ring of samples: a root transform and the ends of its shapes relative to the
 * root, quantised to 1/64 cm and 1/16 cm. Shapes may reach 20 m from the root. After Add, recording
 * and testing allocate nothing.
 */
class PoseHistory
{
public:
	explicit PoseHistory(const HistoryConfig& InConfig = {});

	/** Returns an unset handle when full or malformed. */
	TargetHandle Add(std::span<const ShapeInfo> Shapes);
	/** Shooters of the same Team pass through it; 0 is no team. Hits are refused once it has been
	 *  behind cover for CoverGrace seconds; infinite, never, by default. */
	void Configure(TargetHandle Handle, std::uint8_t Team, double CoverGrace);

	/** Gives a living target other shapes, in Pose for its whole past. Its path is kept, so shots that
	 *  were fired before still find it. */
	bool SetShapes(TargetHandle Handle, std::span<const ShapeInfo> Shapes, std::span<const Segment> Pose);

	/** Shape ends are relative to the root, already scaled. Times may not go backwards. */
	bool Record(TargetHandle Handle, double Time, const Transform& Root, std::span<const Segment> Shapes,
		bool bTeleported = false);

	/** The target died or left. Shots fired before this moment still meet it, marked bEnded. */
	void End(TargetHandle Handle, double Time);
	/** Frees targets that ended too long ago to be hit. Call once per tick. */
	void Expire(double Now);

	/** Hits of a ray (or a swept sphere) at one moment, nearest shape per target, in no order. Returns
	 *  how many targets needed the exact test. */
	std::uint32_t TraceRay(double Time, const Vec3& Origin, const Vec3& Direction, double Length, double Radius,
		const Leniency& Lenient, std::vector<Hit>& Out) const;

	/** Hits of something that itself moves from T0 to T1, both sides moving. At most one per target. */
	std::uint32_t Sweep(double T0, double T1, const MovingCapsule& Mover, const Leniency& Lenient,
		std::vector<Hit>& Out) const;

	/** The moment from Low to High at which the target's root was nearest to where a client saw it. */
	double MomentSeenAt(TargetHandle Handle, const Vec3& Seen, double Low, double High, double Preferred) const;

	/** A client that moves targets on with their last known velocity draws one that has turned since in a
	 *  place it never was, and blends back. Returns the offset from the root at Time to the drawn place
	 *  nearest to Seen that news up to Window old can explain: none for a target that ran straight on. */
	Vec3 Overshoot(TargetHandle Handle, const Vec3& Seen, double Time, double Window, double Most) const;

	bool RootAt(TargetHandle Handle, double Time, Transform& Out) const;
	bool ShapesAt(TargetHandle Handle, double Time, std::vector<Capsule>& Out) const;
	double CoverGraceOf(TargetHandle Handle) const;
	std::uint8_t TeamOf(TargetHandle Handle) const;
	bool IsAlive(TargetHandle Handle) const;
	std::uint32_t Num() const { return Used; }
	std::size_t MemoryBytes() const;

private:
	struct Frame
	{
		double Time = 0;
		std::int32_t Position[3] = {};
		std::int16_t Rotation[4] = {};
		float Reach = 0;     // of the farthest shape from the root
		bool bJumped = false; // nothing to interpolate between the previous sample and this one
	};
	struct PackedSegment
	{
		std::int16_t A[3], B[3];
	};
	struct Target
	{
		std::vector<ShapeInfo> Shapes;
		std::vector<Frame> Frames;
		std::vector<PackedSegment> Lines;
		std::uint32_t First = 0;
		std::uint32_t Count = 0;
		std::uint32_t UntilRefit = 0;
		std::uint32_t Generation = 1;
		double Due = 0; // when the next sample is wanted
		double EndTime = std::numeric_limits<double>::infinity();
		double CoverGrace = std::numeric_limits<double>::infinity();
		Vec3 Low, High;
		double Reach = 0;
		std::uint8_t Team = 0;
		bool bInUse = false;
		bool bForgotStart = false;
	};
	/** Contains everything the target's history touches, so one distance test rules it out. */
	struct Bound
	{
		Vec3 Centre;
		double Radius = -1;
	};
	/** A point between two samples: indices into the ring, oldest first. */
	struct Moment
	{
		std::uint32_t Before = 0;
		std::uint32_t After = 0;
		double Alpha = 0;
	};

	const Target* Find(TargetHandle Handle) const;
	std::uint32_t RingIndex(const Target& T, std::uint32_t Index) const { return (T.First + Index) % Capacity; }
	const Frame& FrameAt(const Target& T, std::uint32_t Index) const { return T.Frames[RingIndex(T, Index)]; }
	bool Locate(const Target& T, double Time, Moment& Out) const;
	Transform RootOf(const Target& T, const Moment& When) const;
	void LinesOf(const Target& T, const Moment& When, Segment* Out) const;
	static bool AreUsable(std::span<const ShapeInfo> Shapes) { return !Shapes.empty() && Shapes.size() <= MostShapes; }
	static bool AreUsable(std::span<const Segment> Pose);
	void AssignShapes(Target& T, std::span<const ShapeInfo> Shapes);
	/** Returns how far the pose reaches from the root. */
	float StorePose(Target& T, std::uint32_t Index, std::span<const Segment> Pose);
	void Refit(std::uint32_t Slot);
	void UpdateBound(std::uint32_t Slot);

	HistoryConfig Config;
	std::uint32_t Capacity;
	std::uint32_t Used = 0;
	std::vector<Target> Targets;
	std::vector<Bound> Bounds;
	std::vector<std::uint32_t> Free;
};
}
