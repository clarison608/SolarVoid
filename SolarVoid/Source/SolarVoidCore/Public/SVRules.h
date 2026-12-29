#pragma once

#include "CoreMinimal.h"

struct FSVProgressionData;

/** Lives (GAME_SPEC 6.3). Always store and display lives REMAINING, never total lives. */
struct SOLARVOIDCORE_API FSVLives
{
	enum class EDeathResult : uint8
	{
		/** A life was used up; the character respawns. */
		Respawn,
		/** The character died with 0 remaining: final death. */
		FinalDeath,
	};

	int32 LivesRemaining = 0;
	int32 MaxRemaining = 0;

	/** A new character starts on its first life, so it shows lives_start_remaining (99). */
	static FSVLives NewCharacter(const FSVProgressionData& Data);

	/** Going from 1 to 0 remaining is NOT final; dying at 0 remaining is. */
	EDeathResult RecordDeath();

	/** Adds one life. Has no effect at the maximum. Returns true if a life was added. */
	bool GainLife();
};

/** Attribute and level maths (GAME_SPEC 7.1, 7.2). */
namespace SolarVoid::Progression
{
	/** Progress needed to raise an attribute from Value to Value+1: round(Coefficient * Value^Exponent). */
	SOLARVOIDCORE_API int64 ProgressToNext(const FSVProgressionData& Data, int32 Value);

	/** Total progress needed to go from FromValue to ToValue. */
	SOLARVOIDCORE_API int64 TotalProgress(const FSVProgressionData& Data, int32 FromValue, int32 ToValue);

	/** Level = floor(sum of all attributes / level_divisor). */
	SOLARVOIDCORE_API int32 Level(const FSVProgressionData& Data, int32 SumOfAttributes);
}
