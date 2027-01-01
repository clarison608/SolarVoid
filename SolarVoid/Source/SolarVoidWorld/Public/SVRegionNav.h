#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"
#include "SVZoneGrid.h"
#include "SVZoneLayout.h"

class FSVGameData;
class FSVRandom;

/**
 * Where Echoes, people and animals can walk, across the whole Region (GAME_SPEC 5.4, 5.5).
 * One grid serves every simulation level, so "never crosses water" holds the same way everywhere:
 * - fine: the zone generator's 2 m vertices, passable if reachable on foot and water there is shallower than
 *   echoes.json movement.max_water_depth_m; a vertex on a border must be passable in both zones at nearly the same height;
 * - coarse: every coarse_cell_m, linked to its 8 neighbours where the straight fine line between them is passable.
 * Void, Rebuilding and Black Zones are closed; Grey Zones are open (GAME_SPEC 4.6). Pure C++, game thread, no world needed.
 */
class SOLARVOIDWORLD_API FSVRegionNav
{
public:
	/** Region from MinCoord, Width x Height zones. Every layout set later must use the same zone size and cell. */
	void Init(const FSVGameData& Data, const FZoneCoord& MinCoord, int32 Width, int32 Height);

	/** A zone's walkable state changed. Layout null, or bOpen false, closes the zone. */
	void SetZone(const FZoneCoord& Coord, TSharedPtr<const FSVZoneLayout> Layout, bool bOpen);
	/**
	 * M6.7: SetZone without the coarse graph (the expensive part in a 1,000 m zone); returns the coarse rows left to rebuild
	 * with RebuildCoarseRows, a band at a time. Until then paths treat the zone as they did before.
	 */
	FIntRect SetZoneDeferred(const FZoneCoord& Coord, TSharedPtr<const FSVZoneLayout> Layout, bool bOpen);
	/** Rebuilds coarse rows FromRow..ToRow of Range (inclusive). */
	void RebuildCoarseRows(const FIntRect& Range, int32 FromRow, int32 ToRow);
	bool IsZoneOpen(const FZoneCoord& Coord) const;
	/**
	 * Structures changed in an open zone (GAME_SPEC 9.2: navigation follows built and destroyed structures). Boxes are
	 * zone-local metres. Cleared boxes (broken ground-floor cells) become walkable where the ground allows; blocked boxes
	 * (built pieces on the ground) are closed. Both replace the previous lists; SetZone keeps them for the same layout.
	 */
	void SetZoneObstacles(const FZoneCoord& Coord, const TArray<FBox2D>& BlockedM, const TArray<FBox2D>& ClearedM);
	TSharedPtr<const FSVZoneLayout> GetLayout(const FZoneCoord& Coord) const;

	/** Increases whenever the walkable area changes (routes older than this may cross a closed zone). */
	int64 GetVersion() const { return Version; }

	const FSVZoneGrid& GetGrid() const { return Grid; }
	FZoneCoord ZoneAt(const FVector& WorldCm) const { return Grid.WorldToZone(WorldCm); }
	bool InRegion(const FZoneCoord& Coord) const;

	/** True if the nearest fine vertex is walkable. */
	bool IsPassable(const FVector& WorldCm) const;
	/** True where the water is deeper than an Echo will wade (or the point is outside any open zone's ground). */
	bool IsDeepWaterAt(const FVector& WorldCm) const;
	/** Ground height in cm under a point of an open zone; false if none. */
	bool GroundZ(const FVector& WorldCm, double& OutZ) const;

	/** True if a straight walk from A to B stays on walkable ground (checked every half cell). */
	bool LineClear(const FVector& A, const FVector& B) const;
	/** Nearest walkable vertex within MaxRadiusCm; Out has ground height. */
	bool NearestPassable(const FVector& At, double MaxRadiusCm, FVector& Out) const;
	/** A random walkable vertex within RadiusCm of At (ground height). */
	bool RandomPassableNear(const FVector& At, double RadiusCm, FSVRandom& Rng, FVector& Out) const;

	/**
	 * Route on the coarse graph from From to (the walkable point nearest) To. Points are on the ground, cm,
	 * starting after From; every leg is LineClear. False if no route within MaxNodes expansions.
	 */
	bool FindPath(const FVector& From, const FVector& To, int32 MaxNodes, TArray<FVector>& OutPoints) const;

	int32 CoarseNodeCount() const { return CoarseW * CoarseH; }
	/** True if some route could join the two points (same connected area of the coarse graph). Cheap: no search. */
	bool MaybeConnected(const FVector& A, const FVector& B) const;

private:
	struct FZoneSlot
	{
		TSharedPtr<const FSVZoneLayout> Layout;
		TArray<uint8> Passable;
		/** Walkable before structures changed. */
		TArray<uint8> BasePassable;
		/** Ground shallow enough to walk, ignoring buildings (for cleared cells). */
		TArray<uint8> GroundOk;
		TArray<FBox2D> Blocked;
		TArray<FBox2D> Cleared;
		bool bOpen = false;
	};

	const FZoneSlot* Slot(int32 ZX, int32 ZY) const;
	bool VertexPassable(int32 GX, int32 GY, double* OutHeightM = nullptr) const;
	bool StepClear(int32 AX, int32 AY, int32 BX, int32 BY) const;
	FVector VertexWorld(int32 GX, int32 GY, double HeightM) const;
	bool WorldToVertex(const FVector& WorldCm, int32& OutGX, int32& OutGY) const;
	void RebuildCoarse(int32 MinCX, int32 MinCY, int32 MaxCX, int32 MaxCY);
	void ApplyObstacles(FZoneSlot& S) const;
	bool CoarseEdge(int32 CX, int32 CY, int32 Dir) const;
	int32 NearestCoarse(const FVector& WorldCm, bool bNeedLine) const;
	/** Labels each coarse node with its connected area (recomputed lazily after the walkable area changes). */
	void EnsureAreas() const;

	FSVZoneGrid Grid = FSVZoneGrid(256.0);
	FZoneCoord MinZone;
	int32 ZonesW = 0;
	int32 ZonesH = 0;
	int32 N = 0;
	double CellM = 2.0;
	int32 K = 4;
	double MaxWaterDepthM = 0.3;
	double MaxBorderStepM = 1.0;
	double MaxSlopeStepM = 1.0;
	int32 VertsW = 0;
	int32 VertsH = 0;
	int32 CoarseW = 0;
	int32 CoarseH = 0;
	TArray<FZoneSlot> Zones;
	/** Per coarse node: bit 7 = passable; bits 0-6 unused; edges are in CoarseEdges. */
	TArray<uint8> CoarsePassable;
	/** Per coarse node: bit d set if the edge in direction d (0..7) is walkable. */
	TArray<uint8> CoarseEdges;
	int64 Version = 0;
	/** Connected area per coarse node (INDEX_NONE where impassable), valid for AreasVersion. */
	mutable TArray<int32> Areas;
	mutable int64 AreasVersion = -1;
};
