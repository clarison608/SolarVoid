#pragma once

#include "CoreMinimal.h"
#include "SVZoneTypes.h"

class FSVGameData;
struct FSVZoneLayout;

/** What one lifecycle step decided. Zones listed together happen in the same tick. */
struct SOLARVOIDWORLD_API FSVLifecycleEvents
{
	/** Zones that collapsed now (Fade ended). Players inside die (owner ruling: collapse is instant). */
	TArray<FZoneCoord> Collapsed;
	/** Zones whose Void time ended: generate the next generation now. */
	TArray<FZoneCoord> RebuildStarted;
	/** Zones that entered Fade now. */
	TArray<FZoneCoord> FadeStarted;
};

/**
 * Server-side state machine for every zone in a Region (GAME_SPEC 3.3). Pure logic, driven by UTC time,
 * so tests can step it with any clock. The zone manager owns one and does the generation work it asks for.
 */
class SOLARVOIDWORLD_API FSVRegionLifecycle
{
public:
	/** Sets up every zone in the region profile. Saved states are kept; missing zones start Rebuilding at generation 1. */
	void Init(const FSVGameData& Data, const TMap<FZoneCoord, FSVZoneRuntimeState>& Saved);

	/** Advances every zone to Now. */
	FSVLifecycleEvents Step(const FDateTime& Now);

	/** A rebuild finished: the zone is Fresh from Now with a new lifetime (owner ruling: Rebuilding lasts as long as generation). */
	void FinishRebuild(const FZoneCoord& Coord, int32 Attempt, EDeadZone DeadZone, const FDateTime& Now);

	/** Debug: collapse after Seconds (real time). The Fade starts at once if Seconds is inside the Fade window. */
	bool SetCollapseIn(const FZoneCoord& Coord, double Seconds, const FDateTime& Now);

	FSVZoneRuntimeState* Find(const FZoneCoord& Coord) { return Zones.Find(Coord); }
	const FSVZoneRuntimeState* Find(const FZoneCoord& Coord) const { return Zones.Find(Coord); }
	const TMap<FZoneCoord, FSVZoneRuntimeState>& GetZones() const { return Zones; }
	FSVZoneTiming TimingFor(const FZoneCoord& Coord) const;

	/** Seconds until the Fade ends (collapse), or a negative number when not fading. */
	double FadeSecondsLeft(const FZoneCoord& Coord, const FDateTime& Now) const;

private:
	const FSVGameData* Data = nullptr;
	TMap<FZoneCoord, FSVZoneRuntimeState> Zones;
	/** Stable iteration order so equal timers resolve the same way every run. */
	TArray<FZoneCoord> Order;
};
