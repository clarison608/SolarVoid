#include "SVZoneGrid.h"
#include "SVGameData.h"

FSVZoneGrid::FSVZoneGrid(double InZoneSizeMeters)
	: ZoneSizeCentimetres(FMath::Max(InZoneSizeMeters, 1.0) * 100.0)
{
}

FSVZoneGrid FSVZoneGrid::FromSettings(const FSVServerSettings& Settings)
{
	return FSVZoneGrid(Settings.ZoneSizeMeters);
}

FZoneCoord FSVZoneGrid::WorldToZone(const FVector& WorldLocation) const
{
	return FZoneCoord(
		FMath::FloorToInt32(WorldLocation.X / ZoneSizeCentimetres),
		FMath::FloorToInt32(WorldLocation.Y / ZoneSizeCentimetres));
}

FVector FSVZoneGrid::ZoneOrigin(const FZoneCoord& Coord) const
{
	return FVector(Coord.X * ZoneSizeCentimetres, Coord.Y * ZoneSizeCentimetres, 0.0);
}

FVector FSVZoneGrid::ZoneCentre(const FZoneCoord& Coord) const
{
	return ZoneOrigin(Coord) + FVector(ZoneSizeCentimetres * 0.5, ZoneSizeCentimetres * 0.5, 0.0);
}

bool FSVZoneGrid::AreNeighbours(const FZoneCoord& A, const FZoneCoord& B)
{
	return FMath::Abs(A.X - B.X) + FMath::Abs(A.Y - B.Y) == 1;
}
