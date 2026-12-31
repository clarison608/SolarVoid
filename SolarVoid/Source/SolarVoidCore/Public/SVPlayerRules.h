#pragma once

#include "CoreMinimal.h"

class FSVGameData;

/** How damage was dealt (GAME_SPEC 7.1 table). Names match progression.json method_splits. */
enum class ESVHitMethod : uint8
{
	Melee,
	MeleeRunning,
	StealthKill,
	Bow,
	FirearmStanding,
	FirearmMoving,
	ExplosiveTrap,
	Ability,
	/** Not a player method: an Echo's attack, stability loss, a collapse... */
	Other,
};

/**
 * A player's attribute values, in the order of progression.json "attributes", plus the progress towards each next point.
 * Level = floor(sum / level_divisor) always (GAME_SPEC 7.2): it is computed, never stored.
 */
struct SOLARVOIDCORE_API FSVAttributeSet
{
	TArray<int32> Values;
	TArray<double> Progress;

	static FSVAttributeSet NewCharacter(const FSVGameData& Data);
	int32 Sum() const;
	int32 Level(const FSVGameData& Data) const;
	/** Value of a named attribute, or 0. */
	int32 Get(const FSVGameData& Data, FName Attribute) const;
	/** Points above the starting value (what attribute_effects multiply). */
	int32 PointsAboveStart(const FSVGameData& Data, FName Attribute) const;
	/** Sets a value directly (admin), clamped to [start, cap]; progress towards the next point is cleared. */
	void Set(const FSVGameData& Data, FName Attribute, int32 Value);
	/** Adds progress and raises the attribute for every threshold crossed. Returns points gained. */
	int32 AddProgress(const FSVGameData& Data, int32 AttributeIndex, double Amount);
};

/** The survival stats that change over time (GAME_SPEC 6.1, 6.2). */
struct SOLARVOIDCORE_API FSVVitals
{
	double Health = 0.0;
	double Stamina = 0.0;
	double Stability = 0.0;
	double Hunger = 0.0;
	double Thirst = 0.0;
	/** Stamina recovers only after this many seconds without spending any. */
	double StaminaRestS = 0.0;

	static FSVVitals Full(const FSVGameData& Data, const FSVAttributeSet& Attributes);
};

/** What changes the vitals during one tick. */
struct SOLARVOIDCORE_API FSVVitalsContext
{
	/** zones.json stability_drain_multiplier of the zone the player stands in (0 in Anchors). */
	double ZoneStabilityMultiplier = 1.0;
	bool bSprinting = false;
	/** Extra healing per second (Mend). */
	double HealPerS = 0.0;
};

namespace SolarVoid::PlayerRules
{
	// Attribute effects (GAME_SPEC 7.2), per point above the starting value.
	SOLARVOIDCORE_API double MaxHealth(const FSVGameData& Data, const FSVAttributeSet& A, double Stability);
	SOLARVOIDCORE_API double MaxStamina(const FSVGameData& Data, const FSVAttributeSet& A);
	SOLARVOIDCORE_API double CarryKg(const FSVGameData& Data, const FSVAttributeSet& A);
	SOLARVOIDCORE_API double MoveSpeedMultiplier(const FSVGameData& Data, const FSVAttributeSet& A);
	SOLARVOIDCORE_API double NoiseMultiplier(const FSVGameData& Data, const FSVAttributeSet& A);
	/** Multiplies weapon spread (steadier aim). */
	SOLARVOIDCORE_API double AimMultiplier(const FSVGameData& Data, const FSVAttributeSet& A);
	SOLARVOIDCORE_API double MeleeDamageMultiplier(const FSVGameData& Data, const FSVAttributeSet& A);

	/** Stability lost per real second: empties in stability_minutes_to_empty_scaled, +3% per level above 1, -0.5% per Resolve point, times the zone's multiplier. */
	SOLARVOIDCORE_API double StabilityDrainPerSecond(const FSVGameData& Data, const FSVAttributeSet& A, double ZoneMultiplier);
	/** Hunger or thirst lost per real second (0 when the data says no loss). */
	SOLARVOIDCORE_API double HungerDrainPerSecond(const FSVGameData& Data);
	SOLARVOIDCORE_API double ThirstDrainPerSecond(const FSVGameData& Data);

	/**
	 * Advances the vitals by DeltaS. Returns true if Health reached 0 this tick.
	 * Health regenerates only up to health_regen_cap; at 0 Stability it falls 1 per second; below half_health_below its maximum halves.
	 */
	SOLARVOIDCORE_API bool TickVitals(const FSVGameData& Data, const FSVAttributeSet& A, FSVVitals& V, const FSVVitalsContext& Context, double DeltaS);
	/** Spends stamina (melee, sprint start); false if there is not enough. Resets the recovery delay. */
	SOLARVOIDCORE_API bool SpendStamina(const FSVGameData& Data, FSVVitals& V, double Amount);
	/** One Catalyst restores catalyst_restores_stability, capped at the maximum. */
	SOLARVOIDCORE_API void UseCatalyst(const FSVGameData& Data, FSVVitals& V);
	/** True if Stability is low enough for hand tremor (GAME_SPEC 6.2). */
	SOLARVOIDCORE_API bool HasTremor(const FSVGameData& Data, const FSVVitals& V);

