#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"

class UWorld;

/**
 * Blocking geometry of one zone as this machine has it: the zone's generated shapes (minus broken cells) plus the pieces
 * players built there. Every machine must get the same hash (GAME_SPEC M5: the same blocking geometry for all players).
 */
struct SOLARVOIDBUILD_API FSVZoneBlocking
{
	int32 Pieces = 0;
	int32 Broken = 0;
	int32 Shapes = 0;
	int32 Debris = 0;
	uint64 Hash = 0;
	bool bReady = false;
};

namespace SolarVoid::BlockHash
{
	/** Counts only (cheap); bWithHash also hashes every blocking shape. */
	SOLARVOIDBUILD_API FSVZoneBlocking Measure(UWorld& World, const FZoneCoord& Coord, bool bWithHash);
}

/**
 * Test helper (-SVBlockHashLog): watches zones with built pieces or broken cells and logs
 * "SVBlockHash: <label> zone x,y pieces=P broken=B shapes=S hash=H" each time a zone has stayed unchanged for a few seconds,
 * plus the most debris chunks this machine showed at once and the longest frame while a watched zone was changing. Scripts compare the lines of the server and every client.
 */
class SOLARVOIDBUILD_API FSVBlockHashWatcher
{
public:
	void Tick(UWorld& World, float DeltaSeconds, const TCHAR* Label);
	int32 GetMaxDebris() const { return MaxDebris; }
	/** Longest frame (ms) while some watched zone was still changing (collapse waves, debris). */
	double GetLongestChangingFrameMs() const { return LongestChangingMs; }

private:
	struct FZoneWatch
	{
		int32 Pieces = -1;
		int32 Broken = -1;
		double StableFor = 0.0;
		int32 LoggedPieces = -1;
		int32 LoggedBroken = -1;
	};
	TMap<FZoneCoord, FZoneWatch> Zones;
	double Accum = 0.0;
	int32 MaxDebris = 0;
	int32 LoggedMaxDebris = -1;
	bool bChanging = false;
	double LongestChangingMs = 0.0;
	double LoggedLongestMs = 0.0;
};
