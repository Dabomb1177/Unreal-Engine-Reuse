#pragma once

#include "Core/HitMath.h"
#include "CoreMinimal.h"

namespace HitRewindConvert
{
inline reuse::hitrewind::Vec3 ToCore(const FVector& V) { return {V.X, V.Y, V.Z}; }
inline FVector ToUnreal(const reuse::hitrewind::Vec3& V) { return FVector(V.X, V.Y, V.Z); }
inline reuse::hitrewind::Transform ToCore(const FTransform& T)
{
	const FQuat Q = T.GetRotation();
	return {ToCore(T.GetLocation()), {Q.X, Q.Y, Q.Z, Q.W}};
}
}
