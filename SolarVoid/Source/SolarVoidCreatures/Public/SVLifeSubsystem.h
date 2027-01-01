#pragma once

#include "Tasks/Task.h"
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVLifeSim.h"
#include "SVRegionNav.h"
#include "SVPlayerRules.h"
#include "SVLifeSubsystem.generated.h"

class ASVLifeCharacter;
class APawn;
class USVZoneManagerSubsystem;
struct FSVNoiseEvent;
struct FSVHit;

/** An Echo killed by players: who did how much damage, and how (GAME_SPEC 7.1). */
struct SOLARVOIDCREATURES_API FSVEchoKill
{
	uint64 RecordId = 0;
	int32 Stage = 1;
	FVector Location = FVector::ZeroVector;
	TArray<FSVDamageShare> Shares;
	/** The controller that landed the killing hit. */
	TWeakObjectPtr<UObject> Killer;
	/** M6: it had left its home zone (GAME_SPEC 6.3: only then can an Apex drop a life). */
	bool bEscapedHome = false;
};

/** A player killed a citizen (M4). */
struct SOLARVOIDCREATURES_API FSVPersonKill
{
	uint64 RecordId = 0;
	FVector Location = FVector::ZeroVector;
	TWeakObjectPtr<UObject> Killer;
	FString KillerKey;
};

/** Running numbers for logs and the network test. */
struct SOLARVOIDCREATURES_API FSVLifeLevelStats
{
	int32 Promotions = 0;
	int32 Demotions = 0;
	/** A demoted Echo whose record no longer matches what was promoted (must stay 0). */
	int32 LevelViolations = 0;
	int32 ActorSpeedViolations = 0;
	/** A body shoved or carried into deep water and put back on its last dry spot (logged, not a violation). */
	int32 WaterPushbacks = 0;
	int32 Full = 0;
	int32 Reduced = 0;
};

/**
 * Server side of people, animals and Echoes (GAME_SPEC 5). Owns the Region navigation grid and the life simulation,
 * keeps them in step with zone builds, Fades and collapses, and moves records between simulation levels (5.5):
 * Full within full_range_m of a player, Reduced within reduced_range_m, travel logic beyond.
 */
UCLASS()
class SOLARVOIDCREATURES_API USVLifeSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override { return bRunning; }

	bool IsRunning() const { return bRunning; }
	const FSVLifeSim& GetSim() const { return Sim; }
	FSVLifeSim& GetSim() { return Sim; }
	const FSVRegionNav& GetNav() const { return Nav; }
	/** M5: structures changed in a zone (zone-local metres); Echoes route around built walls and through broken buildings. */
	void SetZoneObstacles(const FZoneCoord& Coord, const TArray<FBox2D>& BlockedM, const TArray<FBox2D>& ClearedM) { Nav.SetZoneObstacles(Coord, BlockedM, ClearedM); }
	/**
	 * M5: an Echo that hunts or investigates and is held up by a structure attacks it (GAME_SPEC 9.3: natural attacks only).
	 * Feet, the way it wants to go, its reach and its stage damage. True if a structure part was hit. Set by the game mode.
	 */
	TFunction<bool(const FVector& Feet, const FVector& Toward, double ReachCm, double Damage)> AttackStructure;
	int32 GetStructureHits() const { return StructureHits; }
	/** M5 (owner ruling): true if At is in an Anchor with a standing base Core; OutCore is the nearest. Set by the game mode. */
	TFunction<bool(const FVector& At, FVector& OutCore)> FindAnchorCore;
	/** M6: the game mode supplies the nearest standing structure (for an Apex razing buildings). */
	TFunction<bool(const FVector& At, double RadiusCm, FVector& OutPoint)> FindNearestStructure;
	/** M6.6 (set by the game mode): loot boxes for survivors to gather from, player keys, and items left on the ground. */
	TFunction<bool(const FVector& At, double RadiusCm, FVector& OutBox)> FindLootBox;
	TFunction<int32(const FVector& At, double ReachCm, FSVInventory& Into, int32 Slots, double Kg)> TakeLootBox;
	TFunction<FString(const APawn& Pawn)> PlayerKeyOf;
	TFunction<void(const FVector& Feet, const TArray<FSVItemStack>& Items)> DropItemsAt;
	/** M6.6: a person record (null if gone or not a person). */
	FSVLifeRecord* FindPerson(uint64 RecordId);
	/** M6.6: after changing a record, show it on its actor now. */
	void RefreshLook(uint64 RecordId);
	/** M6.6 test: a survivor (or an ordinary person) at At carrying Items; stands still for a while so a test can talk to it. */
	FString DebugMakeSurvivor(const FVector& At, const TArray<FSVItemStack>& Items, bool bSurvivor, uint64& OutId);
	/** M6.6: one person's details (name, owner, mode, items, health, training, what they are doing) for sv.Survivor.Info. */
	FString DebugPersonInfo(uint64 RecordId, const FVector& OwnerAt) const;
	const FSVLifeLevelStats& GetLevelStats() const { return LevelStats; }
	ASVLifeCharacter* FindActor(uint64 RecordId) const;
	/** Server: write the life save now (admin save, clean shutdown). */
	void SaveNow() const { SaveLife(); }

	/** Server: a player's hit on an Echo (from ASVLifeCharacter). Applies armour and weak points; returns the damage dealt. */
	double ApplyHitToEcho(uint64 RecordId, const FSVHit& Hit);
	/** Whether this Echo is hunting the player who controls Instigator (a controller or pawn). */
	bool IsHunting(uint64 RecordId, const UObject* Instigator) const;
	/** A dead player's body that Echoes can eat (biomass.json player_body). */
	uint64 AddPlayerBody(const FVector& Feet);
	void RemovePlayerBody(uint64 Id) { Sim.RemoveCarcass(Id); }

	DECLARE_MULTICAST_DELEGATE_OneParam(FOnEchoKilled, const FSVEchoKill&);
	/** Server: an Echo died from players' damage. */
	FOnEchoKilled OnEchoKilled;
	DECLARE_MULTICAST_DELEGATE_OneParam(FOnPersonKilled, const FSVPersonKill&);
	/** Server: a player killed a citizen (M4, alignment). */
	FOnPersonKilled OnPersonKilled;
	DECLARE_MULTICAST_DELEGATE_OneParam(FOnBodyEaten, uint64);
	FOnBodyEaten OnBodyEaten;

	// Debug commands (server). Return a message for the console.
	FString DebugInfo() const;
	/** Test: kills every Echo within RadiusCm of At. Returns how many. */
	int32 DebugClearEchoes(const FVector& At, double RadiusCm);
	FString DebugAudit() const;
	FString DebugTurnNearest(const FVector& At);
	/**
	 * Test: moves the Echo (bEcho) or person nearest a ground point there, skipping Exclude; if bEcho and there is no Echo, the
	 * nearest person turns first. Returns the record id moved (0 if none).
	 */
	uint64 DebugBringNearest(const FVector& At, bool bEcho, const TSet<uint64>& Exclude, FString& OutNote);
	FString DebugNoise(const FVector& At, double RadiusM);
	/** M6 test: the nearest Echo not already made is brought to At and fed up to Stage (limits apply unless escaped). */
	FString DebugMakeEcho(const FVector& At, int32 Stage, bool bEscaped);

	double Now() const;

