#pragma once

#include "Core/HordeNavSurface.h"
#include "CoreMinimal.h"
#include "NavigationData.h"

#include <atomic>

class UNavigationSystemV1;

/** Turns polygons into a graph on another thread. */
struct FHordeNavBuild
{
	reuse::hordenav::Surface Surface;
	reuse::hordenav::GraphConfig Config;
	/** Fingerprint of the surface in use. The same one again is not worth a new graph. */
	std::uint64_t Known = 0;

	std::unique_ptr<reuse::hordenav::Graph> Result;
	reuse::hordenav::BuildStats Stats;
	std::uint64_t Fingerprint = 0;
	std::atomic<bool> bDone{false};

	void Run();
};

/**
 * Copies the walkable surface out of navigation data, a little at a time: the polygons of a Recast navigation
 * mesh, or, for anything else and on request, points on a grid found through the public navigation system.
 */
class FHordeNavReader
{
public:
	FHordeNavReader(ANavigationData& InData, const FVector& InOrigin, float CellSize, bool bSample);

	/** Works for about this long. True when there is nothing left to read. */
	bool Advance(double Seconds);
	/** False when the navigation data has gone away. */
	bool IsValid() const { return Data.IsValid(); }
	/** The navigation mesh changed while it was read, so parts of it are missing. */
	bool IsTorn() const { return Torn > 0; }

	reuse::hordenav::Surface Surface;
	/** How far the polygons stay away from walls. */
	float Inset = 0.f;

private:
	bool ReadTiles(double Until);
	bool ReadTileLinks(double Until);
	bool Sample(double Until);
	bool LinkSamples(double Until);
	reuse::hordenav::Vec3 ToCore(const FVector& V) const;
	FVector ToWorld(const reuse::hordenav::Vec3& V) const;

	TWeakObjectPtr<ANavigationData> Data;
	FVector Origin;
	int32 Next = 0;
	int32 Torn = 0;
	bool bLinking = false;

	/** Recast: the reference of each polygon, and back. */
	TArray<uint64> References;
	TMap<uint64, int32> IndexOf;

	/** Points on a grid, column by column. */
	FBox Bounds;
	float Spacing = 0.f;
	int32 Rows = 0, Columns = 0;
	TArray<int32> ColumnStart;
	TArray<FVector> Samples;
};
