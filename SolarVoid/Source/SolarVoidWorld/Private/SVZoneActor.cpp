#include "SVZoneActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UnrealNetwork.h"
#include "ProceduralMeshComponent.h"
#include "SVGameData.h"
#include "SVZoneGenerator.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidWorldLog.h"

namespace
{
	TAutoConsoleVariable<int32> CVarZoneLabels(
		TEXT("sv.Zone.Labels"), 0,
		TEXT("1 shows a floating label over every zone with its coordinate, type and state."),
		ECVF_Default);

	constexpr double CmPerM = 100.0;

	FTransform ToWorldUnits(const FTransform& Metres)
	{
		FTransform Out = Metres;
		Out.SetLocation(Metres.GetLocation() * CmPerM);
		return Out;
	}

	FIntVector KeyOf(const FSVZonePublicState& State)
	{
		return FIntVector(State.Generation, State.Attempt, int32(State.DeadZone));
	}

	FName GroundVisual(const FSVZoneLayout& L)
	{
		switch (L.DeadZone)
		{
		case EDeadZone::Grey: return TEXT("ground_grey");
		case EDeadZone::Black: return TEXT("ground_black");
		default: return FName(*FString::Printf(TEXT("ground_%s"), *L.ProfileType.ToString()));
		}
	}
}

ASVZoneActor::ASVZoneActor()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(2.0f);
	SetMinNetUpdateFrequency(0.5f);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	Terrain = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Terrain"));
	Terrain->SetupAttachment(Root);
	Terrain->bUseAsyncCooking = true;
	Terrain->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);

	Water = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Water"));
	Water->SetupAttachment(Root);
	Water->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Water->SetVisibility(false);

	VoidBox = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VoidBox"));
	VoidBox->SetupAttachment(Root);
	VoidBox->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	VoidBox->SetCastShadow(false);

	Label = CreateDefaultSubobject<UTextRenderComponent>(TEXT("Label"));
	Label->SetupAttachment(Root);
	Label->SetHorizontalAlignment(EHTA_Center);
	Label->SetWorldSize(800.0f);
	Label->SetVisibility(false);
	Label->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ASVZoneActor::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVZoneActor, PublicState);
}

bool ASVZoneActor::AreLabelsEnabled()
{
	return CVarZoneLabels.GetValueOnGameThread() != 0;
}

void ASVZoneActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (bTaskRunning)
	{
		PendingTask.Wait();
		bTaskRunning = false;
	}
	Super::EndPlay(EndPlayReason);
}

double ASVZoneActor::ServerTimeNow() const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return 0.0;
	}
	const AGameStateBase* GameState = World->GetGameState();
	return GameState ? GameState->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
}

bool ASVZoneActor::IsBuiltAndVerified() const
{
	return Layout.IsValid() && bContentReady && BuiltKey == KeyOf(PublicState) && int64(Layout->VisualHash) == PublicState.LayoutHash;
}

void ASVZoneActor::ServerApplyLayout(TSharedPtr<const FSVZoneLayout> InLayout, const FSVZonePublicState& NewState)
{
	check(HasAuthority());
	PublicState = NewState;
	PublicState.LayoutHash = int64(InLayout->VisualHash);
	Layout = InLayout;
	BuiltKey = KeyOf(PublicState);
	BeginBuild(InLayout, true);
	ForceNetUpdate();
}

void ASVZoneActor::ServerSetState(EZoneState NewState, double CollapseAtServerTime)
{
	check(HasAuthority());
	const bool bChanged = PublicState.State != NewState || PublicState.CollapseAtServerTime != CollapseAtServerTime;
	PublicState.State = NewState;
	PublicState.CollapseAtServerTime = CollapseAtServerTime;
	if (bChanged)
	{
		RefreshFromState();
		ForceNetUpdate();
	}
}

void ASVZoneActor::OnRep_PublicState()
{
	RefreshFromState();
}

