#pragma once

#include "Core/BlackBoxTypes.h"

namespace reuse::blackbox
{
/**
 * Decides which positions of something are worth writing. A crowd that stands still costs little, and a reader
 * can still tell standing still from not having been looked at.
 */
class MotionFilter
{
public:
	/** Centimetres. */
	bool Keep(TimeUs Time, double X, double Y, double Z)
	{
		constexpr TimeUs Repeat = 5'000'000;
		const double DX = X - LastX, DY = Y - LastY, DZ = Z - LastZ; // from what was written, or slow things would never arrive
		const bool bMoved = !bWritten || DX * DX + DY * DY + DZ * DZ >= 1;
		// Coming to rest is written at once: that moment is what somebody will ask for.
		const bool bKeep = bMoved || bMoving || Time - LastTime >= Repeat;
		bMoving = bMoved;
		if (bKeep)
		{
			bWritten = true;
			LastTime = Time;
			LastX = X;
			LastY = Y;
			LastZ = Z;
		}
		return bKeep;
	}

private:
	TimeUs LastTime = 0;
	double LastX = 0, LastY = 0, LastZ = 0;
	bool bWritten = false;
	bool bMoving = false;
};
}
