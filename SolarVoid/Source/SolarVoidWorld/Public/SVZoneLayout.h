#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"
#include "SVZoneTypes.h"

/**
 * The result of generating one zone (GAME_SPEC 4.3). Pure data, zone-local METRES:
 * x and y run 0..SizeM from the zone's south-west corner, z is height.
 * The server and every client build the same layout from the same compact description.
 */

/** Zone edges. South = y 0 (neighbour Y-1), North = y max (Y+1), West = x 0 (X-1), East = x max (X+1). */
enum class ESVEdge : uint8
{
	South,
	North,
	West,
	East,
};

/** A guaranteed crossing on one edge (GAME_SPEC 4.4). Along = metres along the edge from its low end (x for S/N, y for W/E). */
struct SOLARVOIDWORLD_API FSVCrossing
{
	ESVEdge Edge = ESVEdge::South;
	double CenterM = 0.0;
	double WidthM = 0.0;
	double HeightM = 0.0;
};

/** What both zones of one border agree on, computed from the border hash only. */
struct SOLARVOIDWORLD_API FSVBorder
{
	double BaseM = 0.0;
	/** Centre, width, height; Edge is filled in per zone. */
	TArray<FSVCrossing> Crossings;
};

/** An oriented box: buildings cells, rubble, props. */
struct SOLARVOIDWORLD_API FSVBox
{
	FVector Center = FVector::ZeroVector;
	FVector HalfExtent = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
	FName Visual;
	/** False for cosmetic shapes players walk through (Grey Zone remains). */
	bool bBlocking = true;

	/** Metres; scale = size in metres, which fits the engine's 1 m basic shapes. */
	FTransform ToTransform() const { return FTransform(Rotation, Center, HalfExtent * 2.0); }
};

struct SOLARVOIDWORLD_API FSVBuildingCell
{
	/** Support-cell coordinates inside the building (x, y, floor). */
	FIntVector Cell = FIntVector::ZeroValue;
	FVector Center = FVector::ZeroVector;
	bool bInsideZone = true;
	bool bStanding = true;
};

struct SOLARVOIDWORLD_API FSVBuilding
{
	FName Material;
	/** South-west corner, metres. */
	FVector2D Origin = FVector2D::ZeroVector;
	int32 SizeX = 0;
	int32 SizeY = 0;
	int32 Floors = 0;
	double BaseM = 0.0;
	/** Sliced by the zone border (GAME_SPEC 4.4). */
	bool bCut = false;
	TArray<FSVBuildingCell> Cells;

	FVector Center() const;
	int32 NumFallen() const;
};

/** One rubble chunk of a cut building: where it starts (in the building) and where it ends (on the ground). */
struct SOLARVOIDWORLD_API FSVRubblePiece
{
	int32 Building = INDEX_NONE;
	FVector StartCenter = FVector::ZeroVector;
	FVector FinalCenter = FVector::ZeroVector;
	FVector HalfExtent = FVector::ZeroVector;
	FRotator FinalRotation = FRotator::ZeroRotator;
	double DelayS = 0.0;
	double DurationS = 0.0;
	FName Visual;

	/** Staged collapse pose at Seconds after it began. Ends exactly on the final pose. */
	FTransform PoseAt(double Seconds) const;
	FTransform FinalPose() const;
};

struct SOLARVOIDWORLD_API FSVMarker
{
	FVector Location = FVector::ZeroVector;
	/** loot_container, fuel_station (M6.5: a gas station box), person, animal. */
	FName Kind;
};

struct SOLARVOIDWORLD_API FSVZoneLayout
{
	FZoneCoord Coord;
	FName ProfileType;
	int32 Generation = 0;
	int32 Attempt = 0;
	int32 GeneratorVersion = 0;
	EDeadZone DeadZone = EDeadZone::None;

	double SizeM = 0.0;
	double CellM = 0.0;
	/** Half size of one building support cell (x, y) and one floor (z), metres. */
	FVector BuildingCellHalf = FVector::ZeroVector;
	/** Vertices per side (SizeM / CellM + 1). */
	int32 N = 0;
	TArray<float> Heights;
	bool bHasWater = false;
	double WaterLevelM = 0.0;
	/** Per vertex: 1 if road. */
	TArray<uint8> Road;
	/** Per vertex: 1 if a player can stand here and reach the crossings (server-side, filled by validation). */
	TArray<uint8> Reachable;

	TArray<FSVCrossing> Crossings;
	TArray<FSVBuilding> Buildings;
	TArray<FSVRubblePiece> Rubble;
	TArray<FSVBox> Props;
	/** M6.5: where the server puts a car or motorbike (on roads; a car's size). */
	TArray<FSVBox> VehicleSpots;
	/** M6.5: gas stations (centre on the ground; X along the road, Y away from it). Their pumps are props. */
	TArray<FSVBox> FuelStations;
	/** Server only: built from the secret seed and never sent to clients (GAME_SPEC 10). */
	TArray<FSVMarker> LootContainers;
	TArray<FSVMarker> SpawnPoints;

	/** Hash of everything a client rebuilds (terrain, roads, buildings, rubble, props). */
	uint64 VisualHash = 0;
	/** VisualHash plus the server-only markers. */
	uint64 FullHash = 0;

	double GenerationMs = 0.0;
	int32 AttemptsTried = 0;
	TArray<FString> AttemptFailures;

	int32 Index(int32 I, int32 J) const { return I + J * N; }
	double HeightAtVertex(int32 I, int32 J) const { return Heights[Index(I, J)]; }
	/** Bilinear ground height at a zone-local point. */
	double HeightAt(double X, double Y) const;
	bool IsWater(int32 I, int32 J) const { return bHasWater && HeightAtVertex(I, J) < WaterLevelM; }
	/** Longest staged collapse among cut buildings, seconds. */
	double CollapseDurationS() const;
	/** Approximate memory used, bytes (GAME_SPEC 11.5 budget check). */
	int64 ApproxBytes() const;
};
