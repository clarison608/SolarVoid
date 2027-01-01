#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Tasks/Task.h"
#include "SVCombat.h"
#include "SVZoneCoord.h"
#include "SVZoneLayout.h"
#include "SVZoneTypes.h"
#include "SVZoneActor.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UProceduralMeshComponent;
class UStaticMeshComponent;
class UTextRenderComponent;

/**
 * What every client needs to rebuild a zone and show its state (GAME_SPEC 4.3 step 10, 10).
 * Exact timers stay on the server: clients get the approximate state, plus the Fade end while fading.
 */
USTRUCT()
struct SOLARVOIDWORLD_API FSVZonePublicState
{
	GENERATED_BODY()

	UPROPERTY() FZoneCoord Coord;
	UPROPERTY() FName ProfileType;
	UPROPERTY() int64 WorldSeed = 0;
	UPROPERTY() int32 Generation = 0;
	UPROPERTY() int32 GeneratorVersion = 0;
	UPROPERTY() int32 Attempt = INDEX_NONE;
	UPROPERTY() EDeadZone DeadZone = EDeadZone::None;
	UPROPERTY() EZoneState State = EZoneState::Rebuilding;
	/** Server world time when this generation appeared; the collapse animation of cut buildings runs from here. */
	UPROPERTY() double BuiltAtServerTime = 0.0;
	/** Server world time when the zone collapses. Sent only while fading. */
	UPROPERTY() double CollapseAtServerTime = 0.0;
	/** The server's VisualHash; clients compare their rebuild against it. */
	UPROPERTY() int64 LayoutHash = 0;
};

/**
 * Generated building cells destroyed in the current generation (GAME_SPEC 9.2): the zone's change list against its seed.
 * Replicated, so blocking geometry is the same for everyone; the server decides every break.
 */
USTRUCT()
struct SOLARVOIDWORLD_API FSVBrokenCells
{
	GENERATED_BODY()

	UPROPERTY() int32 Generation = 0;
	/** Packed (building << 16 | cell), in the order they broke. */
	UPROPERTY() TArray<int32> Cells;
};

/** One zone in the world: ground, buildings, props, rubble, and the Void box. Spawned and driven by the server's zone manager. */
UCLASS()
class SOLARVOIDWORLD_API ASVZoneActor : public AActor, public ISVHittable
{
	GENERATED_BODY()

public:
	ASVZoneActor();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** Server: a new generation is ready. */
	void ServerApplyLayout(TSharedPtr<const FSVZoneLayout> Layout, const FSVZonePublicState& NewState);
	/** Server: lifecycle state changed (Fade, Void, Rebuilding). */
	void ServerSetState(EZoneState NewState, double CollapseAtServerTime);

	const FSVZonePublicState& GetPublicState() const { return PublicState; }
	/** M7.4 (server): a ghost of another Region's zone; hits on its buildings change nothing here. */
	void SetGhost(bool bInGhost) { bGhost = bInGhost; }
	bool IsGhost() const { return bGhost; }
	/** The built layout (server: full, with loot and spawns; client: visible part). Null until built. */
	TSharedPtr<const FSVZoneLayout> GetLayout() const { return Layout; }
	/** True when this machine's layout of the current generation matches the server's hash (built or not). */
	bool IsBuiltAndVerified() const;
	/** True when the zone is active and its content (ground, collision, buildings) exists on this machine. */
	bool HasWorld() const { return Layout.IsValid() && bContentReady && SolarVoid::ZoneClock::IsActive(PublicState.State); }
	/** True when the zone is active and its layout (data) exists here, whether or not its shapes are built (M6.7 streaming). */
	bool HasLayout() const { return Layout.IsValid() && SolarVoid::ZoneClock::IsActive(PublicState.State); }

	/**
	 * M6.7 streaming: whether this machine should have the zone's shapes and collision. Off: they are removed a step at a time and
	 * the layout stays. On: they are built from the layout. True by default (maps and tests without the zone manager's streaming).
	 */
	void SetContentWanted(bool bWanted);
	bool IsContentWanted() const { return bContentWanted; }
	/** Shapes built, or build steps queued. */
	bool HasOrBuildsContent() const { return bContentReady || bBuildQueued; }
	/** The zone manager runs build steps itself, nearest zone first; the actor then leaves them to it. */
	void SetStepsDrivenByManager(bool bDriven) { bStepsDrivenByManager = bDriven; }
	bool IsStepsDrivenByManager() const { return bStepsDrivenByManager; }
	/** Runs queued steps while the zone manager's per-frame budget allows. */
	void RunSteps();
	/** Ground tiles built on this machine (tests and stats). */
	int32 NumGroundTiles() const { return GroundTiles.Num(); }

