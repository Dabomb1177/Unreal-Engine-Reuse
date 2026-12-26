#pragma once

#include "Core/HordeNavGraph.h"
#include "CoreMinimal.h"
#include "NavigationData.h"

#include <atomic>

/** Turns polygons into a graph on another thread. */
struct FHordeNavBuild
{
	std::vector<reuse::hordenav::Polygon> Polygons;
	reuse::hordenav::GraphConfig Config;
	std::unique_ptr<reuse::hordenav::Graph> Result;
	std::atomic<bool> bDone{false};

	void Run();
};

/** Copies the walkable surface out of navigation data, a little at a time. */
class FHordeNavReader
{
public:
	FHordeNavReader(ANavigationData& InData, const FVector& InOrigin, float CellSize);

	/** Works for about this long. True when there is nothing left to read. */
	bool Advance(double Seconds);
	/** False when the navigation data has gone away. */
	bool IsValid() const { return Data.IsValid(); }

	std::vector<reuse::hordenav::Polygon> Polygons;
	/** How far the polygons stay away from walls. */
	float Inset = 0.f;

private:
	bool ReadTiles(double Until);
	bool ReadTileLinks(double Until);
	bool Sample(double Until);
	bool LinkSamples(double Until);
	void AddPolygon(const TArray<FVector>& Points);

	TWeakObjectPtr<ANavigationData> Data;
	FVector Origin;
	int32 Next = 0;
	bool bLinking = false;

	/** Recast: the reference of each polygon, and back. */
	TArray<uint64> References;
	TMap<uint64, int32> IndexOf;

	/** Anything else: points on a grid, column by column. */
	FBox Bounds;
	float Spacing = 0.f;
	int32 Rows = 0, Columns = 0;
	TArray<int32> ColumnStart;
	TArray<FVector> Samples;
};
