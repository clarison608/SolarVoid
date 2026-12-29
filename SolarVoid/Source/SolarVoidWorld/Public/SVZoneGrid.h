#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"

struct FSVServerSettings;

/**
 * Maps between world space (Unreal units, cm) and the zone grid (GAME_SPEC 3.1).
 * Zone (0,0) covers [0, size) on X and Y. Zone size comes from server.json.
 */
class SOLARVOIDWORLD_API FSVZoneGrid
{
public:
	explicit FSVZoneGrid(double InZoneSizeMeters);
	static FSVZoneGrid FromSettings(const FSVServerSettings& Settings);

	double ZoneSizeCm() const { return ZoneSizeCentimetres; }

	FZoneCoord WorldToZone(const FVector& WorldLocation) const;
	FVector ZoneOrigin(const FZoneCoord& Coord) const;
	FVector ZoneCentre(const FZoneCoord& Coord) const;

	/** True if the two zones share an edge (not just a corner). */
	static bool AreNeighbours(const FZoneCoord& A, const FZoneCoord& B);

private:
	double ZoneSizeCentimetres;
};