	/** Ability power = Base * RankMultiplier * (1 + 0.02 * Level) * (1 + 0.005 * Resolve points) (GAME_SPEC 7.2). Returns the multiplier on Base. */
	SOLARVOIDCORE_API double AbilityPower(const FSVGameData& Data, const FSVAttributeSet& A, int32 Rank);
	/** Number of ability slots unlocked at this level (levels 5, 15, 25). */
	SOLARVOIDCORE_API int32 AbilitySlotsAt(const FSVGameData& Data, int32 Level);
	/** Catalyst to raise an ability from Rank to Rank + 1, or -1 at the top rank. */
	SOLARVOIDCORE_API int32 RankUpCost(const FSVGameData& Data, int32 Rank);
	/** Up to ability_choices different abilities the player does not have, picked by Seed (GAME_SPEC 7.3). */
	SOLARVOIDCORE_API TArray<FName> RollAbilityChoices(const FSVGameData& Data, const TArray<FName>& Owned, uint64 Seed);
}

/**
 * Skills 0..max (GAME_SPEC 7.4, M6.3), indexed like progression.json skills.ids, plus the recent gains that make a repeated
 * action (same skill, same thing) worth less. Only Values is saved; the memory of recent gains is short-lived.
 */
struct SOLARVOIDCORE_API FSVSkillSet
{
	TArray<double> Values;
	/** The skill id of each value (kept so a save can name them without the game data). */
	TArray<FName> Names;

	/** Sizes Values and Names to the data's skills. */
	void Ensure(const FSVGameData& Data);

	struct FRecent
	{
		int32 Skill = 0;
		uint32 Key = 0;
		double At = 0.0;
	};
	TArray<FRecent> Recent;

	double Get(const FSVGameData& Data, FName Skill) const;
	/** Admin and loading: clamped to [0, max]. */
	void Set(const FSVGameData& Data, FName Skill, double Value);
	/**
	 * One use: gains.Action * Scale * (1 - value / max), times repeat_factor for every earlier gain of this skill with the same
	 * Key inside repeat_window_s (never below repeat_floor). Returns the amount gained.
	 */
	double Gain(const FSVGameData& Data, FName Skill, FName Action, uint32 Key, double Now, double Scale = 1.0);
};

namespace SolarVoid::SkillRules
{
	/** EffectiveSkill = Skill * (1 + level_bonus * Level) (GAME_SPEC 7.2). */
	SOLARVOIDCORE_API double Effective(const FSVGameData& Data, double Skill, int32 Level);
	/** Effective skill over max, clamped to [0, 1]: how much of a skill effect applies. */
	SOLARVOIDCORE_API double Fraction(const FSVGameData& Data, const FSVSkillSet& Skills, FName Skill, int32 Level);
	/** 1 - effects.Effect * Fraction: multiplies a cost, a spread, a time or a noise. */
	SOLARVOIDCORE_API double Reduction(const FSVGameData& Data, const FSVSkillSet& Skills, FName Skill, FName Effect, int32 Level);
	/** 1 + effects.Effect * Fraction: multiplies damage or healing. */
	SOLARVOIDCORE_API double Bonus(const FSVGameData& Data, const FSVSkillSet& Skills, FName Skill, FName Effect, int32 Level);
	/** Building cost with the Building skill: each count times Reduction, rounded up, never below 1 (M6.3). */
	SOLARVOIDCORE_API int32 ReducedCost(int32 Count, double Reduction);
}

/** progression.json method_splits key for a method, NAME_None for Other. */
SOLARVOIDCORE_API FName HitMethodName(ESVHitMethod Method);

/** Damage one player dealt to one Echo, split by method. */
struct SOLARVOIDCORE_API FSVDamageShare
{
	FString PlayerKey;
	TMap<ESVHitMethod, double> ByMethod;

	double Total() const;
};

namespace SolarVoid::KillCredit
{
	/**
	 * Progress each player earns per attribute from killing an Echo of Stage (GAME_SPEC 7.1): the stage's progress is divided by
	 * each player's share of the damage, then by the method used for each hit, then by the method's attribute split.
	 * Attributes at or above the stage cut-off (stage 1: 20, stage 2: 40) get nothing. Result is indexed like Attributes.
	 * AttributesOf returns the player's current values (for the cut-off); null means "no cut-off applies".
	 */
	SOLARVOIDCORE_API TMap<FString, TArray<double>> Progress(const FSVGameData& Data, int32 Stage, const TArray<FSVDamageShare>& Shares,
		TFunctionRef<const FSVAttributeSet*(const FString& PlayerKey)> AttributesOf);
}

/**
 * Where a player sprinted recently (GAME_SPEC 7.1: "while running" = sprinted at least 5 m in the 3 seconds before the hit).
 * The server records every movement step; only sprinting steps count.
 */
class SOLARVOIDCORE_API FSVSprintHistory
{
public:
	void Record(double Now, double DistanceCm, bool bSprinting);
	/** Sprint distance (m) covered in the window before Now. */
	double SprintedMetres(double Now, double WindowS) const;
	bool IsRunning(const FSVGameData& Data, double Now) const;
	void Reset() { Steps.Reset(); }

private:
	struct FStep
	{
		double Time = 0.0;
		double DistanceCm = 0.0;
	};
	TArray<FStep> Steps;
};
