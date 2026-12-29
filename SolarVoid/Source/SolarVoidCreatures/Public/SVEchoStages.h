#pragma once

#include "CoreMinimal.h"

struct FSVEchoData;

/** Echo stage rules from echoes.json (GAME_SPEC 5.1, 5.3). */
namespace SolarVoid::Echo
{
	/** Highest stage whose Biomass threshold is reached, ignoring any limit. */
	SOLARVOIDCREATURES_API int32 StageForBiomass(const FSVEchoData& Data, double Biomass);

	/**
	 * Stage the Echo actually has. Inside its home zone the zone state caps it
	 * (StateName = fresh/settled/overrun/critical); once it has escaped home there is no cap.
	 */
	SOLARVOIDCREATURES_API int32 EffectiveStage(const FSVEchoData& Data, double Biomass, FName HomeZoneState, bool bEscapedHome);

	/** Damage taken = incoming x (1 - armour). Weak points ignore armour and multiply. */
	SOLARVOIDCREATURES_API double DamageTaken(const FSVEchoData& Data, int32 Stage, double Incoming, bool bWeakPoint);
}