void ASVZoneActor::RefreshFromState()
{
	const FSVGameData& Data = FSVGameData::Get();
	const double Size = Data.Server.ZoneSizeMeters;
	Label->SetRelativeLocation(FVector(Size * 0.5, Size * 0.5, Data.Lighting.ZoneLabelHeightM) * CmPerM);

	if (!SolarVoid::ZoneClock::IsActive(PublicState.State))
	{
		if (Layout.IsValid() || bContentReady || bBuildQueued)
		{
			// The Void box covers the zone at once; the old shapes are removed a step at a time behind it.
			RetireContent(true);
			Layout.Reset();
			BuiltKey = FIntVector(INDEX_NONE);
		}
		SetVoidVisible(true);
		return;
	}
	SetVoidVisible(!bContentReady);
	if (!HasAuthority() && PublicState.Generation > 0 && KeyOf(PublicState) != BuiltKey && KeyOf(PublicState) != PendingKey)
	{
		StartClientGeneration();
	}
}

void ASVZoneActor::StartClientGeneration()
{
	if (bTaskRunning)
	{
		return; // Tick starts the next one when this finishes
	}
	if (PublicState.GeneratorVersion != FSVZoneGenerator::Version)
	{
		UE_LOG(LogSolarVoidWorld, Error, TEXT("Zone %s: server generator version %d, this client has %d; the layout may differ"),
			*PublicState.Coord.ToString(), PublicState.GeneratorVersion, FSVZoneGenerator::Version);
	}
	FSVGenRequest Request;
	Request.WorldSeed = uint64(PublicState.WorldSeed);
	Request.Coord = PublicState.Coord;
	Request.Generation = PublicState.Generation;
	Request.ProfileType = PublicState.ProfileType;
	Request.bServerContent = false;
	Request.ReplayDead = PublicState.DeadZone;
	Request.ReplayAttempt = PublicState.DeadZone == EDeadZone::None ? PublicState.Attempt : INDEX_NONE;
	PendingKey = KeyOf(PublicState);
	bTaskRunning = true;
	PendingTask = UE::Tasks::Launch(TEXT("SVZoneClientGenerate"), [Request]() -> TSharedPtr<FSVZoneLayout>
	{
		return MakeShared<FSVZoneLayout>(FSVZoneGenerator::Generate(FSVGameData::Get(), Request));
	});
}

void ASVZoneActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (bTaskRunning && PendingTask.IsCompleted())
	{
		bTaskRunning = false;
		TSharedPtr<FSVZoneLayout> Result = PendingTask.GetResult();
		const FIntVector Finished = PendingKey;
		PendingKey = FIntVector(INDEX_NONE);
		if (Result.IsValid() && Finished == KeyOf(PublicState) && SolarVoid::ZoneClock::IsActive(PublicState.State))
		{
			Layout = Result;
			BuiltKey = Finished;
			BeginBuild(Result, true);
		}
		else
		{
			RefreshFromState();
		}
	}

	if (NextStep < Steps.Num())
	{
		RunSteps();
	}
	if (bRubbleAnimating && Layout.IsValid())
	{
		UpdateRubble(ServerTimeNow() - PublicState.BuiltAtServerTime);
	}
	UpdateLabel();
}

UStaticMesh* ASVZoneActor::MeshFor(FName VisualId) const
{
	const FSVVisualDef* Visual = FSVGameData::Get().FindVisual(VisualId);
	return (Visual && !Visual->Mesh.IsEmpty()) ? LoadObject<UStaticMesh>(nullptr, *Visual->Mesh) : nullptr;
}

UMaterialInstanceDynamic* ASVZoneActor::MaterialFor(FName VisualId)
{
	if (TObjectPtr<UMaterialInstanceDynamic>* Found = Materials.Find(VisualId))
	{
		return *Found;
	}
	const FSVVisualDef* Visual = FSVGameData::Get().FindVisual(VisualId);
	UMaterialInterface* Base = Visual ? LoadObject<UMaterialInterface>(nullptr, *Visual->Material) : nullptr;
	if (!Base)
	{
		return nullptr;
	}
	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, this);
	Mid->SetVectorParameterValue(TEXT("Color"), Visual->Color);
	Materials.Add(VisualId, Mid);
	return Mid;
}