	/** Debug: show a floating label with coordinate, type and state (sv.Zone.Labels). */
	static bool AreLabelsEnabled();

	/** Milliseconds of game-thread time the last content build took, over all its steps. */
	double GetLastBuildMs() const { return LastBuildMs; }
	/** Milliseconds of the longest single step of the last build (what one frame can cost). */
	double GetLastLongestStepMs() const { return LastLongestStepMs; }
	/** True once this machine shows the collapse of cut buildings in its final state. */
	bool IsCollapseShownFinal() const { return bRubbleFinal; }
	/** Tests: play the collapse from the start in fixed steps, as a watching client would see it. */
	void PlayCollapseForTest(double StepSeconds);
	/** Current transforms of the visible rubble pieces, in world space (for tests). */
	TArray<FTransform> GetRubbleVisualTransforms() const;
	/** Transforms of the rubble collision shapes, in world space (for tests). */
	TArray<FTransform> GetRubbleBlockerTransforms() const;

	/** Server: these generated building cells are destroyed (packed ids). Their shapes and collision go at once, for everyone. */
	void ServerBreakCells(const TArray<int32>& Packed);
	/** Server: restores broken cells from a save before or after the build (same generation only). */
	void ServerRestoreBrokenCells(int32 Generation, const TArray<int32>& Packed);
	/** The generated cell shown by this component instance, or INDEX_NONE. */
	int32 CellAt(const UPrimitiveComponent* Component, int32 Item) const;
	/** Server: who handles hits on generated cells (the Build module). Packed cell id and the hit. */
	static TFunction<void(ASVZoneActor&, int32, const FSVHit&)> OnCellHit;

	// ISVHittable: hits on building cells go to OnCellHit; the ground, props and rubble cannot be hit.
	virtual void SVApplyHit(const FSVHit& Hit) override;
	virtual bool SVIsHittablePart(const UPrimitiveComponent* Component, int32 Item) const override { return CellAt(Component, Item) != INDEX_NONE; }

	static int32 PackCell(int32 Building, int32 Cell) { return (Building << 16) | (Cell & 0xFFFF); }
	static void UnpackCell(int32 Packed, int32& OutBuilding, int32& OutCell) { OutBuilding = Packed >> 16; OutCell = Packed & 0xFFFF; }
	const FSVBrokenCells& GetBrokenCells() const { return BrokenCells; }
	/** Hash of every blocking shape this machine has for the zone (cm-rounded world transforms); equal on all machines when they agree. */
	uint64 BlockingHash(int32* OutShapes = nullptr) const;
	/** Cosmetic falling chunks this client shows now. */
	int32 NumDebris() const { return Debris.Num(); }
	/** Client: cosmetic falling chunks for a broken box (also used by player structures). Capped by building.json client_max_debris. */
	void SpawnDebris(FName Visual, const FBox& WorldBox);

	/** Runs every queued build or clear step now (tests). In play, steps run over several frames within the zone manager's budget. */
	void FinishBuildNow();
	/** True while build or clear steps are queued. */
	bool HasPendingSteps() const { return !Steps.IsEmpty(); }

private:
	bool bGhost = false;

	UFUNCTION()
	void OnRep_PublicState();
	UFUNCTION()
	void OnRep_BrokenCells();
	/** Moves broken cells' instances away (no collision, not drawn). bDebris: also show them falling (clients). */
	void ApplyBrokenCells(bool bDebris);
	void TickDebris(float DeltaSeconds);

	void RefreshFromState();
	void StartClientGeneration();
	/** One square tile of ground: open ground and skirts in section 0, roads in section 1. Both collide. */
	void BuildGroundTile(const FSVZoneLayout& L, int32 TileX, int32 TileY, int32 TileCells);
	void BuildWater(const FSVZoneLayout& L);
	void BuildRubbleVisuals(const FSVZoneLayout& L, bool bAllowAnimation);
	/** Queues the steps that build the layout's components, after the steps that remove the old ones. */
	void BeginBuild(TSharedPtr<const FSVZoneLayout> InLayout, bool bAllowAnimation);
	/** Queues removal of every content component; the zone shows nothing new until a build. */
	void RetireContent(bool bClearGround);
	void RunOneStep();
	/** Tells the manager a step made or removed collision bodies (they count against the frame's swap work). */
	void NoteBodies(int32 Count) const;
	void OnBuildStepsDone();
	void SetVoidVisible(bool bVisible);
	double ServerTimeNow() const;
	bool IsCollapseWatched(const FVector& FocusWorld) const;
	void UpdateRubble(double SecondsSinceBuilt);
	/** M6.8: the collapse sound and dust, where the rubble falls. */
	void OnCollapseAnimationStarts(const FSVZoneLayout& L);
	void UpdateLabel();

