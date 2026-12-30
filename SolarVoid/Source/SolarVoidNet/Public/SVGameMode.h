#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "SVAccountStore.h"
#include "SVCharacterRecord.h"
#include "SVGroups.h"
#include "SVPlayerTypes.h"
#include "SVPvpRules.h"
#include "SVZoneCoord.h"
#include "SVGameMode.generated.h"

class ASVCharacter;
class ASVPlayerController;
class ASVPlayerState;
struct FSVEchoKill;
struct FSVPersonKill;
struct FSVPlayerServices;

/** Running numbers for tests and logs. */
struct SOLARVOIDNET_API FSVPlayerStats
{
	int32 Logins = 0;
	int32 Spawns = 0;
	int32 Respawns = 0;
	/** Respawns that did not land in a Fresh zone of the character's Region (GAME_SPEC 6.4). Must stay 0. */
	int32 RespawnViolations = 0;
	int32 Wakes = 0;
	int32 Deaths = 0;
	int32 LoginDeaths = 0;
	int32 FinalDeaths = 0;
	int32 EchoKills = 0;
	int32 CatalystDropped = 0;
	// M4
	int32 PvpHitsDamage = 0;
	int32 PvpHitsFlagged = 0;
	int32 PvpCombatsStarted = 0;
	int32 PvpHitsIgnored = 0;
	int32 PlayerKills = 0;
	int32 CitizenKills = 0;
	int32 GroupsFormed = 0;
	int32 MarkersPlaced = 0;
};

/**
 * Server-only game rules. Exists only on the server (dedicated in normal play).
 * Refuses to run on invalid game data, and enforces max_players from server.json.
 *
 * M3: accounts and characters (GAME_SPEC 6.3-6.6). A client joins with ?SVAccount=name (development stand-in for real accounts);
 * the first login creates the account and its first character. Characters wake where they logged out, die if their zone reset
 * meanwhile (3.4), respawn only in Fresh zones of their Region (6.4), and end in a memorial when they die at 0 remaining (6.5).
 */
UCLASS()
class SOLARVOIDNET_API ASVGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ASVGameMode();

	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage) override;
	virtual FString InitNewPlayer(APlayerController* NewPlayerController, const FUniqueNetIdRepl& UniqueId, const FString& Options, const FString& Portal) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;
	virtual void RestartPlayer(AController* NewPlayer) override;

	/** Number of players killed by zone collapses since start (for tests and logs). */
	int32 GetCollapseDeaths() const { return CollapseDeaths; }
	const FSVPlayerStats& GetPlayerStats() const { return Stats; }

	/** Saves every character now (positions, stats, banks). */
	void SaveAll();

	// Admin commands (sv.Admin.*, GAME_SPEC 11.4). Target is "me", a character name or an account name. Return a message.
	FString AdminGrantCharacter(const FString& Target, const FString& Name);
	FString AdminSetLives(const FString& Target, int32 Lives);
	FString AdminSetAttribute(const FString& Target, FName Attribute, int32 Value);
	FString AdminGive(const FString& Target, FName Item, int32 Count);
	FString AdminKill(const FString& Target, bool bCollapse);
	FString AdminTeleport(const FString& Target, const FZoneCoord& Coord);
	FString AdminSetStat(const FString& Target, FName Stat, double Value);
	FString AdminInfo(const FString& Target);
	FString AdminResetZoneOf(const FString& Target);
	FString AdminList() const;
	FString AdminSetAlignment(const FString& Target, double Value);
	FString PvpInfo() const;
	FString GroupInfo() const;
	/** Saves everything (characters, social, loot, zones, life), then logs one "SVSnap: <tag> ..." line per zone, character,
	 *  flag and group: what a restart must bring back (RunRestartTest.ps1). */
	FString AdminSnapshot(const FString& Tag);
	/** Snapshot, then a clean exit after Seconds (the stop half of a clean restart). */
	FString AdminShutdown(double Seconds);
	/** Saves PvP flags, first-shot records and groups (GAME_SPEC 10.1: flags last through restarts). */
	void SaveSocial() const;

