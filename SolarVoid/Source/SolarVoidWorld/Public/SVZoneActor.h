#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Tasks/Task.h"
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

/** One zone in the world: ground, buildings, props, rubble, and the Void box. Spawned and driven by the server's zone manager. */
UCLASS()
class SOLARVOIDWORLD_API ASVZoneActor : public AActor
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
	/** The built layout (server: full, with loot and spawns; client: visible part). Null until built. */
	TSharedPtr<const FSVZoneLayout> GetLayout() const { return Layout; }
	/** True when this machine's rebuild matches the server's hash. */
	bool IsBuiltAndVerified() const;
	/** True when the zone is active and its content (ground, collision, buildings) exists on this machine. */
	bool HasWorld() const { return Layout.IsValid() && bContentReady && SolarVoid::ZoneClock::IsActive(PublicState.State); }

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

	/** Runs every queued build or clear step now (tests). In play, steps run over several frames within the zone manager's budget. */
	void FinishBuildNow();
	/** True while build or clear steps are queued. */
	bool HasPendingSteps() const { return !Steps.IsEmpty(); }

private:
	UFUNCTION()
	void OnRep_PublicState();

	void RefreshFromState();
	void StartClientGeneration();
	void BuildGround(const FSVZoneLayout& L, bool bRoads);
	void BuildRubbleVisuals(const FSVZoneLayout& L, bool bAllowAnimation);
	/** Queues the steps that build the layout's components, after the steps that remove the old ones. */
	void BeginBuild(TSharedPtr<const FSVZoneLayout> InLayout, bool bAllowAnimation);
	/** Queues removal of every content component; the zone shows nothing new until a build. */
	void RetireContent(bool bClearGround);
	/** Runs queued steps while the zone manager's per-frame budget allows. */
	void RunSteps();
	void RunOneStep();
	void OnBuildStepsDone();
	void SetVoidVisible(bool bVisible);
	double ServerTimeNow() const;
	bool IsCollapseWatched(const FVector& FocusWorld) const;
	void UpdateRubble(double SecondsSinceBuilt);
	void UpdateLabel();

	UMaterialInstanceDynamic* MaterialFor(FName VisualId);
	UStaticMesh* MeshFor(FName VisualId) const;
	UInstancedStaticMeshComponent* NewInstances(FName VisualId, bool bCollision, bool bVisible, const FString& Prefix);

	UPROPERTY(ReplicatedUsing = OnRep_PublicState)
	FSVZonePublicState PublicState;

	UPROPERTY(VisibleAnywhere, Category = "Zone")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, Category = "Zone")
	TObjectPtr<UProceduralMeshComponent> Terrain;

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
