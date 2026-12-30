#include "SVLifeRules.h"
#include "SVGameData.h"
#include "SVSeed.h"

namespace SolarVoid::Life
{
	namespace
	{
		double Scale(const FSVGameData& Data)
		{
			return Data.Server.TimeScale > 0.0 ? Data.Server.TimeScale : 1.0;
		}

		double Unit(uint64 Seed)
		{
			return double(Seed::Mix(Seed) >> 11) / double(1ull << 53);
		}
	}

	double PersonRateScale(const FSVGameData& Data, uint64 Seed)
	{
		return 1.0 + Data.Sun.PersonRateVariance * (2.0 * Unit(Seed) - 1.0);
	}

	bool ResistsSun(const FSVGameData& Data, uint64 Seed)
	{
		return Unit(Seed::Combine(Seed, 0x5e5157ull)) < Data.Echoes.People.ResistShare;
	}

	double ExposurePerSecond(const FSVGameData& Data, bool bDay, bool bIndoors, double RateScale)
	{
		const TCHAR* Key = !bDay ? TEXT("night") : (bIndoors && Data.Sun.bBuildingsShelter) ? TEXT("day_indoors") : TEXT("day_outdoors");
		const double* Rate = Data.Sun.ExposureRates.Find(FName(Key));
		const double BaseSeconds = Data.Sun.BaseMinutesToTurn * 60.0 / Scale(Data);
		return BaseSeconds > 0.0 ? Data.Sun.ExposureMax / BaseSeconds * (Rate ? *Rate : 1.0) * RateScale : 0.0;
	}

	double SecondsToTurn(const FSVGameData& Data, bool bDay, bool bIndoors, double RateScale)
	{
		const double PerSecond = ExposurePerSecond(Data, bDay, bIndoors, RateScale);
		return PerSecond > 0.0 ? Data.Sun.ExposureMax / PerSecond : TNumericLimits<double>::Max();
	}

	double HungerDrainPerSecond(const FSVGameData& Data)
	{
		const double Seconds = Data.Echoes.Sim.HungerMinutesToEmptyScaled * 60.0 / Scale(Data);
		return Seconds > 0.0 ? Data.Echoes.Sim.HungerMax / Seconds : 0.0;
	}

	double FeedSeconds(const FSVGameData& Data)
	{
		return Data.Echoes.Sim.FeedSecondsScaled / Scale(Data);
	}

	double PreyBiomass(const FSVGameData& Data, bool bAnimal, bool bNight)
	{
		const double* Value = Data.Biomass.Sources.Find(bAnimal ? FName(TEXT("animal")) : FName(TEXT("survivor")));
		return (Value ? *Value : 0.0) * (bNight ? Data.Sun.NightBiomassMultiplier : 1.0);
	}

	double EchoBiomass(const FSVGameData& Data, double VictimBiomass, bool bNight)
	{
		const double Gain = FMath::Max(VictimBiomass * Data.Biomass.EchoFraction, Data.Biomass.EchoMinimum);
		return Gain * (bNight ? Data.Sun.NightBiomassMultiplier : 1.0);
	}

	double HungerAfterFeeding(const FSVGameData& Data, double Hunger, double BiomassGained)
	{
		return FMath::Min(Data.Echoes.Sim.HungerMax, Hunger + BiomassGained * Data.Echoes.Sim.HungerPerBiomass);
	}

	FName HomeLimitKey(EZoneState State)
	{
		switch (State)
		{
		case EZoneState::Fresh: return TEXT("fresh");
		case EZoneState::Settled: return TEXT("settled");
		case EZoneState::Overrun: return TEXT("overrun");
		default: return TEXT("critical");
		}
	}

	double EchoDamageTaken(const FSVGameData& Data, int32 Stage, double Incoming, bool bWeakPoint)
	{
		if (Incoming <= 0.0)
		{
			return 0.0;
		}
		return bWeakPoint ? Incoming * Data.Echoes.WeakPointMultiplier : Incoming * (1.0 - FMath::Clamp(Data.Echoes.StageDef(Stage).Armour, 0.0, 1.0));
	}
}
