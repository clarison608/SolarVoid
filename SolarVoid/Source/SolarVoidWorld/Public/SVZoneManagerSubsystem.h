#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tasks/Task.h"
#include "SVRegionLifecycle.h"
#include "SVZoneGrid.h"
#include "SVZoneActor.h"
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
	 * How deep into a Fade a point is, 0-1 (GAME_SPEC 3.3, 13): its own zone's Fade progress, or fade_neighbour_drain of a
	 * neighbour's. The HUD drains colour by it and the cue subsystem dulls the ambient sound by it. OutLeftHere: seconds to
	 * the point's own zone's collapse, or -1 when that zone is not fading.
	 */
	double FadeDepthAt(const FVector& Where, double ServerNow, double* OutLeftHere = nullptr) const;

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

	/**
	 * M6.7 streaming (owner ruling): every open zone keeps its layout, but shapes and collision are built only within
	 * streaming.radius_m of a player. Server: keeps the zones round this point built for Seconds (default request_s),
	 * e.g. where a player is about to spawn or a body was left behind.
	 */
	void RequestArea(const FVector& WorldLocation, double Seconds = -1.0);
	/** True when the zone at this point has its shapes and collision on this machine. */
	bool IsAreaReady(const FVector& WorldLocation) const;
	/** Builds the zone's shapes at once (a player is being moved there). False if the zone has no layout. */
	bool BuildZoneNow(const FZoneCoord& Coord);
	/** Zones whose shapes are built or building on this machine. */
	int32 NumZonesShown() const;
	/** Zones built at once because a player stood in one that was not built (teleports, a spawn). */
	int32 NumUrgentBuilds() const { return UrgentBuilds; }
	/** Zones whose shapes were dropped because every player moved away. */
	int32 NumStreamDrops() const { return StreamDrops; }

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

	/**
	 * M6.7: work run a piece per frame inside the swap budget, in order (what a new 1,000 m zone sets up on the server: its nav,
	 * loot boxes, vehicles). Step returns true when the job is done. Server.
	 */
	void QueueSwapWork(const TCHAR* Label, TFunction<bool()> Step);
	/**
	 * A step made or removed this many collision bodies. The physics scene pays for them in its next tick, outside the timed
	 * step, so no more than max_bodies_per_component are made or removed in one frame (M6.7).
	 */
	void NoteBodies(int32 Count);
	/** Runs every queued job to the end now (before a save, so nothing still queued is left out of it). */
	void FlushSwapWork();
	bool HasSwapWork() const { return !SwapJobs.IsEmpty(); }

	/** Fired on the server in the tick the zone collapses (owner ruling: players inside die). */
	DECLARE_MULTICAST_DELEGATE_OneParam(FOnZone, const FZoneCoord&);
	FOnZone OnZoneCollapsed;
	FOnZone OnZoneFadeStarted;
	/** A zone's world is built on the server. bRestored: rebuilt exactly from the save after a restart (its people come from the save too). */
	DECLARE_MULTICAST_DELEGATE_TwoParams(FOnZoneBuilt, const FZoneCoord&, bool);
	FOnZoneBuilt OnZoneBuilt;

	/**
	 * M7.4: shows a zone another Region owns as a ghost: generated here from the owner's state (same attempt and dead-zone
	 * result, no server content) for looks and collision, streamed like the rest, never simulated, saved or damaged.
	 * CollapseInSeconds: the owner's Fade timer (0: none). Broken: its broken building cells.
	 */
	void ServerShowGhostZone(const FSVZonePublicState& State, double CollapseInSeconds, const FSVBrokenCells& Broken);
	void ServerHideGhostZone(const FZoneCoord& Coord);
	ASVZoneActor* FindGhostZone(const FZoneCoord& Coord) const;
	TArray<FZoneCoord> GetGhostZoneCoords() const;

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

	struct FGhostZone
	{
		TWeakObjectPtr<ASVZoneActor> Actor;
		/** The owner's latest state and timers. */
		FSVZonePublicState Wanted;
		double CollapseIn = 0.0;
		FSVBrokenCells Broken;
		/** What the actor shows (Generation 0: nothing yet). */
		int32 ShownGeneration = 0;
		int32 ShownAttempt = INDEX_NONE;
		bool bBuilding = false;
		UE::Tasks::TTask<TSharedPtr<FSVZoneLayout>> Task;
	};
	TMap<FZoneCoord, FGhostZone> Ghosts;
	void TickGhosts();

	void StartServer(UWorld& World);
	void StartGeneration(const FZoneCoord& Coord, bool bReplay);
	void FinishBuild(FPendingBuild& Build);
	void SyncActor(const FZoneCoord& Coord);
	double ServerTimeNow() const;
	void LoadState(TMap<FZoneCoord, FSVZoneRuntimeState>& OutZones);
	void SaveState() const;
	void LogStats();
	void LogClientStats();
	void OnPreGC();
	void OnPostGC();

	bool SpawnNearCentre(const ASVZoneActor& Actor, const FSVZoneLayout& Layout, FVector& OutLocation) const;
	/** Decides which zones have shapes on this machine and runs their build steps, nearest first. */
	void UpdateStreaming();
	void ForEachZoneActor(TFunctionRef<void(ASVZoneActor&)> Fn) const;

	struct FSwapJob
	{
		const TCHAR* Label = nullptr;
		TFunction<bool()> Step;
	};
	TArray<FSwapJob> SwapJobs;
	int32 BodiesThisFrame = 0;
	uint64 BodiesFrame = MAX_uint64;
	bool bFlushingSwapWork = false;

	struct FAreaRequest
	{
		FVector Location = FVector::ZeroVector;
		double Until = 0.0;
	};
	TArray<FAreaRequest> AreaRequests;
	/** When a built zone first had every player beyond radius + drop_extra_m. */
	TMap<FZoneCoord, double> FarSince;
	int32 UrgentBuilds = 0;
	/** While an urgent build runs its steps do not count as swap work (it is a loading pause, not streaming in play). */
	bool bInUrgentBuild = false;
	uint64 LastUrgentFrame = MAX_uint64;
	/** Swap hitches are counted only in play: on the server once the zones are ready, on a client 5 s after it first had a body. */
	bool bPlaying = false;
	double FirstBodyAt = 0.0;
	/** Where each player's body was last frame (a new or jumped body marks a loading pause). */
	TMap<TWeakObjectPtr<const APawn>, FVector> LastBodyAt;
	TMap<TWeakObjectPtr<const APawn>, FVector> SeenBodies;
	TSet<TWeakObjectPtr<const APlayerController>> LastControllers;
	TSet<TWeakObjectPtr<const APlayerController>> SeenControllers;
	int32 StreamDrops = 0;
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
