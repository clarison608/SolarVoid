#include "SVEchoStages.h"
#include "SVGameData.h"

namespace SolarVoid::Echo
{
	int32 StageForBiomass(const FSVEchoData& Data, double Biomass)
	{
		int32 Stage = Data.Stages.IsEmpty() ? 0 : Data.Stages[0].Stage;
		for (const FSVEchoStageDef& Def : Data.Stages)
		{
			if (Biomass >= Def.Biomass)
			{
				Stage = Def.Stage;
			}
		}
		return Stage;
	}

	int32 EffectiveStage(const FSVEchoData& Data, double Biomass, FName HomeZoneState, bool bEscapedHome)
	{
		// Stages that do not exist yet (max_stage_enabled) are never reached; Biomass keeps accumulating.
		const int32 ByBiomass = Data.MaxStageEnabled > 0 ? FMath::Min(StageForBiomass(Data, Biomass), Data.MaxStageEnabled) : StageForBiomass(Data, Biomass);
		if (bEscapedHome)
		{
			return ByBiomass;
		}
		const int32* Limit = Data.HomeStageLimits.Find(HomeZoneState);
		return Limit ? FMath::Min(ByBiomass, *Limit) : ByBiomass;
	}

	double DamageTaken(const FSVEchoData& Data, int32 Stage, double Incoming, bool bWeakPoint)
	{
		if (bWeakPoint)
		{
			return Incoming * Data.WeakPointMultiplier;
		}
		const FSVEchoStageDef* Def = Data.Stages.FindByPredicate([Stage](const FSVEchoStageDef& D) { return D.Stage == Stage; });
		return Def ? Incoming * (1.0 - Def->Armour) : Incoming;
	}
}
