#pragma once

#include "CoreMinimal.h"
#include "SVGameData.h"
#include "SVInventory.h"

/** M6.6: what a trade offer comes to (survivors.json barter). */
struct SOLARVOIDCORE_API FSVTradeCheck
{
	/** Value of what the player gives (needed items counted x need_multiplier) and of what they take. */
	double Give = 0.0;
	double Take = 0.0;
	/** Give must reach this for the person to accept (Take x margin; 0 for the owner's own recruit). */
	double Wanted = 0.0;
	bool bAccept = false;
	/** Why it was refused (empty when accepted). */
	FString Why;
};

/** M6.6: a fight between a person and an Echo over a stretch of time (the travel level settles fights this way). */
struct SOLARVOIDCORE_API FSVFightOutcome
{
	double Seconds = 0.0;
	double EchoDamage = 0.0;
	double PersonDamage = 0.0;
	bool bEchoDies = false;
	bool bPersonDies = false;
};

/**
 * M6.6 survivor rules (owner rulings: recruits go to a base or follow, barter by item values, joining is a chance by
 * alignment with no cap, survivors run at the same three levels as the Echoes). Pure functions; the server calls them.
 */
namespace SolarVoid::Survivors
{
	/** A made-up name of two or three syllables from survivors.json (never a name from an existing work). */
	SOLARVOIDCORE_API FString MakeName(const FSVSurvivorData& Data, uint64 Seed);
	/** Chance 0-1 that a person agrees to join a player with this alignment (piecewise linear over the data points). */
	SOLARVOIDCORE_API double JoinChance(const FSVSurvivorData& Data, double Alignment);
	/** Barter value of one item (0: never traded, also for unknown items). */
	SOLARVOIDCORE_API int32 ValueOf(const FSVSurvivorData& Data, FName Item);
	/** Whether a person carrying Pack needs Item: a weapon when they have none, ammo for a weapon they carry, food or drink they lack. */
	SOLARVOIDCORE_API bool Needs(const FSVGameData& Data, const TArray<FSVItemStack>& Pack, FName Item);
	/**
	 * Checks an offer: Given by the player to the person, Taken from the person's Pack. bOwnRecruit: the person is the player's
	 * recruit and hands over anything (only value-0 items are still refused).
	 */
	SOLARVOIDCORE_API FSVTradeCheck CheckTrade(const FSVGameData& Data, const TArray<FSVItemStack>& Pack, const TArray<FSVItemStack>& Given, const TArray<FSVItemStack>& Taken, bool bOwnRecruit);

	/** The weapon a person fights with: the index in Pack of the usable weapon with the most damage per second, or INDEX_NONE. */
	SOLARVOIDCORE_API int32 BestWeapon(const FSVGameData& Data, const TArray<FSVItemStack>& Pack);
	/** Damage per second of a weapon in a person's hands (Damage x pellets x rate x the damage multiplier). */
	SOLARVOIDCORE_API double WeaponDps(const FSVWeaponDef& Weapon, double DamageMultiplier);
	/** How close a person stands to hit with this weapon, metres. */
	SOLARVOIDCORE_API double FightReachM(const FSVSurvivorData& Data, const FSVWeaponDef& Weapon);
	/** Takes one round for a ranged weapon from Pack (the loaded rounds first); melee needs none. False: nothing to shoot. */
	SOLARVOIDCORE_API bool UseRound(const FSVGameData& Data, TArray<FSVItemStack>& Pack, int32 WeaponIndex);
	/** Rounds a ranged weapon at WeaponIndex has (loaded plus carried ammo); a large number for melee. */
	SOLARVOIDCORE_API int32 RoundsFor(const FSVGameData& Data, const TArray<FSVItemStack>& Pack, int32 WeaponIndex);

	/** Health of a person with HealthPoints of training (people.person_health plus the steps). */
	SOLARVOIDCORE_API double MaxHealth(const FSVGameData& Data, int32 HealthPoints);
	SOLARVOIDCORE_API double DamageMultiplier(const FSVGameData& Data, int32 DamagePoints);
	/** Whether a person fights an Echo of this stage (higher stages are run from). */
	SOLARVOIDCORE_API bool WillFight(const FSVSurvivorData& Data, int32 Stage, bool bRecruit);
	/** Training one more point of Stat: empty (and the Catalyst cost) if allowed, else why not. */
	SOLARVOIDCORE_API FString CheckTraining(const FSVSurvivorData& Data, FName Stat, int32 Points, int32 CatalystCarried, int32& OutCost);

	/** A fight over at most Seconds between a person and an Echo, each dealing its damage per second until one drops. */
	SOLARVOIDCORE_API FSVFightOutcome Fight(double PersonDps, double PersonHealth, double EchoDps, double EchoHealth, double Seconds);
}
