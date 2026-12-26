#include "HordeNavReader.h"

#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "HordeNavCommon.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"

namespace
{
constexpr float SampleHeight = 100.f;
constexpr int32 MostSamplesPerSide = 1000;
}

void FHordeNavBuild::Run()
{
	Result = reuse::hordenav::Graph::Build(Polygons, Config);
	Polygons = {};
	bDone = true;
}

FHordeNavReader::FHordeNavReader(ANavigationData& InData, const FVector& InOrigin, float CellSize)
	: Data(&InData)
	, Origin(InOrigin)
	, Bounds(InData.GetBounds())
{
	if (const ARecastNavMesh* Mesh = Cast<ARecastNavMesh>(&InData))
	{
		Inset = Mesh->AgentRadius;
		return;
	}
	const FVector Size = Bounds.GetSize();
	Spacing = FMath::Max(CellSize, static_cast<float>(FMath::Max(Size.X, Size.Y)) / MostSamplesPerSide);
	Columns = FMath::CeilToInt32(Size.X / Spacing);
	Rows = FMath::CeilToInt32(Size.Y / Spacing);
	// A square around a sample reaches beyond what the sample proves to be walkable.
	Inset = FMath::Max(0.f, InData.GetConfig().AgentRadius - Spacing / 2);
	UE_LOG(LogHordeNav, Log, TEXT("%s is not a Recast navigation mesh: sampling it every %.0f cm"), *InData.GetName(), Spacing);
}

bool FHordeNavReader::Advance(double Seconds)
{
	const double Until = FPlatformTime::Seconds() + Seconds;
	const bool bRecast = Columns == 0;
	if (!bLinking)
	{
		if (!(bRecast ? ReadTiles(Until) : Sample(Until)))
		{
			return false;
		}
		bLinking = true;
		Next = 0;
	}
	return bRecast ? ReadTileLinks(Until) : LinkSamples(Until);
}

void FHordeNavReader::AddPolygon(const TArray<FVector>& Points)
{
	reuse::hordenav::Polygon& Polygon = Polygons.emplace_back();
	Polygon.Points.reserve(Points.Num());
	for (const FVector& Point : Points)
	{
		const FVector Local = Point - Origin;
		Polygon.Points.push_back({static_cast<float>(Local.X), static_cast<float>(Local.Y), static_cast<float>(Local.Z)});
	}
}

bool FHordeNavReader::ReadTiles(double Until)
{
	const ARecastNavMesh* Mesh = Cast<ARecastNavMesh>(Data.Get());
	const int32 Tiles = Mesh->GetNavMeshTilesCount();
	TArray<FNavPoly> Polys;
	TArray<FVector> Points;
	for (; Next < Tiles; ++Next)
	{
		if (FPlatformTime::Seconds() > Until)
		{
			return false;
		}
		Polys.Reset();
		Mesh->GetPolysInTile(Next, Polys);
		for (const FNavPoly& Poly : Polys)
		{
			Points.Reset();
			// Links inside the mesh are polygons with two corners.
			if (Mesh->GetPolyVerts(Poly.Ref, Points) && Points.Num() >= 3)
			{
				IndexOf.Add(Poly.Ref, References.Add(Poly.Ref));
				AddPolygon(Points);
			}
		}
	}
	return true;
}

bool FHordeNavReader::ReadTileLinks(double Until)
{
	const ARecastNavMesh* Mesh = Cast<ARecastNavMesh>(Data.Get());
	TArray<NavNodeRef> Around;
	for (; Next < References.Num(); ++Next)
	{
		if (Next % 64 == 0 && FPlatformTime::Seconds() > Until)
		{
			return false;
		}
		Around.Reset();
		Mesh->GetPolyNeighbors(References[Next], Around);
		for (const NavNodeRef Neighbor : Around)
		{
			if (const int32* Index = IndexOf.Find(Neighbor))
			{
				Polygons[Next].Neighbors.push_back(*Index);
			}
		}
	}
	return true;
}

bool FHordeNavReader::Sample(double Until)
{
	const UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Data->GetWorld());
	const FVector Extent(Spacing * 0.1f, Spacing * 0.1f, SampleHeight / 2);
	for (; Next < Columns * Rows; ++Next)
	{
		if (FPlatformTime::Seconds() > Until)
		{
			return false;
		}
		ColumnStart.Add(Samples.Num());
		FVector Point(Bounds.Min.X + (Next % Columns + 0.5f) * Spacing, Bounds.Min.Y + (Next / Columns + 0.5f) * Spacing, 0);
		for (Point.Z = Bounds.Min.Z; Navigation && Point.Z < Bounds.Max.Z + SampleHeight; Point.Z += SampleHeight)
		{
			FNavLocation Found;
			if (!Navigation->ProjectPointToNavigation(Point, Found, Extent, Data.Get()) || FVector::Dist2D(Found.Location, Point) > 2
				|| (Samples.Num() > ColumnStart.Last() && Found.Location.Z < Samples.Last().Z + 30))
			{
				continue;
			}
			Samples.Add(Found.Location);
			const float Half = Spacing / 2;
			AddPolygon({Found.Location + FVector(-Half, -Half, 0), Found.Location + FVector(Half, -Half, 0),
				Found.Location + FVector(Half, Half, 0), Found.Location + FVector(-Half, Half, 0)});
		}
	}
	ColumnStart.Add(Samples.Num());
	return true;
}

bool FHordeNavReader::LinkSamples(double Until)
{
	for (; Next < Columns * Rows; ++Next)
	{
		if (FPlatformTime::Seconds() > Until)
		{
			return false;
		}
		for (const int32 Other : {Next % Columns + 1 < Columns ? Next + 1 : INDEX_NONE, Next + Columns < Columns * Rows ? Next + Columns : INDEX_NONE})
		{
			for (int32 A = ColumnStart[Next]; Other != INDEX_NONE && A < ColumnStart[Next + 1]; ++A)
			{
				for (int32 B = ColumnStart[Other]; B < ColumnStart[Other + 1]; ++B)
				{
					FVector Hit;
					if (FMath::Abs(Samples[A].Z - Samples[B].Z) < Spacing && !UNavigationSystemV1::NavigationRaycast(Data->GetWorld(), Samples[A], Samples[B], Hit))
					{
						Polygons[A].Neighbors.push_back(B);
					}
				}
			}
		}
	}
	return true;
}
