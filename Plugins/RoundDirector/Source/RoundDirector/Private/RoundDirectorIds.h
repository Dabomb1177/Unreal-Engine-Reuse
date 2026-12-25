#pragma once

#include "CoreMinimal.h"

namespace RoundDirectorIds
{
/** The same for equal text in every session, which saves and rejoining players rely on. The top bit is always set. */
inline uint64 FromText(const FString& Text)
{
	const FString Lower = Text.ToLower(); // Unreal's names compare without case.
	uint64 Hash = 14695981039346656037ull;
	for (int32 i = 0; i < Lower.Len(); ++i)
	{
		Hash = (Hash ^ uint64(Lower[i])) * 1099511628211ull;
	}
	return Hash | uint64(1) << 63;
}
}
