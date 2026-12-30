#pragma once

#include "CoreMinimal.h"
#include "SVZoneTypes.h"

class FSVGameData;

/**
 * Pure rules for people, animals and Echoes (GAME_SPEC 3.5, 5.1-5.3), testable without a world.
 * Every duration is divided by server.json time_scale (owner ruling: all durations scale in development).
 */
namespace SolarVoid::Life
{
	/** Per-person multiplier on the Exposure rate, 1 +/- person_rate_variance, from a seed (GAME_SPEC 3.5). */
	SOLARVOIDCORE_API double PersonRateScale(const FSVGameData& Data, uint64 Seed);
	/** True for 5% of people (sun.json resist_share): they never turn (GAME_SPEC 5.6). Animals never resist. */
	SOLARVOIDCORE_API bool ResistsSun(const FSVGameData& Data, uint64 Seed);

	/** Exposure gained per real second. Buildings give no shelter while sun.json buildings_shelter is false. */
	SOLARVOIDCORE_API double ExposurePerSecond(const FSVGameData& Data, bool bDay, bool bIndoors, double RateScale);
	/** Seconds from 0 to full Exposure at the given conditions. */
	SOLARVOIDCORE_API double SecondsToTurn(const FSVGameData& Data, bool bDay, bool bIndoors, double RateScale);

	/** Hunger lost per real second (owner ruling: drains like Stability). */
	SOLARVOIDCORE_API double HungerDrainPerSecond(const FSVGameData& Data);
	/** Real seconds an Echo spends feeding on a kill. */
	SOLARVOIDCORE_API double FeedSeconds(const FSVGameData& Data);

	/** Biomass from eating a person or animal (biomass.json; ordinary people count as "survivor"). Night multiplies it (sun.json). */
	SOLARVOIDCORE_API double PreyBiomass(const FSVGameData& Data, bool bAnimal, bool bNight);
	/** Biomass from eating another Echo: echo_fraction of its Biomass, at least echo_minimum. */
	SOLARVOIDCORE_API double EchoBiomass(const FSVGameData& Data, double VictimBiomass, bool bNight);
	/** Hunger restored by gaining this much Biomass, capped at the maximum. */
	SOLARVOIDCORE_API double HungerAfterFeeding(const FSVGameData& Data, double Hunger, double BiomassGained);

	/** Lifecycle state name used by echoes.json home_stage_limits (the Fade counts as critical). */
	SOLARVOIDCORE_API FName HomeLimitKey(EZoneState State);

	/** Damage an Echo of Stage takes: incoming x (1 - armour), or x weak_point_multiplier ignoring armour on a weak point (GAME_SPEC 5.1). */
	SOLARVOIDCORE_API double EchoDamageTaken(const FSVGameData& Data, int32 Stage, double Incoming, bool bWeakPoint);
}
