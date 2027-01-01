#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVBlockHash.h"
#include "SVBuildRules.h"
#include "SVCombat.h"
#include "SVStructure.h"
#include "SVZoneCoord.h"
#include "SVBuildSubsystem.generated.h"

class ASVStructureActor;
class ASVZoneActor;
class USVZoneManagerSubsystem;

/** Why a piece left the world. */
enum class ESVPieceGone : uint8
{
	/** Broken by damage, collapse or decay: a chest drops its contents. */
	Destroyed,
	/** Taken down by a player for materials. */
	Salvaged,
	/** The zone collapsed: everything in it is gone (GAME_SPEC 3.3), chests included. */
	ZoneCollapsed,
	/** A Claim Marker of a plot that expired. */
	Expired,
};

/** A placed player piece (server). */
struct SOLARVOIDBUILD_API FSVPlacedPiece
{
	int32 Id = 0;
	FName Piece;
	FTransform Transform;
	double Health = 0.0;
	double MaxHealth = 0.0;
	/** Player key of whoever placed it. */
	FString Builder;
	/** Anchor plot it stands on, or INDEX_NONE. */
	int32 Plot = INDEX_NONE;
	bool bGrounded = false;
};

/**
 * Building and destruction on the server (GAME_SPEC 9). Owns every structure rule decision:
 * - generated buildings: one FSVStructure per building, made on first damage, from the zone's layout minus broken cells;
 * - player pieces: one FSVStructure per zone, mirrored to clients by an ASVStructureActor;
 * - damage (who may damage what, Anchor multiplier), staged collapse in waves with a per-zone limit (queued, never dropped),
 *   decay, salvage, repair, Anchor plots and their expiry, navigation updates, collapse noise, and the save file.
 * Items, Banks, chests and messages belong to the game mode (Net), which listens to the delegates below.
 */