UInstancedStaticMeshComponent* ASVZoneActor::NewInstances(FName VisualId, bool bCollision, bool bVisible, const FString& Prefix)
{
	UInstancedStaticMeshComponent* Ism = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(*(Prefix + VisualId.ToString()))));
	Ism->SetupAttachment(Root);
	Ism->SetStaticMesh(MeshFor(bCollision && !bVisible ? FName(TEXT("rubble_blocker")) : VisualId));
	if (bVisible)
	{
		Ism->SetMaterial(0, MaterialFor(VisualId));
	}
	if (bCollision)
	{
		Ism->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	}
	else
	{
		Ism->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Ism->SetHiddenInGame(!bVisible);
	Ism->SetCastShadow(bVisible);
	Ism->RegisterComponent();
	return Ism;
}

void ASVZoneActor::RetireContent(bool bClearGround)
{
	Steps.Reset();
	NextStep = 0;
	bBuildQueued = false;
	bContentReady = false;
	Water->SetVisibility(false);
	for (UInstancedStaticMeshComponent* Ism : ContentInstances)
	{
		Retired.Add(Ism);
	}
	for (UInstancedStaticMeshComponent* Ism : RubbleVisuals)
	{
		Retired.Add(Ism);
	}
	if (RubbleBlockers)
	{
		Retired.Add(RubbleBlockers);
	}
	Retired.RemoveAll([](const TObjectPtr<UInstancedStaticMeshComponent>& Ism) { return Ism == nullptr; });
	ContentInstances.Reset();
	RubbleVisuals.Reset();
	RubbleBlockers = nullptr;
	RubbleSlots.Reset();
	bRubbleAnimating = false;
	bRubbleFinal = false;

	// One component per step: destroying collision bodies is the expensive part.
	for (int32 K = 0; K < Retired.Num(); ++K)
	{
		Steps.Add({ TEXT("remove shapes"), [this]()
		{
			if (!Retired.IsEmpty())
			{
				if (UInstancedStaticMeshComponent* Ism = Retired.Pop())
				{
					Ism->DestroyComponent();
				}
			}
		} });
	}
	if (bClearGround)
	{
		Steps.Add({ TEXT("remove ground"), [this]() { Terrain->ClearAllMeshSections(); } });
	}
}

