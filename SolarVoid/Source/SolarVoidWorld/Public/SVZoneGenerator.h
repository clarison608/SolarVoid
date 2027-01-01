#pragma once

#include "CoreMinimal.h"
#include "SVZoneLayout.h"

class FSVGameData;

/** Everything needed to (re)build one zone. The server publishes these fields; clients rebuild from them (GAME_SPEC 4.3 step 10). */
struct SOLARVOIDWORLD_API FSVGenRequest
{
	uint64 WorldSeed = 0;
	FZoneCoord Coord;
	int32 Generation = 1;
	FName ProfileType;

	/** Server-only secret for loot and spawns (GAME_SPEC 10). Ignored unless bServerContent. */
	uint64 SecretSeed = 0;
	/** Build loot containers and spawn points. Clients never do. */
	bool bServerContent = true;

	/** Debug: make attempts fail at a stage (GAME_SPEC 4.6). */
	ESVForceFail ForceFail = ESVForceFail::None;
	/** How many attempts the forced failure applies to (default: all of them). */
	int32 ForceFailAttempts = MAX_int32;
	/** Debug: skip generation and build this dead zone. */
	EDeadZone ForceDead = EDeadZone::None;

	/** Client replay of the server's result: build exactly this attempt (or this dead zone) without retrying. */
	int32 ReplayAttempt = INDEX_NONE;
	EDeadZone ReplayDead = EDeadZone::None;
};

/**
 * Deterministic zone generator (GAME_SPEC 4). Pure C++, safe to run off the game thread.
 * Same seed + generator version + data version = same layout. One random stream per subsystem.
 */
class SOLARVOIDWORLD_API FSVZoneGenerator
{
public:
	/** Bump whenever a change alters layouts for the same seed. */
	static constexpr int32 Version = 3; // 3: M6.5 vehicle spots and gas stations. M6.7 changed only zones larger than settlement_max_m (none saved before it), so the version stays.

	static FSVZoneLayout Generate(const FSVGameData& Data, const FSVGenRequest& Request);

	/** The shared border between two zones: depends only on the world seed and the two coordinates. */
	static FSVBorder ComputeBorder(const FSVGameData& Data, uint64 WorldSeed, const FZoneCoord& A, const FZoneCoord& B);

	static FZoneCoord Neighbour(const FZoneCoord& Coord, ESVEdge Edge);
	static ESVEdge Opposite(ESVEdge Edge);
	static const TCHAR* EdgeName(ESVEdge Edge);

	/** Heights of the vertex row on one edge, ordered by position along the edge (low end first). */
	static TArray<double> EdgeHeights(const FSVZoneLayout& Layout, ESVEdge Edge);

	/** Allowed height range of every vertex on an edge (both zones get the same range). */
	static void EdgeRange(const FSVGameData& Data, const FSVBorder& Border, double& OutLo, double& OutHi);
};
