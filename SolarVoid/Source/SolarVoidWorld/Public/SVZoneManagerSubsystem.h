#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tasks/Task.h"
#include "SVRegionLifecycle.h"
#include "SVZoneGrid.h"
#include "SVZoneLayout.h"
#include "SVZoneManagerSubsystem.generated.h"

class ASVRegionInfo;
class ASVZoneActor;

/** Running numbers for the soak test (GAME_SPEC 11.5). */
struct SOLARVOIDWORLD_API FSVZoneStats
{
	int32 Builds = 0;
	int32 Collapses = 0;
	int32 DeadZones = 0;
	double LongestGenerationMs = 0.0;
	double LongestBuildMs = 0.0;
	double LongestFrameMs = 0.0;
	/** Longest garbage collection (the editor binary used as server/client has many more objects than a cooked game). */
	double LongestGCMs = 0.0;
	/** Longest frame that contained zone-swap work (a build, a collapse) - the GAME_SPEC 11.5 hitch budget. */
	double LongestSwapFrameMs = 0.0;
	/** Same, but excluding frames that also ran a garbage collection. */
	double LongestSwapFrameNoGCMs = 0.0;
};

/**
 * Runs the Region's zones (GAME_SPEC 3, 4). On the server: owns the lifecycle, generates zones off the
 * game thread, spawns and drives the zone actors, saves state. On clients it only answers lookups.
 * Active only in the region map (zone_profiles.json "map") or with -SVZones.
 */
UCLASS()
class SOLARVOIDWORLD_API USVZoneManagerSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override { return bServerRunning || bClientStats; }

	/** True if this world uses zones (server or client). */
	static bool IsZoneWorld(const UWorld* World);
	bool IsServerRunning() const { return bServerRunning; }

	const FSVZoneGrid& GetGrid() const { return Grid; }
	FZoneCoord ZoneAt(const FVector& WorldLocation) const { return Grid.WorldToZone(WorldLocation); }
	ASVZoneActor* FindZoneActor(const FZoneCoord& Coord) const;

	/**
	 * Server: a random ground point in a Fresh zone (GAME_SPEC 6.4); false if none is ready yet.
	 * Without bFreshOnly it falls back to any living zone that is not fading (used before M3 and by tests).
	 */
	bool FindSpawnPoint(FVector& OutLocation, bool bFreshOnly = false) const;
	/** Server: the reachable dry ground point nearest LocalM (metres from the zone's south-west corner), searched outwards in rings. */
	bool FindGroundNear(const FZoneCoord& Coord, const FVector2D& LocalM, FVector& OutLocation, bool bRequireWorld = true) const;
	/** Actors with this tag (the Bank) keep player spawns this far away. */
	static const FName BlocksSpawnTag;
	/** Server: true while any zone still has its first generation running. */
	bool IsWaitingForFirstBuild() const;

	/** Server: the zone's lifecycle state (nullptr on clients). */
	const FSVZoneRuntimeState* GetZoneState(const FZoneCoord& Coord) const;
	const FSVRegionLifecycle& GetLifecycle() const { return Lifecycle; }
	const FSVZoneStats& GetStats() const { return Stats; }

	/** Marks the current frame as doing zone-swap work (build or collapse), so its length counts against the hitch budget. */
	void MarkSwapFrame(double WorkMs);
	/** True while this frame's zone build/clear work is under swap_frame_budget_ms (the first step of a frame always runs). */
	bool CanDoSwapWork() const;
	/** A zone actor finished building its content on this machine. */
	void OnZoneContentBuilt(const ASVZoneActor& Actor);

	/** Fired on the server in the tick the zone collapses (owner ruling: players inside die). */
	DECLARE_MULTICAST_DELEGATE_OneParam(FOnZone, const FZoneCoord&);
	FOnZone OnZoneCollapsed;
	FOnZone OnZoneFadeStarted;
	/** A zone's world is built on the server. bRestored: rebuilt exactly from the save after a restart (its people come from the save too). */
	DECLARE_MULTICAST_DELEGATE_TwoParams(FOnZoneBuilt, const FZoneCoord&, bool);
	FOnZoneBuilt OnZoneBuilt;

	/** Where zone states are saved (other server saves sit beside it). */
	const FString& GetSavePath() const { return SavePath; }
	/** Server-only seed for loot, spawns and people (GAME_SPEC 10). */
	uint64 GetSecretSeed() const { return SecretSeed; }

	// Debug commands (GAME_SPEC 4.6, 11.4). Server only. Return a message for the console.
	FString DebugInfo(const FZoneCoord& Coord) const;
	FString DebugList() const;
	FString DebugSetCollapseIn(const FZoneCoord& Coord, double Seconds);
	FString DebugForceDead(const FZoneCoord& Coord, EDeadZone Kind);
	FString DebugForceFail(const FZoneCoord& Coord, ESVForceFail Stage);

	/** Server clock. Exact timers never leave the server (GAME_SPEC 10). */
	FDateTime Now() const { return FDateTime::UtcNow(); }
	/** Server: write the zone save now (admin save, clean shutdown). */
	void SaveNow() const { SaveState(); }

private:
	struct FPendingBuild
	{
		FZoneCoord Coord;
		int32 Generation = 0;
		bool bReplay = false;
		double StartedAt = 0.0;
		UE::Tasks::TTask<TSharedPtr<FSVZoneLayout>> Task;
	};

	void StartServer(UWorld& World);
	void StartGeneration(const FZoneCoord& Coord, bool bReplay);
	void FinishBuild(FPendingBuild& Build);
	void SyncActor(const FZoneCoord& Coord);
	double ServerTimeNow() const;
	void LoadState(TMap<FZoneCoord, FSVZoneRuntimeState>& OutZones);
	void SaveState() const;
	void LogStats();
	void OnPreGC();
	void OnPostGC();

	bool SpawnNearCentre(const ASVZoneActor& Actor, const FSVZoneLayout& Layout, FVector& OutLocation) const;
	bool IsSpawnBlocked(const FVector& Location, double ClearanceCm) const;

	FSVZoneGrid Grid = FSVZoneGrid(256.0);
	FSVRegionLifecycle Lifecycle;
	TMap<FZoneCoord, TWeakObjectPtr<ASVZoneActor>> Actors;
	TMap<FZoneCoord, double> SentCollapseTime;
	TArray<FPendingBuild> Pending;
	TWeakObjectPtr<ASVRegionInfo> RegionInfo;
	FString SavePath;
	uint64 SecretSeed = 0;
	bool bServerRunning = false;
	/** Clients track frame and GC times too (in the zone world). */
	bool bClientStats = false;
	uint64 LastSwapFrame = MAX_uint64;
	int32 SwapItems = 0;
	double SwapWorkMs = 0.0;
	int32 PrevSwapItems = 0;
	double PrevSwapWorkMs = 0.0;
	uint64 LastGCFrame = MAX_uint64;
	double GCStartedAt = 0.0;
	double LastGCMs = 0.0;
	int32 ClientBuilds = 0;
	FDelegateHandle PreGCHandle;
	FDelegateHandle PostGCHandle;
	bool bAnyFirstBuildPending = true;
	double NextSaveAt = 0.0;
	double NextStatsAt = 0.0;
	FSVZoneStats Stats;
	FSVZoneStats MinuteStats;
};