void ASVZoneActor::SetVoidVisible(bool bVisible)
{
	const FSVGameData& Data = FSVGameData::Get();
	const double Size = Data.Server.ZoneSizeMeters;
	if (!VoidBox->GetStaticMesh())
	{
		VoidBox->SetStaticMesh(MeshFor(TEXT("void")));
		VoidBox->SetMaterial(0, MaterialFor(TEXT("void")));
	}
	VoidBox->SetRelativeLocation(FVector(Size * 0.5, Size * 0.5, Data.Zones.Generation.RegionBaseHeightM) * CmPerM);
	VoidBox->SetRelativeScale3D(FVector(Size, Size, Data.Lighting.VoidHeightM));
	VoidBox->SetVisibility(bVisible);
	VoidBox->SetCollisionEnabled(bVisible ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
}

void ASVZoneActor::BuildGround(const FSVZoneLayout& L, bool bRoads)
{
	const int32 N = L.N;

	// Ground: one section for open ground and the skirts along each edge, one for roads. Both collide.
	TArray<FVector> Vertices;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	Vertices.Reserve(N * N + 8 * N);
	for (int32 J = 0; J < N; ++J)
	{
		for (int32 I = 0; I < N; ++I)
		{
			const double H = L.HeightAtVertex(I, J);
			Vertices.Add(FVector(I * L.CellM, J * L.CellM, H) * CmPerM);
			const double DX = L.HeightAtVertex(FMath::Min(I + 1, N - 1), J) - L.HeightAtVertex(FMath::Max(I - 1, 0), J);
			const double DY = L.HeightAtVertex(I, FMath::Min(J + 1, N - 1)) - L.HeightAtVertex(I, FMath::Max(J - 1, 0));
			Normals.Add(FVector(-DX, -DY, 2.0 * L.CellM).GetSafeNormal());
			UVs.Add(FVector2D(I * L.CellM / 4.0, J * L.CellM / 4.0));
		}
	}
	TArray<int32> GroundTris;
	TArray<int32> RoadTris;
	for (int32 J = 0; J < N - 1; ++J)
	{
		for (int32 I = 0; I < N - 1; ++I)
		{
			const int32 A = I + J * N;
			const int32 B = A + 1;
			const int32 C = A + N;
			const int32 D = C + 1;
			const bool bRoad = L.Road.Num() == N * N && L.Road[A] && L.Road[B] && L.Road[C] && L.Road[D];
			TArray<int32>& Tris = bRoad ? RoadTris : GroundTris;
			Tris.Append({ A, C, B, B, C, D });
		}
	}
	if (bRoads)
	{
		if (RoadTris.IsEmpty())
		{
			Terrain->ClearMeshSection(1);
		}
		else
		{
			Terrain->CreateMeshSection_LinearColor(1, Vertices, RoadTris, Normals, UVs, {}, {}, true);
			Terrain->SetMaterial(1, MaterialFor(TEXT("road")));
		}
		return;
	}

	// Skirts close the gap where neighbouring zones meet at different heights (cliffs up to the border limit).
	const FSVGenerationSettings& G = FSVGameData::Get().Zones.Generation;
	const double SkirtBottom = G.RegionBaseHeightM - G.BorderCliffMaxM - G.BorderBaseVariationM - 1.0;
	for (int32 E = 0; E < 4; ++E)
	{
		const ESVEdge Edge = ESVEdge(E);
		const FVector Out = Edge == ESVEdge::South ? FVector(0, -1, 0) : Edge == ESVEdge::North ? FVector(0, 1, 0) : Edge == ESVEdge::West ? FVector(-1, 0, 0) : FVector(1, 0, 0);
		const bool bReverse = Edge == ESVEdge::North || Edge == ESVEdge::West;
		const int32 Base = Vertices.Num();
		for (int32 K = 0; K < N; ++K)
		{
			const int32 I = Edge == ESVEdge::West ? 0 : Edge == ESVEdge::East ? N - 1 : K;
			const int32 J = Edge == ESVEdge::South ? 0 : Edge == ESVEdge::North ? N - 1 : K;
			const FVector Top = Vertices[I + J * N];
			Vertices.Add(Top);
			Vertices.Add(FVector(Top.X, Top.Y, SkirtBottom * CmPerM));
			Normals.Add(Out);
			Normals.Add(Out);
			UVs.Add(FVector2D(K * L.CellM / 4.0, 0.0));
			UVs.Add(FVector2D(K * L.CellM / 4.0, 1.0));
		}
		for (int32 K = 0; K < N - 1; ++K)
		{
			const int32 T0 = Base + 2 * K;
			const int32 B0 = T0 + 1;
			const int32 T1 = T0 + 2;
			const int32 B1 = T0 + 3;
			if (bReverse)
			{
				GroundTris.Append({ T0, B0, T1, T1, B0, B1 });
			}
			else
			{
				GroundTris.Append({ T0, T1, B0, T1, B1, B0 });
			}
		}
	}
	Terrain->CreateMeshSection_LinearColor(0, Vertices, GroundTris, Normals, UVs, {}, {}, true);
	Terrain->SetMaterial(0, MaterialFor(GroundVisual(L)));

	if (L.bHasWater && GetNetMode() != NM_DedicatedServer)
	{
		Water->SetStaticMesh(MeshFor(TEXT("water")));
		Water->SetMaterial(0, MaterialFor(TEXT("water")));
		Water->SetRelativeLocation(FVector(L.SizeM * 0.5, L.SizeM * 0.5, L.WaterLevelM) * CmPerM);
		Water->SetRelativeScale3D(FVector(L.SizeM, L.SizeM, 1.0));
		Water->SetVisibility(true);
	}
}

void ASVZoneActor::BuildRubbleVisuals(const FSVZoneLayout& L, bool bAllowAnimation)
{
	// Visible pieces animate only for a nearby player who can see the building; otherwise they appear at rest.
	const double Since = ServerTimeNow() - PublicState.BuiltAtServerTime;
	FVector Focus = FVector::ZeroVector;
	for (const FSVRubblePiece& Piece : L.Rubble)
	{
		Focus += Piece.StartCenter;
	}
	Focus = GetActorLocation() + Focus / L.Rubble.Num() * CmPerM;
	const bool bAlreadyShown = FinalShownGeneration == L.Generation;
	bRubbleAnimating = bAllowAnimation && !bAlreadyShown && Since < L.CollapseDurationS() && IsCollapseWatched(Focus);

	TMap<FName, int32> VisualIndex;
	for (const FSVRubblePiece& Piece : L.Rubble)
	{
		int32* Index = VisualIndex.Find(Piece.Visual);
		if (!Index)
		{
			Index = &VisualIndex.Add(Piece.Visual, RubbleVisuals.Add(NewInstances(Piece.Visual, false, true, TEXT("Rubble_"))));
		}
		const FTransform Pose = bRubbleAnimating ? Piece.PoseAt(Since) : Piece.FinalPose();
		const int32 Instance = RubbleVisuals[*Index]->AddInstance(ToWorldUnits(Pose), false);
		RubbleSlots.Add(TPair<int32, int32>(*Index, Instance));
	}
	bRubbleFinal = !bRubbleAnimating;
	if (bRubbleFinal)
	{
		FinalShownGeneration = L.Generation;
	}
}

void ASVZoneActor::BeginBuild(TSharedPtr<const FSVZoneLayout> InLayout, bool bAllowAnimation)
{
	check(InLayout.IsValid());
	RetireContent(false);
	bBuildQueued = true;
	BuildStepMs = 0.0;
	LongestStepMs = 0.0;
	const bool bDedicated = GetNetMode() == NM_DedicatedServer;
	const int32 Chunk = FMath::Max(1, FSVGameData::Get().Zones.Generation.SwapStepInstances);

	Steps.Add({ TEXT("ground"), [this, InLayout]() { BuildGround(*InLayout, false); } });
	Steps.Add({ TEXT("roads"), [this, InLayout]() { BuildGround(*InLayout, true); } });

	// Standing building cells and props, batched per look; large batches are added a chunk per step.
	TMap<FString, TArray<FTransform>> Batches;
	TMap<FString, TPair<FName, bool>> BatchInfo;
	TArray<FString> BatchOrder;
	auto AddShape = [&](FName Visual, bool bBlocking, const FTransform& Metres)
	{
		const FString Key = Visual.ToString() + (bBlocking ? TEXT("|B") : TEXT("|N"));
		if (!Batches.Contains(Key))
		{
			BatchOrder.Add(Key);
		}
		Batches.FindOrAdd(Key).Add(ToWorldUnits(Metres));
		BatchInfo.Add(Key, TPair<FName, bool>(Visual, bBlocking));
	};
	for (const FSVBuilding& Building : InLayout->Buildings)
	{
		const FName Visual(*FString::Printf(TEXT("building_%s"), *Building.Material.ToString()));
		for (const FSVBuildingCell& Cell : Building.Cells)
		{
			if (Cell.bStanding)
			{
				AddShape(Visual, true, FTransform(FRotator::ZeroRotator, Cell.Center, InLayout->BuildingCellHalf * 2.0));
			}
		}
	}
	for (const FSVBox& Box : InLayout->Props)
	{
		if (Box.bBlocking || !bDedicated)
		{
			AddShape(Box.Visual, Box.bBlocking, Box.ToTransform());
		}
	}
	auto AddChunkSteps = [this, Chunk](TSharedRef<TArray<FTransform>> All, TFunction<UInstancedStaticMeshComponent*()> Target)
	{
		for (int32 First = 0; First < All->Num(); First += Chunk)
		{
			Steps.Add({ TEXT("shapes"), [All, Target, First, Chunk]()
			{
				const int32 Count = FMath::Min(Chunk, All->Num() - First);
				TArray<FTransform> Part(All->GetData() + First, Count);
				Target()->AddInstances(Part, false, false, false);
			} });
		}
	};
	for (const FString& Key : BatchOrder)
	{
		const TPair<FName, bool> Info = BatchInfo[Key];
		TSharedRef<TArray<FTransform>> All = MakeShared<TArray<FTransform>>(MoveTemp(Batches[Key]));
		// The component is made by the first chunk's step and found again by the later ones.
		TSharedRef<TWeakObjectPtr<UInstancedStaticMeshComponent>> Made = MakeShared<TWeakObjectPtr<UInstancedStaticMeshComponent>>();
		AddChunkSteps(All, [this, Info, Made, bDedicated]()
		{
			if (!Made->IsValid())
			{
				UInstancedStaticMeshComponent* Ism = NewInstances(Info.Key, Info.Value, !bDedicated, TEXT("Shapes_"));
				ContentInstances.Add(Ism);
				*Made = Ism;
			}
			return Made->Get();
		});
	}

	// Rubble: collision at the final resting places, for everyone, before the zone counts as built (GAME_SPEC 4.4).
	if (!InLayout->Rubble.IsEmpty())
	{
		TSharedRef<TArray<FTransform>> Final = MakeShared<TArray<FTransform>>();
		for (const FSVRubblePiece& Piece : InLayout->Rubble)
		{
			Final->Add(ToWorldUnits(Piece.FinalPose()));
		}
		AddChunkSteps(Final, [this]()
		{
			if (!RubbleBlockers)
			{
				RubbleBlockers = NewInstances(TEXT("rubble_blocker"), true, false, TEXT("RubbleBlock_"));
			}
			return RubbleBlockers.Get();
		});
		if (!bDedicated)
		{
			Steps.Add({ TEXT("rubble"), [this, InLayout, bAllowAnimation]() { BuildRubbleVisuals(*InLayout, bAllowAnimation); } });
		}
	}
}

void ASVZoneActor::RunOneStep()
{
	const double Start = FPlatformTime::Seconds();
	FStep Step = MoveTemp(Steps[NextStep]);
	++NextStep;
	Step.Run();
	const double Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
	BuildStepMs += Ms;
	LongestStepMs = FMath::Max(LongestStepMs, Ms);
	if (USVZoneManagerSubsystem* Zones = GetWorld() ? GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr)
	{
		Zones->MarkSwapFrame(Ms);
	}
	if (Ms > FSVGameData::Get().Zones.Generation.SwapFrameBudgetMs * 2.0)
	{
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVSlowStep zone %s step '%s' took %.1f ms"), *PublicState.Coord.ToString(), Step.Name, Ms);
	}
	if (NextStep >= Steps.Num())
	{
		Steps.Reset();
		NextStep = 0;
		if (bBuildQueued)
		{
			OnBuildStepsDone();
		}
	}
}

void ASVZoneActor::RunSteps()
{
	USVZoneManagerSubsystem* Zones = GetWorld() ? GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
	while (NextStep < Steps.Num() && (!Zones || Zones->CanDoSwapWork()))
	{
		RunOneStep();
	}
}

void ASVZoneActor::FinishBuildNow()
{
	while (NextStep < Steps.Num())
	{
		RunOneStep();
	}
}

void ASVZoneActor::OnBuildStepsDone()
{
	bBuildQueued = false;
	bContentReady = true;
	LastBuildMs = BuildStepMs;
	LastLongestStepMs = LongestStepMs;
	SetVoidVisible(!SolarVoid::ZoneClock::IsActive(PublicState.State));
	if (!HasAuthority() && Layout.IsValid())
	{
		const bool bMatch = int64(Layout->VisualHash) == PublicState.LayoutHash;
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone client built %s gen %d: hash %016llx server %016llx %s (generate %.1f ms, build %.1f ms, longest step %.1f ms)"),
			*PublicState.Coord.ToString(), PublicState.Generation, Layout->VisualHash, uint64(PublicState.LayoutHash),
			bMatch ? TEXT("MATCH") : TEXT("MISMATCH"), Layout->GenerationMs, LastBuildMs, LastLongestStepMs);
	}
	if (USVZoneManagerSubsystem* Zones = GetWorld() ? GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr)
	{
		Zones->OnZoneContentBuilt(*this);
	}
}

