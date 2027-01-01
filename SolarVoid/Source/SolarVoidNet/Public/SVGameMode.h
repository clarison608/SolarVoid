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
struct FSVExplosiveDef;
struct FSVPersonKill;
struct FSVPlayerServices;
struct FSVPlacedPiece;
struct FSVPieceDef;
struct FSVItemDef;
struct FSVItemCost;
enum class ESVPieceGone : uint8;
enum class ESVStructureOp : uint8;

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
	// M6
	int32 LivesDropped = 0;
	int32 LivesGained = 0;
	int32 LivesRefused = 0;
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

	/**
	 * M7.4 region borders: hands this player to the next Region's server (docs/DECISIONS.md M7.4). Saves the character where
	 * it stands (in the next Region's zone, at the generation its ghost shows), holds the body still, passes the account's
	 * lock once that save is stored, then sends the client to TargetAddress, where it wakes at the saved spot. False if a
	 * handoff cannot start now (no world service, no living character, seated, already handing off, or a recent failure).
	 */
	bool BeginHandoff(APlayerController* PC, FName TargetRegion, const FString& TargetServerId, const FString& TargetAddress);
	int32 GetHandoffsOut() const { return HandoffsOut; }

	// Admin commands (sv.Admin.*, GAME_SPEC 11.4). Target is "me", a character name or an account name. Return a message.
	FString AdminGrantCharacter(const FString& Target, const FString& Name);
	FString AdminSetLives(const FString& Target, int32 Lives);
	FString AdminSetAttribute(const FString& Target, FName Attribute, int32 Value);
	FString AdminGive(const FString& Target, FName Item, int32 Count);
	FString AdminKill(const FString& Target, bool bCollapse);
	FString AdminTeleport(const FString& Target, const FZoneCoord& Coord);
	/** M6.7 test: stand InsideM inside the player's zone at the middle of a border crossing on that edge (n, s, e, w), facing out. */
	FString AdminGoToCrossing(const FString& Target, const FString& EdgeName, double InsideM);
	FString AdminProbe(const FString& Target, double YawDeg);
	/** M7.4 test: hits the nearest ghost (another Region's Echo, person or animal) as a knife would; the owner applies it. */
	FString AdminHitGhost(const FString& Target, double Damage);
	FString AdminSetStat(const FString& Target, FName Stat, double Value);
	/** M6.3 (tests): give an ability at a rank, set a skill, set a carried item's wear, deal damage. */
	FString AdminGrantAbility(const FString& Target, FName Ability, int32 Rank);
	FString AdminSetSkill(const FString& Target, FName Skill, double Value);
	FString AdminSetWear(const FString& Target, FName Item, int32 Wear);
	FString AdminHurt(const FString& Target, double Damage);
	FString AdminGoToLoot(const FString& Target);
	/** M6.5 (tests): vehicles, fuel and the drone. */
	FString AdminSpawnVehicle(const FString& Target, FName Type, double Fuel, double HealthFraction);
	FString AdminVehicle(const FString& Target, const FString& What, double Value);
	FString AdminHitVehicle(const FString& Target, double Damage, int32 Stage);
	FString AdminSetLoaded(const FString& Target, FName Item, int32 Value);
	FString AdminHitDrone(const FString& Target, double Damage);
	FString AdminGoToFuelStation(const FString& Target);
	/** M6.6 (tests): a survivor (or townsperson) in front of the player carrying Items (item[:count],...); people near the player and their recruits. */
	FString AdminMakeSurvivor(const FString& Target, double ForwardM, bool bSurvivor, const FString& Items, double StillS);
	FString AdminSurvivorInfo(const FString& Target);
	FString VehicleInfo() const;
	FString VehicleReload();
	FString AdminInfo(const FString& Target);
	FString AdminResetZoneOf(const FString& Target);
	FString AdminList() const;
	FString AdminSetAlignment(const FString& Target, double Value);
	FString PvpInfo() const;
	/** M5: place a piece in front of the player, free and without plot or reach rules (tests, admins). once: not if one stands within 50 m. */
	FString AdminPlace(const FString& Target, FName Piece, double ForwardM, bool bOnce);
	FString AdminBuildInfo() const;
	/** Test builder: a Width x Width (4 m tiles) box of Storeys, through the real placement rules (admin: no plot or reach rules).
	 *  Options: "roof", "chests" (ground chests outside three walls), "open_east" (no east wall on the ground floor). */
	FString AdminBuildBox(const FString& Target, FName Material, int32 Storeys, int32 Width, double ForwardM, const FString& Options);
	/** Puts Count, Count+1, ... of Item into every chest within RadiusM of the player (each chest gets a different count). */
	FString AdminFillChests(const FString& Target, FName Item, int32 Count, double RadiusM);
	/** Drops a loose pile of Item ForwardM ahead of the player (sun damage tests). */
	/** Sets off a charge (weapons.json) at every ground-floor cell of the generated building nearest the player, Passes times. */
	FString AdminBlastBuilding(const FString& Target, int32 Passes);
	/** Moves the player to the first clear plot of their Anchor, counted from the east edge, OffsetXM east of its centre (test). */
	FString AdminGoToPlot(const FString& Target, double OffsetXM);
	/** Builds a closed ring of chests with a Bank in it around the player (Anchor wipe test). */
	FString AdminBuildRing(const FString& Target, bool bCore);
	/** Test (M5 explosives): around the charge the player just set, a wall for cover, another player, an Echo and a person in the open, and an Echo behind the wall. */
	FString AdminBlastSetup(const FString& Target, const FString& Other);
	/** Test (M5 Core): the nearest piece of this kind within 30 m of the player breaks as if Echoes broke it. */
	FString AdminBreakPiece(const FString& Target, FName Piece, bool bAnywhereInZone = false);
	FString AdminDropAt(const FString& Target, double ForwardM, FName Item, int32 Count);
	FString GroupInfo() const;
	/** Saves everything (characters, social, loot, zones, life), then logs one "SVSnap: <tag> ..." line per zone, character,
	 *  flag and group: what a restart must bring back (RunRestartTest.ps1). */
	FString AdminSnapshot(const FString& Tag);
	/** Snapshot, then a clean exit after Seconds (the stop half of a clean restart). */
	FString AdminShutdown(double Seconds);
	/** Saves PvP flags, first-shot records and groups (GAME_SPEC 10.1: flags last through restarts). */
	void SaveSocial() const;

