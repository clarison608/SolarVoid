#include "SVRules.h"
#include "SVGameData.h"

FSVLives FSVLives::NewCharacter(const FSVProgressionData& Data)
{
	FSVLives Lives;
	Lives.LivesRemaining = Data.LivesStartRemaining;
	Lives.MaxRemaining = Data.LivesMaxRemaining;
	return Lives;
}

FSVLives::EDeathResult FSVLives::RecordDeath()
{
	if (LivesRemaining <= 0)
	{
		LivesRemaining = 0;
		return EDeathResult::FinalDeath;
	}
	--LivesRemaining;
	return EDeathResult::Respawn;
}

bool FSVLives::GainLife()
{
	if (LivesRemaining >= MaxRemaining)
	{
		return false;
	}
	++LivesRemaining;
	return true;
}

namespace SolarVoid::Progression
{
	int64 ProgressToNext(const FSVProgressionData& Data, int32 Value)
	{
		return FMath::RoundToInt64(Data.CostCoefficient * FMath::Pow(static_cast<double>(Value), Data.CostExponent));
	}

	int64 TotalProgress(const FSVProgressionData& Data, int32 FromValue, int32 ToValue)
	{
		int64 Total = 0;
		for (int32 Value = FromValue; Value < ToValue; ++Value)
		{
			Total += ProgressToNext(Data, Value);
		}
		return Total;
	}

	int32 Level(const FSVProgressionData& Data, int32 SumOfAttributes)
	{
		return Data.LevelDivisor > 0 ? SumOfAttributes / Data.LevelDivisor : 0;
	}
}
