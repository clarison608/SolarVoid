#include "SVBorderRules.h"
#include "SVGameData.h"

namespace SolarVoid::Border
{
	namespace
	{
		void SortCoords(TArray<FZoneCoord>& Coords)
		{
			Coords.Sort([](const FZoneCoord& A, const FZoneCoord& B) { return A.Y != B.Y ? A.Y < B.Y : A.X < B.X; });
		}
	}

	int32 OwnerOf(const FSVClusterData& Cluster, const FZoneCoord& Coord)
	{
		for (int32 I = 0; I < Cluster.Regions.Num(); ++I)
		{
			if (Cluster.Regions[I].Contains(Coord))
			{
				return I;
			}
		}
		return INDEX_NONE;
	}

	int32 DistanceToRegion(const FSVClusterRegion& Region, const FZoneCoord& Coord)
	{
		int32 Best = MAX_int32;
		for (const TPair<FZoneCoord, FName>& Pair : Region.Types)
		{
			const int32 D = FMath::Max(FMath::Abs(Pair.Key.X - Coord.X), FMath::Abs(Pair.Key.Y - Coord.Y));
			Best = FMath::Min(Best, D);
		}
		return Best;
	}

	TArray<int32> Neighbours(const FSVClusterData& Cluster, int32 Index)
	{
		TArray<int32> Out;
		if (!Cluster.Regions.IsValidIndex(Index))
		{
			return Out;
		}
		for (int32 I = 0; I < Cluster.Regions.Num(); ++I)
		{
			if (I == Index)
			{
				continue;
			}
			for (const TPair<FZoneCoord, FName>& Pair : Cluster.Regions[Index].Types)
			{
				if (DistanceToRegion(Cluster.Regions[I], Pair.Key) == 1)
				{
					Out.Add(I);
					break;
				}
			}
		}
		return Out;
	}

	TArray<FZoneCoord> SentZones(const FSVClusterData& Cluster, int32 From, int32 To)
	{
		TArray<FZoneCoord> Out;
		if (!Cluster.Regions.IsValidIndex(From) || !Cluster.Regions.IsValidIndex(To) || From == To)
		{
			return Out;
		}
		const int32 Depth = FMath::Max(1, Cluster.DepthZones);
		for (const TPair<FZoneCoord, FName>& Pair : Cluster.Regions[From].Types)
		{
			if (DistanceToRegion(Cluster.Regions[To], Pair.Key) <= Depth)
			{
				Out.Add(Pair.Key);
			}
		}
		SortCoords(Out);
		return Out;
	}

	TArray<FZoneCoord> GhostZones(const FSVClusterData& Cluster, int32 Index)
	{
		TArray<FZoneCoord> Out;
		for (const int32 N : Neighbours(Cluster, Index))
		{
			for (const FZoneCoord& C : SentZones(Cluster, N, Index))
			{
				Out.AddUnique(C);
			}
		}
		SortCoords(Out);
		return Out;
	}

	FZoneCoord ZoneAt(const FVector& LocationCm, double ZoneSizeM)
	{
		const double SizeCm = FMath::Max(1.0, ZoneSizeM * 100.0);
		return FZoneCoord(FMath::FloorToInt32(LocationCm.X / SizeCm), FMath::FloorToInt32(LocationCm.Y / SizeCm));
	}

	double DepthInsideZoneM(const FVector& LocationCm, double ZoneSizeM)
	{
		const double SizeCm = FMath::Max(1.0, ZoneSizeM * 100.0);
		const double X = LocationCm.X - FMath::FloorToDouble(LocationCm.X / SizeCm) * SizeCm;
		const double Y = LocationCm.Y - FMath::FloorToDouble(LocationCm.Y / SizeCm) * SizeCm;
		return FMath::Min(FMath::Min(X, SizeCm - X), FMath::Min(Y, SizeCm - Y)) / 100.0;
	}

	int32 HandoffTarget(const FSVClusterData& Cluster, int32 Self, const FVector& LocationCm, double ZoneSizeM)
	{
		const int32 Owner = OwnerOf(Cluster, ZoneAt(LocationCm, ZoneSizeM));
		if (Owner == INDEX_NONE || Owner == Self)
		{
			return INDEX_NONE;
		}
		// Only the margin past the line matters: measure to the nearest edge shared with one of Self's zones (the line
		// that was crossed), not to the zone's other edges. Far from any such edge (e.g. moved by an admin) hands over.
		const FZoneCoord Here = ZoneAt(LocationCm, ZoneSizeM);
		const double SizeCm = FMath::Max(1.0, ZoneSizeM * 100.0);
		const double X = LocationCm.X - Here.X * SizeCm;
		const double Y = LocationCm.Y - Here.Y * SizeCm;
		double Inside = MAX_dbl;
		const bool bSelfValid = Cluster.Regions.IsValidIndex(Self);
		auto IsSelf = [&](int32 DX, int32 DY) { return bSelfValid && Cluster.Regions[Self].Contains(FZoneCoord(Here.X + DX, Here.Y + DY)); };
		if (IsSelf(-1, 0)) { Inside = FMath::Min(Inside, X); }
		if (IsSelf(1, 0)) { Inside = FMath::Min(Inside, SizeCm - X); }
		if (IsSelf(0, -1)) { Inside = FMath::Min(Inside, Y); }
		if (IsSelf(0, 1)) { Inside = FMath::Min(Inside, SizeCm - Y); }
		return Inside / 100.0 >= Cluster.HandoffMarginM ? Owner : INDEX_NONE;
	}
}
