#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"

struct FSVClusterData;
struct FSVClusterRegion;

/**
 * M7.4 region borders (docs/DECISIONS.md M7.4): which Region owns a zone, which Regions are neighbours, which zones each
 * server sends to a neighbour and shows from it (ghosts), and when a player is handed over. Pure; unit tested.
 */
namespace SolarVoid::Border
{
	/** Index of the Region owning Coord, or INDEX_NONE (outside every Region). */
	SOLARVOIDCORE_API int32 OwnerOf(const FSVClusterData& Cluster, const FZoneCoord& Coord);

	/** Steps from Coord to the nearest zone of Region, counting a diagonal step as one (0: Coord is in it). */
	SOLARVOIDCORE_API int32 DistanceToRegion(const FSVClusterRegion& Region, const FZoneCoord& Coord);

	/** Regions sharing an edge or a corner with Region Index (corners count: a player at a corner sees both). */
	SOLARVOIDCORE_API TArray<int32> Neighbours(const FSVClusterData& Cluster, int32 Index);

	/** From's zones within the border depth of To's zones: what From sends to To, sorted (Y, then X). */
	SOLARVOIDCORE_API TArray<FZoneCoord> SentZones(const FSVClusterData& Cluster, int32 From, int32 To);

	/** Every neighbour's zones that Index shows as ghosts, sorted. */
	SOLARVOIDCORE_API TArray<FZoneCoord> GhostZones(const FSVClusterData& Cluster, int32 Index);

	/** The zone at a world location (cm) on a grid of ZoneSizeM zones with zone (0,0) at the origin. */
	SOLARVOIDCORE_API FZoneCoord ZoneAt(const FVector& LocationCm, double ZoneSizeM);

	/** How far (m) a location is inside its zone, measured to the zone's nearest edge. */
	SOLARVOIDCORE_API double DepthInsideZoneM(const FVector& LocationCm, double ZoneSizeM);

	/**
	 * The Region a player on Self must be handed to, or INDEX_NONE: they stand in a zone another Region owns, at least
	 * the handoff margin inside it (so walking along the line does not bounce them between servers).
	 */
	SOLARVOIDCORE_API int32 HandoffTarget(const FSVClusterData& Cluster, int32 Self, const FVector& LocationCm, double ZoneSizeM);
}