	UMaterialInstanceDynamic* MaterialFor(FName VisualId);
	UStaticMesh* MeshFor(FName VisualId) const;
	UInstancedStaticMeshComponent* NewInstances(FName VisualId, bool bCollision, bool bVisible, const FString& Prefix);

	UPROPERTY(ReplicatedUsing = OnRep_PublicState)
	FSVZonePublicState PublicState;

	UPROPERTY(ReplicatedUsing = OnRep_BrokenCells)
	FSVBrokenCells BrokenCells;
	/** Cells whose instances are already moved away on this machine. */
	TSet<int32> AppliedBroken;
	/** Per standing cell (packed): which batch and instance shows it; resolved to components when the build finishes. */
	TMap<int32, TPair<FString, int32>> PendingCellSlots;
	TMap<FString, TSharedRef<TWeakObjectPtr<UInstancedStaticMeshComponent>>> PendingBatchMade;
	TMap<int32, TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>, int32>> CellSlots;
	/** Reverse of CellSlots. */
	TMap<TPair<const UPrimitiveComponent*, int32>, int32> SlotCells;

	struct FDebrisChunk
	{
		FVector Location = FVector::ZeroVector;
		FVector Velocity = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		FRotator Spin = FRotator::ZeroRotator;
		FVector Scale = FVector::OneVector;
		float Age = 0.0f;
		float GroundZ = 0.0f;
		FName Visual;
	};
	TArray<FDebrisChunk> Debris;
	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UInstancedStaticMeshComponent>> DebrisIsms;

	UPROPERTY(VisibleAnywhere, Category = "Zone")
	TObjectPtr<USceneComponent> Root;

	/** M6.7: the ground in tiles, each its own mesh and collision, so one build step stays inside the frame budget. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UProceduralMeshComponent>> GroundTiles;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UProceduralMeshComponent>> RetiredGround;

	UPROPERTY(VisibleAnywhere, Category = "Zone")
	TObjectPtr<UStaticMeshComponent> Water;

	UPROPERTY(VisibleAnywhere, Category = "Zone")
	TObjectPtr<UStaticMeshComponent> VoidBox;

	UPROPERTY(VisibleAnywhere, Category = "Zone")
	TObjectPtr<UTextRenderComponent> Label;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> ContentInstances;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> RubbleVisuals;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> RubbleBlockers;

	/** Components waiting to be destroyed by a clear step. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> Retired;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UMaterialInstanceDynamic>> Materials;

	struct FStep
	{
		const TCHAR* Name;
		TFunction<void()> Run;
	};
	/** Queued build and clear work, run a little per frame (GAME_SPEC 11.5: no swap hitch over 50 ms). */
	TArray<FStep> Steps;
	int32 NextStep = 0;
	bool bContentReady = false;
	bool bBuildQueued = false;
	bool bContentWanted = true;
	bool bStepsDrivenByManager = false;
	/** Set while FinishBuildNow runs: ground collision is cooked at once instead of on a worker thread. */
	bool bCookGroundNow = false;
	double BuildStepMs = 0.0;
	double LongestStepMs = 0.0;
	double LastLongestStepMs = 0.0;

	TSharedPtr<const FSVZoneLayout> Layout;
	/** Per rubble piece: which visual component and instance shows it. */
	TArray<TPair<int32, int32>> RubbleSlots;
	bool bRubbleAnimating = false;
	bool bRubbleFinal = false;
	/** Generation whose collapse has been shown in its final state: never rewound. */
	int32 FinalShownGeneration = INDEX_NONE;

	/** Key of what is built or being built: generation, attempt, dead zone. */
	FIntVector BuiltKey = FIntVector(INDEX_NONE);
	FIntVector PendingKey = FIntVector(INDEX_NONE);
	UE::Tasks::TTask<TSharedPtr<FSVZoneLayout>> PendingTask;
	bool bTaskRunning = false;
	double LastBuildMs = 0.0;
};