bool ASVZoneActor::IsCollapseWatched(const FVector& FocusWorld) const
{
	const UWorld* World = GetWorld();
	APlayerController* Pc = World ? World->GetFirstPlayerController() : nullptr;
	if (!Pc || !Pc->IsLocalController())
	{
		return false;
	}
	FVector ViewLocation;
	FRotator ViewRotation;
	Pc->GetPlayerViewPoint(ViewLocation, ViewRotation);
	if (FVector::Dist(ViewLocation, FocusWorld) > FSVGameData::Get().Zones.Generation.CollapseViewDistanceM * CmPerM)
	{
		return false;
	}
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVCollapseSight), false, Pc->GetPawn());
	if (!World->LineTraceSingleByChannel(Hit, ViewLocation, FocusWorld, ECC_Visibility, Params))
	{
		return true;
	}
	// Hitting the collapsing building itself still counts as seeing it.
	return Hit.GetActor() == this && FVector::Dist(Hit.ImpactPoint, FocusWorld) < FSVGameData::Get().Zones.Generation.RubbleScatterM * 4.0 * CmPerM;
}

void ASVZoneActor::UpdateRubble(double SecondsSinceBuilt)
{
	if (!Layout.IsValid() || RubbleSlots.Num() != Layout->Rubble.Num())
	{
		bRubbleAnimating = false;
		return;
	}
	const bool bDone = SecondsSinceBuilt >= Layout->CollapseDurationS();
	for (int32 K = 0; K < Layout->Rubble.Num(); ++K)
	{
		const FSVRubblePiece& Piece = Layout->Rubble[K];
		const FTransform Pose = bDone ? Piece.FinalPose() : Piece.PoseAt(SecondsSinceBuilt);
		RubbleVisuals[RubbleSlots[K].Key]->UpdateInstanceTransform(RubbleSlots[K].Value, ToWorldUnits(Pose), false, false, true);
	}
	for (UInstancedStaticMeshComponent* Ism : RubbleVisuals)
	{
		Ism->MarkRenderStateDirty();
	}
	if (bDone)
	{
		bRubbleAnimating = false;
		bRubbleFinal = true;
		FinalShownGeneration = Layout->Generation;
	}
}