private:
	/** M6 test: Echoes already made by sv.Life.MakeEcho (the next one takes another). */
	TSet<uint64> MadeEchoes;
	void OnZoneBuilt(const FZoneCoord& Coord, bool bRestored);
	void OnZoneCollapsed(const FZoneCoord& Coord);
	void OnZoneFade(const FZoneCoord& Coord);
	void OnNoise(const FSVNoiseEvent& Event);
	void OnRecordRemoved(uint64 Id);
	void OnRecordTurned(uint64 OldId, uint64 NewId);
	void OnPlayerHit(int32 PlayerIndex, uint64 EchoId, int32 Stage, double Damage);
	int32 PlayerIndexOf(const UObject* Instigator) const;

	void GatherPlayers();
	void ReportPlayerNoise();
	void UpdateLevels();
	void Promote(int32 Index, bool bFull);
	void Demote(uint64 Id);
	void DriveActors(float DeltaTime);
	void AuditActors();
	void LogStats() const;
	FString SavePath() const;
	/** bBackground: the file is written on another thread (the periodic save); otherwise now, after any background write. */
	void SaveLife(bool bBackground = false) const;
	/** The background save in flight (the next one and the shutdown save wait for it). */
	mutable UE::Tasks::FTask LifeSaveTask;
	void LoadLife();
	uint64 PopulationSeed(const FZoneCoord& Coord, int32 Generation) const;

	struct FActorEntry
	{
		TWeakObjectPtr<ASVLifeCharacter> Actor;
		bool bFull = false;
		double NextThink = 0.0;
		FVector AuditFrom = FVector::ZeroVector;
		double AuditSince = 0.0;
		/** Where its feet last stood out of deep water. */
		FVector LastDry = FVector::ZeroVector;
		/** Who it was when promoted (must still match at demotion). */
		uint64 OriginId = 0;
		FZoneCoord Home;
		int32 HomeGeneration = 0;
		/** Since when it has been pushing without moving (0 = moving freely). */
		double StuckSince = 0.0;
	};
	int32 StructureHits = 0;

	FSVRegionNav Nav;
	FSVLifeSim Sim;
	TMap<uint64, FActorEntry> Actors;
	/** Damage players have dealt to each living Echo, by player and method (kill credit). */
	TMap<uint64, TArray<FSVDamageShare>> Ledger;
	TArray<TWeakObjectPtr<APawn>> PlayerPawns;
	TArray<FVector> PlayerFeet;
	TWeakObjectPtr<USVZoneManagerSubsystem> Zones;
	FDelegateHandle BuiltHandle;
	FDelegateHandle CollapsedHandle;
	FDelegateHandle FadeHandle;
	FDelegateHandle NoiseHandle;
	FSVLifeLevelStats LevelStats;
	/** Zones restored from the save after a restart; their people come from the life save. */
	TArray<FZoneCoord> RestoredZones;
	bool bRunning = false;
	bool bLoaded = false;
	double NextNoiseReport = 0.0;
	double NextAudit = 0.0;
	double NextSave = 0.0;
	double NextStats = 0.0;
	/** Seconds between SVLife log lines (-SVLifeStatsSeconds=, default 60). */
	double StatsIntervalS = 60.0;
	int32 LevelCursor = 0;
};
