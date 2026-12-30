#pragma once

#include "CoreMinimal.h"

class FSVGameData;
class FJsonObject;

/** What one player's hit on another does (GAME_SPEC 10, 10.1). */
enum class ESVPvpOutcome : uint8
{
	/** Normal damage: outside Anchors, or the pair is in a fight. */
	Damage,
	/** Inside an Anchor: no damage; the attacker is now flagged to the target (or the flag's timer restarts). */
	Flagged,
	/** Inside an Anchor: the target answered its attacker. No damage; PvP is on between the two from now on. */
	CombatStarted,
	/** Inside an Anchor: no effect at all (area damage outside a fight never flags or hurts). */
	Ignored,
};

/** "A is flagged to B": B may start a fight with A (GAME_SPEC 11.2 FPvpFlag). Players are identified by their player key. */
struct SOLARVOIDCORE_API FSVPvpFlag
{
	FString Attacker;
	FString Target;
	/** Counts down only while both are online (spec [ASSUMPTION], approved). Starts at pvp_flag_seconds / time_scale. */
	double SecondsRemaining = 0.0;
	bool bCombatActive = false;
	/** Real seconds since either damaged the other in the fight: after the hour, the fight ends at pvp_grace_seconds. */
	double SecondsSinceDamage = 0.0;
};

/** Who shot first between two players, for alignment (owner ruling, M4). Remembered while they keep fighting. */
struct SOLARVOIDCORE_API FSVFirstShot
{
	/** The pair, in sorted order. */
	FString A;
	FString B;
	FString FirstShooter;
	double SecondsLeft = 0.0;
};

/**
 * All PvP state on a server: Anchor flags and who shot first. Pure rules (no world): the game mode tells it every
 * player-on-player hit and every death, ticks it, and saves it (flags last through server restarts, GAME_SPEC 10.1).
 */
class SOLARVOIDCORE_API FSVPvpState
{
public:
	static constexpr int32 SaveVersion = 1;

	/**
	 * Decide one hit and update the state. bInAnchor: either player stands in an Anchor (approved assumption).
	 * bDirectHit: a weapon hit, not area damage, traps or vehicles (only a direct hit by B on A starts the fight).
	 */
	ESVPvpOutcome ResolveHit(const FSVGameData& Data, const FString& Attacker, const FString& Victim, bool bInAnchor, bool bDirectHit);

	/** Advance timers. IsOnline says whether a player is logged in; flags pause while either is offline. */
	void Tick(const FSVGameData& Data, double DeltaSeconds, TFunctionRef<bool(const FString&)> IsOnline);

	/** A player died from any cause: every flag with them ends, and so does every first-shot record. */
	void OnDeath(const FString& Key);

	/**
	 * Alignment change for Killer killing Victim (owner ruling, M4). Ask before OnDeath clears the records.
	 * Hostile victim: player_kill_hostile. Victim shot first: player_kill_self_defence. Otherwise: player_kill_shot_first.
	 */
	double PlayerKillAlignment(const FSVGameData& Data, const FString& Killer, const FString& Victim, double VictimAlignment) const;

	bool IsCombatActive(const FString& A, const FString& B) const;
	const FSVPvpFlag* FindFlag(const FString& Attacker, const FString& Target) const;
	/** Flags this player is in, either way round. */
	TArray<FSVPvpFlag> FlagsOf(const FString& Key) const;
	/** Empty if neither has hit the other recently. */
	FString FirstShooter(const FString& A, const FString& B) const;

	const TArray<FSVPvpFlag>& GetFlags() const { return Flags; }
	int32 NumFirstShots() const { return FirstShots.Num(); }

	TSharedRef<FJsonObject> ToJson() const;
	bool FromJson(const FJsonObject& Json, FString& OutError);

private:
	FSVPvpFlag* FindFlagMutable(const FString& Attacker, const FString& Target);
	FSVPvpFlag* FindCombat(const FString& A, const FString& B);
	void RecordShot(const FSVGameData& Data, const FString& Attacker, const FString& Victim);

	TArray<FSVPvpFlag> Flags;
	TArray<FSVFirstShot> FirstShots;
};

namespace SolarVoid::Pvp
{
	/** pvp_flag_seconds divided by the time scale (owner ruling: every duration scales in development). */
	SOLARVOIDCORE_API double FlagSeconds(const FSVGameData& Data);
	SOLARVOIDCORE_API double FirstShotMemorySeconds(const FSVGameData& Data);
	SOLARVOIDCORE_API const TCHAR* OutcomeName(ESVPvpOutcome Outcome);
}
