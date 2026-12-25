#pragma once

#include <algorithm>
#include <cmath>

/** Just enough vector maths for hit tests. Centimetres, unit quaternions, double precision. */
namespace reuse::hitrewind
{
struct Vec3
{
	double X = 0, Y = 0, Z = 0;
};

inline Vec3 operator+(const Vec3& A, const Vec3& B) { return {A.X + B.X, A.Y + B.Y, A.Z + B.Z}; }
inline Vec3 operator-(const Vec3& A, const Vec3& B) { return {A.X - B.X, A.Y - B.Y, A.Z - B.Z}; }
inline Vec3 operator*(const Vec3& A, double S) { return {A.X * S, A.Y * S, A.Z * S}; }
inline double Dot(const Vec3& A, const Vec3& B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }
inline Vec3 Cross(const Vec3& A, const Vec3& B)
{
	return {A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X};
}
inline double LengthOf(const Vec3& V) { return std::sqrt(Dot(V, V)); }
inline double DistanceBetween(const Vec3& A, const Vec3& B) { return LengthOf(A - B); }
inline Vec3 Mix(const Vec3& A, const Vec3& B, double Alpha) { return A + (B - A) * Alpha; }

/** Also refuses values so large that squaring them would overflow. */
inline bool IsUsable(double V) { return std::isfinite(V) && std::fabs(V) < 1e15; }
inline bool IsUsable(const Vec3& V) { return IsUsable(V.X) && IsUsable(V.Y) && IsUsable(V.Z); }

inline Vec3 Normalized(const Vec3& V, const Vec3& IfZero = {1, 0, 0})
{
	const double Size = LengthOf(V);
	return Size > 1e-12 ? V * (1.0 / Size) : IfZero;
}

/** Settings come from designers: NaN becomes the lower bound. */
inline double Bounded(double Value, double Low, double High)
{
	return Value >= Low ? std::min(Value, High) : Low;
}

struct Quat
{
	double X = 0, Y = 0, Z = 0, W = 1;
};

inline Vec3 Rotate(const Quat& Q, const Vec3& V)
{
	const Vec3 Axis{Q.X, Q.Y, Q.Z};
	const Vec3 Twice = Cross(Axis, V) * 2.0;
	return V + Twice * Q.W + Cross(Axis, Twice);
}
inline Vec3 Unrotate(const Quat& Q, const Vec3& V) { return Rotate({-Q.X, -Q.Y, -Q.Z, Q.W}, V); }

inline Quat Normalized(const Quat& Q)
{
	const double Size = std::sqrt(Q.X * Q.X + Q.Y * Q.Y + Q.Z * Q.Z + Q.W * Q.W);
	return Size > 1e-12 ? Quat{Q.X / Size, Q.Y / Size, Q.Z / Size, Q.W / Size} : Quat{};
}

/** The short way round. Accurate to a fraction of a degree for the angles between two samples. */
inline Quat Mix(const Quat& A, const Quat& B, double Alpha)
{
	const double Side = A.X * B.X + A.Y * B.Y + A.Z * B.Z + A.W * B.W < 0 ? -Alpha : Alpha;
	const double Keep = 1.0 - Alpha;
	return Normalized(Quat{A.X * Keep + B.X * Side, A.Y * Keep + B.Y * Side, A.Z * Keep + B.Z * Side,
		A.W * Keep + B.W * Side});
}

struct Transform
{
	Vec3 Position;
	Quat Rotation;

	Vec3 ToWorld(const Vec3& Local) const { return Position + Rotate(Rotation, Local); }
	Vec3 ToLocal(const Vec3& World) const { return Unrotate(Rotation, World - Position); }
};

struct Segment
{
	Vec3 A, B;
};

/** Everything within Radius of the segment. A sphere when both ends are the same point. */
struct Capsule
{
	Segment Line;
	double Radius = 0;
};
}