private:
	enum class EHandoff : uint8 { None, Giving, Gone };
	struct FSession
	{
		FString Account;
		FString WantedCharacter;
		FGuid CharacterId;
		/** M7.4: being handed to another Region's server (Giving: saved, held still, lock being passed; Gone: sent on). */
		EHandoff Handoff = EHandoff::None;
		double HandoffRetryAt = 0.0;
	};
	void FinishHandoff(TWeakObjectPtr<APlayerController> WeakPC, const FString& AccountName, const FString& Key, const FString& CharacterName,
		const FString& TargetAddress, FName TargetRegion, bool bGiven);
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
	// M5 building (SVGameModeBuild.cpp).
	void BindBuild();
	void HandleBuildPiece(ASVCharacter& Body, FName Piece, const FVector& Aim, double Yaw);
	void HandleStructureOp(ASVCharacter& Body, ESVStructureOp Op, const FVector& Eye, const FVector& Dir);
	bool HandlePlaceExplosive(ASVCharacter& Body, const FSVItemDef& Item, const FVector& Eye, const FVector& Dir);
	bool CanOpenChest(ASVCharacter& Body, AActor& Chest) const;
	/** M6: a spare life taken from a drop (GAME_SPEC 6.3). */
	bool HandleGainLife(ASVCharacter& Body, FString& OutWhy);
	/** M6.6: survivors (talk, barter, joining, orders) and their world hooks. */
	void BindSurvivors();
	void HandleTalk(ASVCharacter& Body, AActor& Person, const FSVTalkRequest& Request, FSVTalkView& Out);
	void HandlePieceAdded(const FZoneCoord& Zone, const FSVPlacedPiece& Piece, const FSVPieceDef& Def, ESVPieceGone Why);
	void HandlePieceRemoved(const FZoneCoord& Zone, const FSVPlacedPiece& Piece, const FSVPieceDef& Def, ESVPieceGone Why);
	void HandlePlotTimer(const FZoneCoord& Zone, int32 Plot, const FString& Owner, double SecondsLeft);
	void HandlePlotLost(const FZoneCoord& Zone, int32 Plot, const FString& Owner, double Unused);
	void WarnPlots(const FString& Key);
	void GiveOrDrop(ASVCharacter& Body, const TArray<FSVItemCost>& Items);
	/** Owner ruling (M5): the Core each player is moving (zone, piece id), set when they start the move. */
	bool HandleMoveCore(ASVCharacter& Body, const FVector& Aim, double Yaw, FString& OutWhy);
	bool HandleCheckPlacement(ASVCharacter& Body, FName Piece, const FVector& Aim, double Yaw, bool bMoveCore, FString& OutWhy) const;
	void HandleCoreLost(const FZoneCoord& Zone, int32 Plot, const FString& Owner, double SecondsLeft);
	void HandleCoreRestored(const FZoneCoord& Zone, int32 Plot, const FString& Owner, double Unused);
	/** Owner ruling (M5): an explosion hurts every living thing in its radius that it can reach (walls give cover). Returns bodies hit. */
	int32 ExplodeOnBodies(const FVector& Center, const FVector& Normal, const FSVExplosiveDef& Def, const FString& OwnerKey);
	TMap<FString, TPair<FZoneCoord, int32>> CoreMoves;
	/** M6.6: when each player last asked each person to join and was refused ("record|key"). */
	TMap<FString, double> JoinAskedAt;
	/** Bank and chest actors standing for built pieces. */
	TMap<TPair<FZoneCoord, int32>, TWeakObjectPtr<AActor>> PieceActors;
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
	/** M6.7: the spawn spot picked for a waiting player, kept while its zone is built. */
	TMap<TObjectPtr<AController>, FVector> PendingSpawnAt;

	FSVAccountStore Store;
	TMap<FString, FSVAccount> Accounts;
	TMap<TWeakObjectPtr<AController>, FSession> Sessions;
	TMap<FString, FSleeper> Sleepers;
	/** M7.3: accounts whose lock was taken at PreLogin, until their session starts (world time of the lock). */
	TMap<FString, double> PendingLogins;
	/** M7.3: tells the world service which accounts to keep locked; removes players whose account another server took. */
	void SyncWorldLocks();
	int32 HandoffsOut = 0;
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