void ASVZoneActor::PlayCollapseForTest(double StepSeconds)
{
	if (!Layout.IsValid() || RubbleSlots.IsEmpty() || StepSeconds <= 0.0)
	{
		return;
	}
	bRubbleAnimating = true;
	bRubbleFinal = false;
	for (double T = 0.0; bRubbleAnimating; T += StepSeconds)
	{
		UpdateRubble(T);
	}
}

TArray<FTransform> ASVZoneActor::GetRubbleVisualTransforms() const
{
	TArray<FTransform> Out;
	for (const TPair<int32, int32>& Slot : RubbleSlots)
	{
		FTransform T;
		RubbleVisuals[Slot.Key]->GetInstanceTransform(Slot.Value, T, true);
		Out.Add(T);
	}
	return Out;
}

TArray<FTransform> ASVZoneActor::GetRubbleBlockerTransforms() const
{
	TArray<FTransform> Out;
	if (RubbleBlockers)
	{
		for (int32 K = 0; K < RubbleBlockers->GetInstanceCount(); ++K)
		{
			FTransform T;
			RubbleBlockers->GetInstanceTransform(K, T, true);
			Out.Add(T);
		}
	}
	return Out;
}

void ASVZoneActor::UpdateLabel()
{
	const bool bShow = AreLabelsEnabled() && GetNetMode() != NM_DedicatedServer;
	if (Label->IsVisible() != bShow)
	{
		Label->SetVisibility(bShow);
	}
	if (!bShow)
	{
		return;
	}
	FString Text = FString::Printf(TEXT("%s %s\n%s gen %d"), *PublicState.Coord.ToString(), *PublicState.ProfileType.ToString(),
		SolarVoid::ZoneClock::StateName(PublicState.State), PublicState.Generation);
	if (PublicState.DeadZone != EDeadZone::None)
	{
		Text += PublicState.DeadZone == EDeadZone::Grey ? TEXT(" GREY") : TEXT(" BLACK");
	}
	Label->SetText(FText::FromString(Text));
	if (const APlayerController* Pc = GetWorld()->GetFirstPlayerController())
	{
		FVector ViewLocation;
		FRotator ViewRotation;
		Pc->GetPlayerViewPoint(ViewLocation, ViewRotation);
		const FVector ToView = ViewLocation - Label->GetComponentLocation();
		Label->SetWorldRotation(FRotator(0.0, ToView.Rotation().Yaw, 0.0));
	}
}
