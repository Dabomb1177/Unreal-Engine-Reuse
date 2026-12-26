#include "HordeNavReader.h"

#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "HordeNavCommon.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"

using namespace reuse;

namespace
{
constexpr float SampleHeight = 100.f;
/** Samples are asked for one by one, so a large level gets fewer. */
constexpr double MostSamples = 1.5e6;
}

void FHordeNavBuild::Run()
{
	const std::vector<hordenav::Polygon> Polygons = Surface.Take();
	Fingerprint = hordenav::Surface::Fingerprint(Polygons);
	if (Fingerprint != Known)
	{
		Result = hordenav::Graph::Build(Polygons, Config, &Stats);
	}
	bDone = true;
}

FHordeNavReader::FHordeNavReader(ANavigationData& InData, const FVector& InOrigin, float CellSize, bool bSample)
	: Data(&InData)
	, Origin(InOrigin)
	, Bounds(InData.GetBounds())
{
	const ARecastNavMesh* Mesh = Cast<ARecastNavMesh>(&InData);
	if (Mesh && !bSample)
	{
		Inset = Mesh->AgentRadius;
		return;
	}
	const FVector Size = Bounds.GetSize();
	const double Layers = Size.Z / SampleHeight + 2;
	// Half a cell finds doorways of a metre that a whole cell can miss.
	Spacing = static_cast<float>(FMath::Max(CellSize / 2.0, FMath::Sqrt(Size.X * Size.Y * Layers / MostSamples)));
	Columns = FMath::Max(1, FMath::CeilToInt32(Size.X / Spacing));
	Rows = FMath::Max(1, FMath::CeilToInt32(Size.Y / Spacing));
	// A square around a sample reaches beyond what the sample proves to be walkable.
	Inset = FMath::Max(0.f, InData.GetConfig().AgentRadius - Spacing / 2);
	UE_LOG(LogHordeNav, Log, TEXT("Sampling %s every %.0f cm"), *InData.GetName(), Spacing);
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

hordenav::Vec3 FHordeNavReader::ToCore(const FVector& V) const
{
	const FVector Local = V - Origin;
	return {static_cast<float>(Local.X), static_cast<float>(Local.Y), static_cast<float>(Local.Z)};
}

FVector FHordeNavReader::ToWorld(const hordenav::Vec3& V) const
{
	return Origin + FVector(V.X, V.Y, V.Z);
}

bool FHordeNavReader::ReadTiles(double Until)
{
	const ARecastNavMesh* Mesh = Cast<ARecastNavMesh>(Data.Get());
	const int32 Tiles = Mesh->GetNavMeshTilesCount();
	TArray<FNavPoly> Polys;
	TArray<FVector> Points;
	// A tile is read at once, because its polygons are only valid until it is built again.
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
			// Links inside the mesh would be polygons with two corners.
			if (!Mesh->GetPolyVerts(Poly.Ref, Points) || Points.Num() < 3)
			{
				continue;
			}
			std::vector<hordenav::Vec3> Corners;
			for (const FVector& Point : Points)
			{
				Corners.push_back(ToCore(Point));
			}
			// The corners do not tell the height between them, the closest point does.
			const int32 Index = Surface.Add(MoveTemp(Corners), [&](hordenav::Vec3 P)
			{
				FVector OnGround;
				return Mesh->GetClosestPointOnPoly(Poly.Ref, ToWorld(P), OnGround) ? static_cast<float>(OnGround.Z - Origin.Z) : P.Z;
			});
			IndexOf.Add(Poly.Ref, Index);
			References.Add(Poly.Ref);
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
		Torn += !Mesh->GetPolyNeighbors(References[Next], Around);
		for (const NavNodeRef Neighbor : Around)
		{
			if (const int32* Index = IndexOf.Find(Neighbor))
			{
				Surface.Join(Next, *Index);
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
			Surface.Add({ToCore(Found.Location + FVector(-Half, -Half, 0)), ToCore(Found.Location + FVector(Half, -Half, 0)),
				ToCore(Found.Location + FVector(Half, Half, 0)), ToCore(Found.Location + FVector(-Half, Half, 0))});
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
					if (FMath::Abs(Samples[A].Z - Samples[B].Z) < 1.2f * Spacing + 10
						&& !UNavigationSystemV1::NavigationRaycast(Data->GetWorld(), Samples[A], Samples[B], Hit))
					{
						Surface.Join(A, B);
					}
				}
			}
		}
	}
	return true;
}