private:
	struct FSession
	{
		FString Account;
		FString WantedCharacter;
		FGuid CharacterId;
	};
	struct FSleeper
	{
		TWeakObjectPtr<ASVCharacter> Body;
		double Until = 0.0;
	};

	FSVAccount* GetAccount(const FString& Name, bool bCreate);
	/** Character by key "account/id"; null if gone. */
	FSVCharacterRecord* FindRecord(const FString& Key, FSVAccount** OutAccount = nullptr);
	static FString KeyOf(const FSVAccount& Account, const FSVCharacterRecord& Record);
	FSession* SessionOf(const AController* Controller);
	ASVCharacter* FindBody(const FString& Key) const;
	APlayerController* FindController(const FString& Key) const;
	void SaveAccount(const FString& Name);

	/** Picks or creates the character, handles login deaths (GAME_SPEC 3.4) and puts the player in the world. */
	void LoginCharacter(APlayerController* Controller);
	void SpawnBody(APlayerController* Controller, const FTransform& Where, bool bRespawn);
	/** Copies where the body is into its record. */
	void StorePlacement(FSVCharacterRecord& Record, const ASVCharacter& Body) const;
	void UpdatePlayerState(APlayerController* Controller);
	void HandleBodyDied(ASVCharacter& Body, const FString& Cause, const FString& KillerKey);
	// M4: PvP, alignment and groups (SVGameModeSocial.cpp).
	bool HandlePlayerHit(ASVCharacter& Attacker, ASVCharacter& Victim, bool bDirectHit);
	void HandleGroupRequest(ASVCharacter& Body, ESVGroupOp Op, const FString& Arg, ASVCharacter* Target);
	void HandleMarker(ASVCharacter& Body, const FVector& Location);
	void HandlePersonKilled(const FSVPersonKill& Kill);
	/** Alignment for a player kill, and ends every flag of the dead player. Called for every death. */
	void HandlePvpDeath(const FString& VictimKey, double VictimAlignment, const FString& KillerKey);
	void TickSocial(double DeltaSeconds);
	void PushSocial();
	void LoadSocial();
	FString SocialSavePath() const;
	bool IsInAnchor(const FVector& Location) const;
	bool IsOnline(const FString& Key) const;
	FString NameOf(const FString& Key) const;
	/** An online character by name (case ignored), or empty. */
	FString KeyByName(const FString& Name) const;
	void Notify(const FString& Key, const FString& Text, bool bAlert, bool bUrgent = false);
	void HandleRespawnRequest(ASVPlayerController& Controller);
	/** The player is leaving: save the character and leave the body asleep (or remove it). True when handled. */
	bool HandleLeavingGame(APlayerController* PC);
	bool HandleLeavingGame(ASVPlayerController& Controller);
	void HandleEchoKilled(const FSVEchoKill& Kill);
	/** Owner ruling 2026-12-29: players inside a collapsing zone die and respawn at a random ground point in a Fresh zone. */
	void HandleZoneCollapsed(const FZoneCoord& Coord);
	void RetryWaitingPlayers();
	void Housekeeping();
	/** Estimated seconds until some zone is Fresh again, for the respawn wait (GAME_SPEC 6.4). */
	double EstimateFreshWait() const;
	void BuildServices();
	ASVCharacter* ResolveTarget(const FString& Target, FString& OutError);

	UPROPERTY(Transient)
	TArray<TObjectPtr<AController>> WaitingForZone;

	FSVAccountStore Store;
	TMap<FString, FSVAccount> Accounts;
	TMap<TWeakObjectPtr<AController>, FSession> Sessions;
	TMap<FString, FSleeper> Sleepers;
	TSharedPtr<FSVPlayerServices> Services;
	/** Set while a collapse is killing a body, so the death drops nothing (GAME_SPEC 6.3). */
	bool bCollapseDeathPending = false;

	FTimerHandle RetryTimer;
	FTimerHandle HousekeepingTimer;
	double NextSaveAt = 0.0;
	int32 CollapseDeaths = 0;
	FSVPlayerStats Stats;
	FSVPvpState Pvp;
	FSVGroupState Groups;
	double LastSocialTick = 0.0;
};