UCLASS()
class SOLARVOIDBUILD_API USVBuildSubsystem : public UTickableWorldSubsystem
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

	// ---- Requests (the game mode checks and moves items; these check the world) ----

	/**
	 * Places a piece aimed at AimCm (snapped) by Builder standing at BuilderCm. Checks reach, the zone, plots (Anchors: only on a
	 * plot the builder owns; a Claim Marker only on an unowned plot), overlap, support, and a Bank's open sky.
	 * On success the piece exists and OnPieceAdded has fired.
	 */
	bool PlacePiece(const FString& Builder, const FString& BuilderName, FName Piece, const FVector& AimCm, double YawDeg, const FVector& BuilderCm,
		FString& OutWhy, int32& OutId, FZoneCoord& OutZone, bool bAdmin = false);
	/** Checks a placement without placing it (preview). */
	/** bAdmin (admin command, tests): no reach or plot rules; the world rules (overlap, support, open sky) still apply. */
	/** MovingId: the piece being moved (a Core): it is left out of the overlap and support checks and must stay on its plot. */
	bool CanPlace(const FString& Builder, FName Piece, const FVector& AimCm, double YawDeg, const FVector& BuilderCm, FString& OutWhy, FTransform& OutTransform, bool bAdmin = false,
		int32 MovingId = INDEX_NONE) const;
	/**
	 * Owner ruling (M5): the plot owner moves the Core within its plot. Nothing changes unless the new spot passes every
	 * placement check; then the Core moves at once, keeping its health.
	 */
	bool CanMoveCore(const FString& Who, const FZoneCoord& Zone, int32 Id, const FVector& AimCm, double YawDeg, const FVector& WhoCm, FString& OutWhy, FTransform& OutTransform) const;
	bool MoveCore(const FString& Who, const FZoneCoord& Zone, int32 Id, const FVector& AimCm, double YawDeg, const FVector& WhoCm, FString& OutWhy);
	/** The standing Core of a plot, or INDEX_NONE. */
	int32 CoreOf(const FZoneCoord& Zone, int32 Plot) const;
	/** Takes a piece down for materials (GAME_SPEC 9.1: up to 50%). */
	bool SalvagePiece(const FString& Who, const FZoneCoord& Zone, int32 Id, const FVector& WhoCm, FString& OutWhy, TArray<FSVItemCost>& OutItems);
	/** Materials to repair a piece; empty if it needs none or may not be repaired by Who. */
	bool RepairCost(const FString& Who, const FZoneCoord& Zone, int32 Id, const FVector& WhoCm, FString& OutWhy, TArray<FSVItemCost>& OutCost) const;
	/** Restores a piece to full health (after the game mode took the materials). */
	void Repair(const FZoneCoord& Zone, int32 Id);

	/** The piece or generated cell a player is aiming at (for salvage/repair), from a trace. */
	bool PieceInFront(const FVector& EyeCm, const FVector& Dir, double ReachCm, FZoneCoord& OutZone, int32& OutId) const;

	// ---- Damage ----

	/** A hit on a structure piece or generated cell. AttackerKey empty = an Echo. Returns damage done (0 if not allowed). */
	double DamagePiece(const FZoneCoord& Zone, int32 Id, double Raw, FName Source, const FString& AttackerKey);
	double DamageCell(const FZoneCoord& Zone, int32 Packed, double Raw, FName Source, const FString& AttackerKey);
	/** Explosion: every structure within the radius, damage falling to half at the edge. Returns pieces and cells hit. */
	int32 Explode(const FVector& CenterCm, double RadiusCm, double Damage, const FString& AttackerKey);
	/** Echoes (GAME_SPEC 9.3): the nearest structure part within Reach of From. */
	bool FindStructureNear(const FVector& FromCm, double ReachCm, FVector& OutPointCm) const;
	/** An Echo's attack on the nearest structure part within Reach. Returns true if something was hit. */
	bool EchoAttack(const FVector& FromCm, double ReachCm, double Damage);

	// ---- Plots (GAME_SPEC 9.3) ----

	bool IsAnchor(const FZoneCoord& Zone) const;
	/** M5 (owner ruling: Echoes in an Anchor are drawn to base Cores): the standing Core nearest At, if At is in an Anchor zone. */
	bool NearestAnchorCore(const FVector& AtCm, FVector& OutCm) const;
	/** M6.4: the best crafting station (Workbench, Workshop) within reach that stands on a plot this player owns; Hand if none. */
	ESVStation StationNear(const FString& Player, const FVector& AtCm, double ReachCm) const;
	/** Plot index at a world point in an Anchor, or INDEX_NONE. */
	int32 PlotAt(const FVector& WorldCm, FZoneCoord* OutZone = nullptr) const;
	const FSVPlotState* FindPlot(const FZoneCoord& Zone, int32 Index) const;
	/** Owned plots with their seconds left (very large while built on). */
	TArray<TTuple<FZoneCoord, int32, double>> PlotsOf(const FString& Owner) const;
	/** M6.6: where this player's recruits stay: the Core on the player's first plot, else that plot's middle (ground level). */
	bool HomeOf(const FString& Owner, FVector& OutCm) const;
	int32 CountPieces(const FZoneCoord& Zone) const;
	const FSVPlacedPiece* FindPiece(const FZoneCoord& Zone, int32 Id) const;
	TArray<FSVPlacedPiece> PiecesIn(const FZoneCoord& Zone) const;
	/** Generated cells broken in a zone's current generation. */
	int32 CountBroken(const FZoneCoord& Zone) const;
	/** Pieces and cells waiting to fall (the wave limit queues them). */
	int32 CountQueued(const FZoneCoord& Zone) const;
	/** Longest queue any zone has had (budget report). */
	int32 GetPeakQueue() const { return PeakQueue; }
	/** True if anything blocks straight up from a point (a roof: GAME_SPEC 9.4). */
	bool HasRoof(const FVector& WorldCm, const AActor* Ignore = nullptr) const;

	// ---- Delegates for the game mode ----

	DECLARE_MULTICAST_DELEGATE_FourParams(FOnPiece, const FZoneCoord&, const FSVPlacedPiece&, const FSVPieceDef&, ESVPieceGone);
	/** A piece was placed (or restored from the save): ESVPieceGone is unused (Destroyed). */
	FOnPiece OnPieceAdded;
	FOnPiece OnPieceRemoved;
	DECLARE_MULTICAST_DELEGATE_FourParams(FOnPlot, const FZoneCoord&, int32, const FString& /*Owner*/, double /*SecondsLeft*/);
	/** An owned plot became empty: its 3-day timer started (warn the owner). */
	FOnPlot OnPlotTimerStarted;
	/** An empty plot expired, or a base fell apart: the owner lost it. */
	FOnPlot OnPlotLost;
	/** The Core of an owned plot broke: the base falls apart in SecondsLeft unless a new Core is built. */
	FOnPlot OnCoreLost;
	/** A new Core stopped a base falling apart. */
	FOnPlot OnCoreRestored;
	/** Navigation must change: zone, blocked footprints and cleared footprints (zone-local metres). */
	DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnObstacles, const FZoneCoord&, const TArray<FBox2D>&, const TArray<FBox2D>&);
	FOnObstacles OnObstaclesChanged;

	/** Saves now (autosave, snapshots, clean shutdown). */
	void SaveNow() const;
	/** One line per zone with structures (tests and snapshots). */
	TArray<FString> DebugLines() const;
	/** Saved structure state per zone, without health (it decays): pieces, broken cells, plot owners (restart test snapshots). */
	TArray<FString> SnapshotLines() const;

	/** Statistics for logs and tests. */
	struct FStats
	{
		int32 Placed = 0;
		int32 Refused = 0;
		int32 CellsBroken = 0;
		int32 PiecesBroken = 0;
		int32 Waves = 0;
		int32 Salvaged = 0;
		int32 Repaired = 0;
		int32 Decayed = 0;
		int32 Claims = 0;
		int32 PlotsLost = 0;
		int32 CoresLost = 0;
		int32 CoresRestored = 0;
		int32 CoresMoved = 0;
		int32 FellApart = 0;
		int32 AnchorBlastsBlocked = 0;
		int32 EchoHits = 0;
		int32 DeniedHits = 0;
	};
	const FStats& GetStats() const { return Stats; }

