#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"
#include "SVZoneTypes.generated.h"

class FSVGameData;
struct FSVZoneData;

/**
 * Zone lifecycle (GAME_SPEC 3.3, owner rulings 2026-12-29):
 * Fresh -> Settled -> Overrun -> Critical -> Fade (last 10 min) -> [Collapse: instant event] -> Void -> Rebuilding -> Fresh.
 * Rebuilding lasts as long as generation takes; the new Fresh clock starts when the zone appears.
 */
UENUM(BlueprintType)
enum class EZoneState : uint8
{
	Fresh,
	Settled,
	Overrun,
	Critical,
	Fade,
	Void,
	Rebuilding,
};

UENUM(BlueprintType)
enum class EDeadZone : uint8
{
	None,
	Grey,
	Black,
};

/** Debug override: make generation attempts fail at a stage (GAME_SPEC 4.6 "debug command to force"). */
UENUM(BlueprintType)
enum class ESVForceFail : uint8
{
	None,
	/** Ground or crossings fail: ends in a Black Zone. */
	Ground,
	/** Buildings, loot or paths fail: ends in a Grey Zone. */
	Buildings,
};

/** Server-owned state of one zone. Times are UTC so they survive restarts (GAME_SPEC 3.3, 11.2). */
struct SOLARVOIDCORE_API FSVZoneRuntimeState
{
	FZoneCoord Coord;
	/** Permanent profile type (zone_profiles.json). A dead zone keeps the type that failed. */
	FName ProfileType;
	int32 Generation = 0;
	int32 GeneratorVersion = 0;
	/** Which generation attempt produced the layout (sub-seed index). */
	int32 Attempt = 0;
	FDateTime CreatedUtc;
	FDateTime CollapseUtc;
	FDateTime RebuildUtc;
	EZoneState State = EZoneState::Rebuilding;
	EDeadZone DeadZone = EDeadZone::None;
	bool bPermanent = false;

	/** One-shot overrides for the next rebuild only. */
	ESVForceFail ForceFail = ESVForceFail::None;
	EDeadZone ForceDead = EDeadZone::None;
};

/** Real-time durations of one zone type, after the time scale (which divides everything). */
struct SOLARVOIDCORE_API FSVZoneTiming
{
	double LifetimeSeconds = 0.0;
	double FadeSeconds = 0.0;
	double VoidSeconds = 0.0;
	bool bPermanent = false;

	static FSVZoneTiming For(const FSVGameData& Data, FName ProfileType);
};

namespace SolarVoid::ZoneClock
{
	/** State at Now, from the timestamps. A zone marked Rebuilding stays so until the manager finishes it. */
	SOLARVOIDCORE_API EZoneState StateAt(const FSVZoneRuntimeState& Zone, const FSVZoneData& Zones, const FSVZoneTiming& Timing, const FDateTime& Now);

	/** Fraction of the lifetime used, 0-1. */
	SOLARVOIDCORE_API double AgeFraction(const FSVZoneRuntimeState& Zone, const FSVZoneTiming& Timing, const FDateTime& Now);

	/** True while the zone has a world in it (not Void or Rebuilding). */
	SOLARVOIDCORE_API bool IsActive(EZoneState State);

	SOLARVOIDCORE_API const TCHAR* StateName(EZoneState State);
}

/** The one global day/night clock (GAME_SPEC 3.5). */
namespace SolarVoid::DayClock
{
	/** 0-1 through the full cycle; day is [0, DayFraction). Cycle length is already time-scaled. */
	SOLARVOIDCORE_API double Phase(const FDateTime& Now, double CycleSeconds);
	SOLARVOIDCORE_API bool IsDay(double Phase, double DayFraction);
	/** Sun elevation in degrees: 0 at sunrise, PeakDeg at noon, down to -NightDepthDeg at midnight. */
	SOLARVOIDCORE_API double SunElevationDeg(double Phase, double DayFraction, double PeakDeg, double NightDepthDeg);
}