private:
	struct FQueued
	{
		/** INDEX_NONE = a player piece; else the layout building index. */
		int32 Building = INDEX_NONE;
		int32 Id = 0;
	};

	struct FZoneBuild
	{
		int32 Generation = 0;
		bool bAnchor = false;
		TMap<int32, FSVStructure> Buildings;
		/** Damaged generated cells (packed id -> health). */
		TMap<int32, double> CellHealth;
		TArray<int32> Broken;
		FSVStructure Player;
		TMap<int32, FSVPlacedPiece> Pieces;
		int32 NextPieceId = 1;
		TWeakObjectPtr<ASVStructureActor> Actor;
		TArray<FQueued> Queue;
		TSet<int64> QueuedKeys;
		double NextWaveAt = 0.0;
		TMap<int32, FSVPlotState> Plots;
		bool bNavDirty = false;
		bool bPlotsDirty = false;
	};

	static int64 QueueKey(int32 Building, int32 Id) { return (int64(Building + 1) << 32) | uint32(Id); }

	FZoneBuild* ZoneFor(const FZoneCoord& Coord);
	const FZoneBuild* ZoneFor(const FZoneCoord& Coord) const;
	ASVZoneActor* ZoneActor(const FZoneCoord& Coord) const;
	ASVStructureActor* EnsureActor(const FZoneCoord& Coord, FZoneBuild& Z);
	FSVStructure* BuildingStructure(const FZoneCoord& Coord, FZoneBuild& Z, int32 Building);
	FBox CellBounds(const ASVZoneActor& Actor, int32 Packed, bool* bOutGround = nullptr) const;
	bool PlotOwnerOf(const FZoneBuild& Z, const FSVPlacedPiece& Piece, FString& OutOwner) const;
	static int32 CoreIn(const FZoneBuild& Z, int32 Plot, int32 Except = INDEX_NONE);

	void OnZoneBuilt(const FZoneCoord& Coord, bool bRestored);
	void OnZoneCollapsed(const FZoneCoord& Coord);
	void HandleCellHit(ASVZoneActor& Actor, int32 Packed, const FSVHit& Hit);
	void HandlePieceHit(ASVStructureActor& Actor, int32 Id, const FSVHit& Hit);

	void Enqueue(FZoneBuild& Z, int32 Building, int32 Id);
	/** Queues whatever in this structure can no longer stand. */
	void EvaluateAndQueue(FZoneBuild& Z, int32 Building);
	void RunWave(const FZoneCoord& Coord, FZoneBuild& Z);
	void RemovePiece(const FZoneCoord& Coord, FZoneBuild& Z, int32 Id, ESVPieceGone Why);
	void AddPieceInternal(const FZoneCoord& Coord, FZoneBuild& Z, const FSVPlacedPiece& Piece, bool bRestored);
	void UpdatePlotTimers(const FZoneCoord& Coord, FZoneBuild& Z);
	void PublishPlots(const FZoneCoord& Coord, FZoneBuild& Z);
	void PublishObstacles(const FZoneCoord& Coord, FZoneBuild& Z);
	void TickDecay(double Seconds);
	void TickFallApart(double Seconds);
	bool Overlaps(const FSVPieceDef& Def, const FTransform& T, int32 IgnoreId = INDEX_NONE) const;
	bool IsGrounded(const FZoneCoord& Coord, const FBox& Bounds) const;
	double ServerTime() const;
	FString SavePath() const;
	void Load();

	bool bRunning = false;
	/** -SVBlockHashLog: log the server's blocking hash of changed zones (RunBuildTest). */
	bool bHashLog = false;
	FSVBlockHashWatcher HashWatcher;
	TWeakObjectPtr<USVZoneManagerSubsystem> Zones;
	TMap<FZoneCoord, FZoneBuild> ZoneBuilds;
	/** Loaded from the save, applied when each zone is built. */
	TMap<FZoneCoord, TSharedPtr<class FJsonObject>> PendingRestore;
	double DecayAccum = 0.0;
	double PlotAccum = 0.0;
	int32 PeakQueue = 0;
	FStats Stats;
};
