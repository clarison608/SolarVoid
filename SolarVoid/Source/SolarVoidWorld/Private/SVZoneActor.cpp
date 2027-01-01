#include "SVZoneActor.h"

#include "SVCueSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Hash/CityHash.h"
#include "UObject/UObjectHash.h"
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

	// The ground players stand on is Static: the engine counts a Movable floor as a moving base and then sends a character's
	// place relative to it, which put other players' bodies 10-20 m off on clients (the M4/M5 "chasing a ghost" desync).
	// A zone actor never moves after it is spawned. Water and the void box are placed after spawning, so they stay Movable.
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	SetRootComponent(Root);


	Water = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Water"));
	Water->SetMobility(EComponentMobility::Movable);
	Water->SetupAttachment(Root);
	Water->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Water->SetVisibility(false);

	VoidBox = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VoidBox"));
	VoidBox->SetMobility(EComponentMobility::Movable);
	VoidBox->SetupAttachment(Root);
	VoidBox->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	VoidBox->SetCastShadow(false);

	Label = CreateDefaultSubobject<UTextRenderComponent>(TEXT("Label"));
	Label->SetMobility(EComponentMobility::Movable);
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
	DOREPLIFETIME(ASVZoneActor, BrokenCells);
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
	// M6.7: checked on the layout, which every machine makes for every zone; shapes are built only near players.
	return Layout.IsValid() && BuiltKey == KeyOf(PublicState) && int64(Layout->VisualHash) == PublicState.LayoutHash;
}

void ASVZoneActor::ServerApplyLayout(TSharedPtr<const FSVZoneLayout> InLayout, const FSVZonePublicState& NewState)
{
	check(HasAuthority());
	PublicState = NewState;
	PublicState.LayoutHash = int64(InLayout->VisualHash);
	BrokenCells.Generation = NewState.Generation;
	BrokenCells.Cells.Reset();
	Layout = InLayout;
	BuiltKey = KeyOf(PublicState);
	if (bContentWanted)
	{
		BeginBuild(InLayout, true);
	}
	else if (HasOrBuildsContent() || !GroundTiles.IsEmpty())
	{
		RetireContent(true);
	}
	ForceNetUpdate();
}

void ASVZoneActor::SetContentWanted(bool bWanted)
{
	if (bContentWanted == bWanted)
	{
		return;
	}
	bContentWanted = bWanted;
	if (!bWanted)
	{
		// The layout stays; the shapes go a step at a time.
		if (HasOrBuildsContent() || !GroundTiles.IsEmpty() || !ContentInstances.IsEmpty())
		{
			RetireContent(true);
		}
		if (SolarVoid::ZoneClock::IsActive(PublicState.State))
		{
			SetVoidVisible(false);
		}
		return;
	}
	if (Layout.IsValid() && SolarVoid::ZoneClock::IsActive(PublicState.State) && BuiltKey == KeyOf(PublicState) && !HasOrBuildsContent())
	{
		BeginBuild(Layout, true);
	}
	RefreshFromState();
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
	// A zone nobody is near shows nothing (no Void box: that means a dead or rebuilding zone).
	SetVoidVisible(bContentWanted && !bContentReady);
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
			// Every client checks every zone's layout against the server's hash; shapes are built only near the player (M6.7).
			const bool bMatch = int64(Layout->VisualHash) == PublicState.LayoutHash;
			UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone client built %s gen %d: hash %016llx server %016llx %s (generate %.1f ms)"),
				*PublicState.Coord.ToString(), PublicState.Generation, Layout->VisualHash, uint64(PublicState.LayoutHash),
				bMatch ? TEXT("MATCH") : TEXT("MISMATCH"), Layout->GenerationMs);
			if (bContentWanted)
			{
				BeginBuild(Result, true);
			}
			else
			{
				RefreshFromState();
			}
		}
		else
		{
			RefreshFromState();
		}
	}

	if (NextStep < Steps.Num() && !bStepsDrivenByManager)
	{
		RunSteps();
	}
	if (bRubbleAnimating && Layout.IsValid())
	{
		UpdateRubble(ServerTimeNow() - PublicState.BuiltAtServerTime);
	}
	if (!Debris.IsEmpty())
	{
		TickDebris(DeltaSeconds);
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
	// Shapes a character can stand on get the same name on every machine and are net addressable, so a player's movement base
	// can be sent (M6.7: runtime parts with made-up names logged "NOT Supported" and confused moves on them).
	const FName Stable(*(Prefix + VisualId.ToString()));
	const FName Name = bCollision && !StaticFindObjectFast(UInstancedStaticMeshComponent::StaticClass(), this, Stable) ? Stable
		: MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), Stable);
	UInstancedStaticMeshComponent* Ism = NewObject<UInstancedStaticMeshComponent>(this, Name);
	if (bCollision && Name == Stable)
	{
		Ism->SetNetAddressable();
	}
	Ism->SetMobility(EComponentMobility::Static); // a floor for characters, not a moving base (see the constructor)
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
	for (UInstancedStaticMeshComponent* Ism : Retired)
	{
		if (!Ism->GetName().StartsWith(TEXT("Retired")))
		{
			Ism->Rename(*MakeUniqueObjectName(this, Ism->GetClass(), TEXT("Retired")).ToString(), this, REN_DontCreateRedirectors | REN_NonTransactional | REN_DoNotDirty);
		}
	}
	ContentInstances.Reset();
	RubbleVisuals.Reset();
	RubbleBlockers = nullptr;
	RubbleSlots.Reset();
	bRubbleAnimating = false;
	bRubbleFinal = false;

	// The ground goes too: a new build makes new tiles (M6.7). Retired parts give up their stable names at once.
	auto FreeName = [this](UActorComponent* Part)
	{
		Part->Rename(*MakeUniqueObjectName(this, Part->GetClass(), TEXT("Retired")).ToString(), this, REN_DontCreateRedirectors | REN_NonTransactional | REN_DoNotDirty);
	};
	for (UProceduralMeshComponent* Tile : GroundTiles)
	{
		if (Tile)
		{
			FreeName(Tile);
			RetiredGround.Add(Tile);
		}
	}
	GroundTiles.Reset();
	(void)bClearGround;
	for (int32 K = 0; K < RetiredGround.Num(); ++K)
	{
		Steps.Add({ TEXT("remove ground"), [this]()
		{
			if (!RetiredGround.IsEmpty())
			{
				if (UProceduralMeshComponent* Tile = RetiredGround.Pop())
				{
					Tile->DestroyComponent();
				}
			}
		} });
	}

	// One component per step: destroying collision bodies is the expensive part, and most of it lands in the next physics
	// tick (colliding components hold at most max_bodies_per_component, see BeginBuild).
	for (UInstancedStaticMeshComponent* Ism : Retired)
	{
		TWeakObjectPtr<UInstancedStaticMeshComponent> Weak(Ism);
		Steps.Add({ TEXT("remove shapes"), [this, Weak]()
		{
			if (UInstancedStaticMeshComponent* Part = Weak.Get())
			{
				NoteBodies(Part->GetCollisionEnabled() != ECollisionEnabled::NoCollision ? Part->GetInstanceCount() : 0);
				Retired.Remove(Part);
				Part->DestroyComponent();
			}
		} });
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

void ASVZoneActor::BuildGroundTile(const FSVZoneLayout& L, int32 TileX, int32 TileY, int32 TileCells)
{
	const int32 N = L.N;
	const int32 I0 = TileX * TileCells;
	const int32 J0 = TileY * TileCells;
	const int32 I1 = FMath::Min(I0 + TileCells, N - 1);
	const int32 J1 = FMath::Min(J0 + TileCells, N - 1);
	const int32 W = I1 - I0 + 1;
	auto Local = [I0, J0, W](int32 I, int32 J) { return (I - I0) + (J - J0) * W; };

	// Tiles share their edge vertices and take normals from the whole zone's heights, so the seams do not show.
	TArray<FVector> Vertices;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	Vertices.Reserve(W * (J1 - J0 + 1) + 8 * W);
	for (int32 J = J0; J <= J1; ++J)
	{
		for (int32 I = I0; I <= I1; ++I)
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
	for (int32 J = J0; J < J1; ++J)
	{
		for (int32 I = I0; I < I1; ++I)
		{
			const int32 GA = I + J * N;
			const bool bRoad = L.Road.Num() == N * N && L.Road[GA] && L.Road[GA + 1] && L.Road[GA + N] && L.Road[GA + N + 1];
			const int32 A = Local(I, J);
			const int32 B = A + 1;
			const int32 C = A + W;
			const int32 D = C + 1;
			(bRoad ? RoadTris : GroundTris).Append({ A, C, B, B, C, D });
		}
	}

	// Skirts close the gap where neighbouring zones meet at different heights (cliffs up to the border limit). The visible skirt
	// does not collide; a hidden copy does, starting a little below the edge, so a walker crossing at a level crossing never
	// touches it (M6.7: the top edge at ground level stopped players on the border) while a cliff still blocks.
	const FSVGenerationSettings& G = FSVGameData::Get().Zones.Generation;
	const double SkirtBottom = G.RegionBaseHeightM - G.BorderCliffMaxM - G.BorderBaseVariationM - 1.0;
	const double CollisionDropCm = (G.CrossingHeightToleranceM + 0.1) * CmPerM;
	TArray<FVector> SkirtVerts;
	TArray<FVector> SkirtNormals;
	TArray<FVector2D> SkirtUVs;
	TArray<int32> SkirtTris;
	TArray<FVector> WallVerts;
	for (int32 E = 0; E < 4; ++E)
	{
		const ESVEdge Edge = ESVEdge(E);
		const bool bOnEdge = Edge == ESVEdge::South ? J0 == 0 : Edge == ESVEdge::North ? J1 == N - 1 : Edge == ESVEdge::West ? I0 == 0 : I1 == N - 1;
		if (!bOnEdge)
		{
			continue;
		}
		const FVector Out = Edge == ESVEdge::South ? FVector(0, -1, 0) : Edge == ESVEdge::North ? FVector(0, 1, 0) : Edge == ESVEdge::West ? FVector(-1, 0, 0) : FVector(1, 0, 0);
		const bool bReverse = Edge == ESVEdge::North || Edge == ESVEdge::West;
		const bool bAlongX = Edge == ESVEdge::South || Edge == ESVEdge::North;
		const int32 K0 = bAlongX ? I0 : J0;
		const int32 K1 = bAlongX ? I1 : J1;
		const int32 Base = SkirtVerts.Num();
		for (int32 K = K0; K <= K1; ++K)
		{
			const int32 I = Edge == ESVEdge::West ? 0 : Edge == ESVEdge::East ? N - 1 : K;
			const int32 J = Edge == ESVEdge::South ? 0 : Edge == ESVEdge::North ? N - 1 : K;
			const FVector Top = Vertices[Local(I, J)];
			const FVector Bottom(Top.X, Top.Y, SkirtBottom * CmPerM);
			SkirtVerts.Add(Top);
			SkirtVerts.Add(Bottom);
			WallVerts.Add(FVector(Top.X, Top.Y, FMath::Max(Top.Z - CollisionDropCm, Bottom.Z + 1.0)));
			WallVerts.Add(Bottom);
			SkirtNormals.Add(Out);
			SkirtNormals.Add(Out);
			SkirtUVs.Add(FVector2D(K * L.CellM / 4.0, 0.0));
			SkirtUVs.Add(FVector2D(K * L.CellM / 4.0, 1.0));
		}
		for (int32 K = 0; K < K1 - K0; ++K)
		{
			const int32 T0 = Base + 2 * K;
			const int32 B0 = T0 + 1;
			const int32 T1 = T0 + 2;
			const int32 B1 = T0 + 3;
			if (bReverse)
			{
				SkirtTris.Append({ T0, B0, T1, T1, B0, B1 });
			}
			else
			{
				SkirtTris.Append({ T0, T1, B0, T1, B1, B0 });
			}
		}
	}

	// Same name on every machine, net addressable: the ground is every player's movement base.
	const FName Stable(*FString::Printf(TEXT("Ground_%d_%d"), TileX, TileY));
	const bool bFree = !StaticFindObjectFast(UProceduralMeshComponent::StaticClass(), this, Stable);
	UProceduralMeshComponent* Tile = NewObject<UProceduralMeshComponent>(this, bFree ? Stable : MakeUniqueObjectName(this, UProceduralMeshComponent::StaticClass(), Stable));
	if (bFree)
	{
		Tile->SetNetAddressable();
	}
	Tile->SetMobility(EComponentMobility::Static); // a floor, not a moving base (see the constructor)
	Tile->SetupAttachment(Root);
	// Cooked on a worker thread in play; cooked at once when a build must finish now (a player arrived in an unbuilt zone).
	Tile->bUseAsyncCooking = !bCookGroundNow;
	Tile->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	Tile->RegisterComponent();
	Tile->CreateMeshSection_LinearColor(0, Vertices, GroundTris, Normals, UVs, {}, {}, true);
	Tile->SetMaterial(0, MaterialFor(GroundVisual(L)));
	if (!RoadTris.IsEmpty())
	{
		Tile->CreateMeshSection_LinearColor(1, Vertices, RoadTris, Normals, UVs, {}, {}, true);
		Tile->SetMaterial(1, MaterialFor(TEXT("road")));
	}
	if (!SkirtTris.IsEmpty())
	{
		Tile->CreateMeshSection_LinearColor(2, SkirtVerts, SkirtTris, SkirtNormals, SkirtUVs, {}, {}, false);
		Tile->SetMaterial(2, MaterialFor(GroundVisual(L)));
		Tile->CreateMeshSection_LinearColor(3, WallVerts, SkirtTris, SkirtNormals, SkirtUVs, {}, {}, true);
		Tile->SetMeshSectionVisible(3, false);
	}
	GroundTiles.Add(Tile);
}

void ASVZoneActor::BuildWater(const FSVZoneLayout& L)
{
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
	if (bRubbleAnimating)
	{
		OnCollapseAnimationStarts(L);
	}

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
	PendingCellSlots.Reset();
	PendingBatchMade.Reset();
	CellSlots.Reset();
	SlotCells.Reset();
	AppliedBroken.Reset();
	bBuildQueued = true;
	BuildStepMs = 0.0;
	LongestStepMs = 0.0;
	const bool bDedicated = GetNetMode() == NM_DedicatedServer;
	const int32 Chunk = FMath::Max(1, FSVGameData::Get().Zones.Generation.SwapStepInstances);

	// The ground a tile per step (M6.7: a 1,000 m zone's ground in one piece took 100-160 ms, over the hitch budget).
	const int32 TileCells = FMath::Max(8, FSVGameData::Get().Zones.Generation.GroundTileCells);
	const int32 Tiles = FMath::Max(1, FMath::DivideAndRoundUp(InLayout->N - 1, TileCells));
	for (int32 TY = 0; TY < Tiles; ++TY)
	{
		for (int32 TX = 0; TX < Tiles; ++TX)
		{
			Steps.Add({ TEXT("ground"), [this, InLayout, TX, TY, TileCells]() { BuildGroundTile(*InLayout, TX, TY, TileCells); } });
		}
	}
	Steps.Add({ TEXT("water"), [this, InLayout]() { BuildWater(*InLayout); } });

	// Standing building cells and props, batched per look; large batches are added a chunk per step.
	TMap<FString, TArray<FTransform>> Batches;
	TMap<FString, TPair<FName, bool>> BatchInfo;
	TArray<FString> BatchOrder;
	// Colliding looks are split into parts of at most max_bodies_per_component (part 0, 1, ...: the same on every machine).
	const int32 MaxBodies = FMath::Max(1, FSVGameData::Get().Zones.Generation.MaxBodiesPerComponent);
	TMap<FString, int32> BatchPart;
	TMap<FString, int32> PartOf;
	auto AddShape = [&](FName Visual, bool bBlocking, const FTransform& Metres)
	{
		const FString Base = Visual.ToString() + (bBlocking ? TEXT("|B") : TEXT("|N"));
		int32& Part = BatchPart.FindOrAdd(Base);
		FString Key = Part == 0 ? Base : FString::Printf(TEXT("%s|%d"), *Base, Part);
		if (bBlocking && Batches.Contains(Key) && Batches[Key].Num() >= MaxBodies)
		{
			++Part;
			Key = FString::Printf(TEXT("%s|%d"), *Base, Part);
		}
		if (!Batches.Contains(Key))
		{
			BatchOrder.Add(Key);
			PartOf.Add(Key, Part);
		}
		BatchInfo.Add(Key, TPair<FName, bool>(Visual, bBlocking));
		return TPair<FString, int32>(Key, Batches.FindOrAdd(Key).Add(ToWorldUnits(Metres)));
	};
	for (int32 B = 0; B < InLayout->Buildings.Num(); ++B)
	{
		const FSVBuilding& Building = InLayout->Buildings[B];
		const FName Visual(*FString::Printf(TEXT("building_%s"), *Building.Material.ToString()));
		for (int32 C = 0; C < Building.Cells.Num(); ++C)
		{
			const FSVBuildingCell& Cell = Building.Cells[C];
			if (Cell.bStanding)
			{
				// Remember where each cell's shape goes, so a broken cell can be taken away alone (GAME_SPEC 9.2).
				PendingCellSlots.Add(PackCell(B, C), AddShape(Visual, true, FTransform(FRotator::ZeroRotator, Cell.Center, InLayout->BuildingCellHalf * 2.0)));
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
			Steps.Add({ TEXT("shapes"), [this, All, Target, First, Chunk]()
			{
				const int32 Count = FMath::Min(Chunk, All->Num() - First);
				TArray<FTransform> Part(All->GetData() + First, Count);
				UInstancedStaticMeshComponent* Ism = Target();
				Ism->AddInstances(Part, false, false, false);
				NoteBodies(Ism->GetCollisionEnabled() != ECollisionEnabled::NoCollision ? Count : 0);
			} });
		}
	};
	for (const FString& Key : BatchOrder)
	{
		const TPair<FName, bool> Info = BatchInfo[Key];
		TSharedRef<TArray<FTransform>> All = MakeShared<TArray<FTransform>>(MoveTemp(Batches[Key]));
		// The component is made by the first chunk's step and found again by the later ones.
		TSharedRef<TWeakObjectPtr<UInstancedStaticMeshComponent>> Made = MakeShared<TWeakObjectPtr<UInstancedStaticMeshComponent>>();
		PendingBatchMade.Add(Key, Made);
		const int32 Part = PartOf.FindRef(Key);
		const FString Prefix = Part == 0 ? FString(TEXT("Shapes_")) : FString::Printf(TEXT("Shapes%d_"), Part);
		AddChunkSteps(All, [this, Info, Made, bDedicated, Prefix]()
		{
			if (!Made->IsValid())
			{
				UInstancedStaticMeshComponent* Ism = NewInstances(Info.Key, Info.Value, !bDedicated, Prefix);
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
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVSlowStep zone %s step '%s' took %.1f ms%s"), *PublicState.Coord.ToString(), Step.Name, Ms, bCookGroundNow ? TEXT(" (urgent build)") : TEXT(""));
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

void ASVZoneActor::NoteBodies(int32 Count) const
{
	if (Count > 0 && !bCookGroundNow)
	{
		if (USVZoneManagerSubsystem* Zones = GetWorld() ? GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr)
		{
			Zones->NoteBodies(Count);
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
	bCookGroundNow = true;
	while (NextStep < Steps.Num())
	{
		RunOneStep();
	}
	bCookGroundNow = false;
}

void ASVZoneActor::OnBuildStepsDone()
{
	bBuildQueued = false;
	bContentReady = true;
	LastBuildMs = BuildStepMs;
	for (const TPair<int32, TPair<FString, int32>>& Slot : PendingCellSlots)
	{
		if (const TSharedRef<TWeakObjectPtr<UInstancedStaticMeshComponent>>* Made = PendingBatchMade.Find(Slot.Value.Key))
		{
			CellSlots.Add(Slot.Key, TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>, int32>((*Made).Get(), Slot.Value.Value));
			SlotCells.Add(TPair<const UPrimitiveComponent*, int32>((*Made).Get().Get(), Slot.Value.Value), Slot.Key);
		}
	}
	PendingCellSlots.Reset();
	PendingBatchMade.Reset();
	ApplyBrokenCells(false); // cells broken before this machine built the zone just are not there
	LastLongestStepMs = LongestStepMs;
	SetVoidVisible(!SolarVoid::ZoneClock::IsActive(PublicState.State));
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

void ASVZoneActor::OnCollapseAnimationStarts(const FSVZoneLayout& L)
{
	// GAME_SPEC 4.3: a watched collapse has sound and dust (M6.8), played by each watching client for itself.
	FVector Focus = FVector::ZeroVector;
	for (const FSVRubblePiece& Piece : L.Rubble)
	{
		Focus += Piece.StartCenter;
	}
	Focus = GetActorLocation() + Focus / FMath::Max(1, L.Rubble.Num()) * CmPerM;
	if (USVCueSubsystem* Cues = GetWorld()->GetSubsystem<USVCueSubsystem>())
	{
		Cues->Play(SolarVoid::Cues::ZoneCollapse, Focus);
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
	OnCollapseAnimationStarts(*Layout);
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

// ---------------------------------------------------------------------------------------------------------------------
// Destruction of generated buildings (GAME_SPEC 9.2): the server decides, the broken list replicates, debris is cosmetic.

namespace
{
	/** Where a broken cell's instance goes: far below the world and tiny, so it neither draws nor blocks. */
	const FTransform ParkedTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, -1.0e7), FVector(0.001));
	constexpr double ParkedBelowZ = -1.0e6;
}

TFunction<void(ASVZoneActor&, int32, const FSVHit&)> ASVZoneActor::OnCellHit;

int32 ASVZoneActor::CellAt(const UPrimitiveComponent* Component, int32 Item) const
{
	const int32* Packed = Component ? SlotCells.Find(TPair<const UPrimitiveComponent*, int32>(Component, Item)) : nullptr;
	return Packed && !AppliedBroken.Contains(*Packed) ? *Packed : INDEX_NONE;
}

void ASVZoneActor::SVApplyHit(const FSVHit& Hit)
{
	const int32 Packed = CellAt(Hit.Component.Get(), Hit.Item);
	if (HasAuthority() && Packed != INDEX_NONE && OnCellHit && !bGhost)
	{
		OnCellHit(*this, Packed, Hit);
	}
}

void ASVZoneActor::ServerBreakCells(const TArray<int32>& Packed)
{
	check(HasAuthority());
	BrokenCells.Generation = PublicState.Generation;
	bool bAny = false;
	for (const int32 P : Packed)
	{
		if (!BrokenCells.Cells.Contains(P))
		{
			BrokenCells.Cells.Add(P);
			bAny = true;
		}
	}
	if (bAny)
	{
		ApplyBrokenCells(GetNetMode() != NM_DedicatedServer);
		ForceNetUpdate();
	}
}

void ASVZoneActor::ServerRestoreBrokenCells(int32 Generation, const TArray<int32>& Packed)
{
	check(HasAuthority());
	if (Generation != PublicState.Generation)
	{
		return;
	}
	BrokenCells.Generation = Generation;
	BrokenCells.Cells = Packed;
	ApplyBrokenCells(false);
	ForceNetUpdate();
}

void ASVZoneActor::OnRep_BrokenCells()
{
	ApplyBrokenCells(true);
}

void ASVZoneActor::ApplyBrokenCells(bool bDebris)
{
	if (!bContentReady || !Layout.IsValid() || BrokenCells.Generation != PublicState.Generation || BrokenCells.Generation != Layout->Generation)
	{
		return; // applied when this generation's build finishes
	}
	for (const int32 Packed : BrokenCells.Cells)
	{
		if (AppliedBroken.Contains(Packed))
		{
			continue;
		}
		AppliedBroken.Add(Packed);
		const TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>, int32>* Slot = CellSlots.Find(Packed);
		UInstancedStaticMeshComponent* Ism = Slot ? Slot->Key.Get() : nullptr;
		if (!Ism || !Ism->IsValidInstance(Slot->Value))
		{
			continue;
		}
		FTransform Was;
		Ism->GetInstanceTransform(Slot->Value, Was, true);
		Ism->UpdateInstanceTransform(Slot->Value, ParkedTransform, false, true, true);
		if (bDebris)
		{
			int32 B = 0;
			int32 C = 0;
			UnpackCell(Packed, B, C);
			if (Layout->Buildings.IsValidIndex(B))
			{
				const FName Visual(*FString::Printf(TEXT("building_%s"), *Layout->Buildings[B].Material.ToString()));
				SpawnDebris(Visual, FBox(FVector(-50.0), FVector(50.0)).TransformBy(Was));
			}
		}
	}
}

void ASVZoneActor::SpawnDebris(FName Visual, const FBox& WorldBox)
{
	if (GetNetMode() == NM_DedicatedServer || !WorldBox.IsValid)
	{
		return;
	}
	if (USVCueSubsystem* Cues = GetWorld()->GetSubsystem<USVCueSubsystem>())
	{
		Cues->Play(SolarVoid::Cues::BuildingBreak, WorldBox.GetCenter()); // M6.8: sound and dust (min_gap_s keeps a collapse to a few)
	}
	const FSVBuildingData& B = FSVGameData::Get().Building;
	const int32 Chunks = FMath::Max(1, B.DebrisChunksPerCell);
	const FVector Size = WorldBox.GetSize();
	const FVector ChunkScale = Size / 100.0 * (0.8 / FMath::Pow(double(Chunks), 1.0 / 3.0));
	// Cosmetic only, so a local random stream is fine; the cap keeps a big collapse within the client's budget.
	FRandomStream Rng(GetTypeHash(WorldBox.GetCenter()));
	for (int32 I = 0; I < Chunks; ++I)
	{
		if (B.ClientMaxDebris > 0 && Debris.Num() >= B.ClientMaxDebris)
		{
			Debris.RemoveAt(0, EAllowShrinking::No); // oldest chunk makes room
		}
		FDebrisChunk D;
		D.Location = FVector(Rng.FRandRange(WorldBox.Min.X, WorldBox.Max.X), Rng.FRandRange(WorldBox.Min.Y, WorldBox.Max.Y), Rng.FRandRange(WorldBox.Min.Z, WorldBox.Max.Z));
		D.Velocity = FVector(Rng.FRandRange(-250.0, 250.0), Rng.FRandRange(-250.0, 250.0), Rng.FRandRange(0.0, 150.0));
		D.Rotation = FRotator(Rng.FRandRange(-30.0, 30.0), Rng.FRandRange(0.0, 360.0), Rng.FRandRange(-30.0, 30.0));
		D.Spin = FRotator(Rng.FRandRange(-120.0, 120.0), Rng.FRandRange(-120.0, 120.0), Rng.FRandRange(-120.0, 120.0));
		D.Scale = ChunkScale;
		D.Visual = Visual;
		D.GroundZ = float(GetActorLocation().Z);
		if (Layout.IsValid())
		{
			const FVector Local = (D.Location - GetActorLocation()) / CmPerM;
			D.GroundZ = float(GetActorLocation().Z + Layout->HeightAt(Local.X, Local.Y) * CmPerM);
		}
		Debris.Add(D);
	}
}

void ASVZoneActor::TickDebris(float DeltaSeconds)
{
	const FSVGameData& Data = FSVGameData::Get();
	const double Gravity = Data.Zones.Generation.GravityMps2 * CmPerM;
	const float Life = float(Data.Building.DebrisSeconds);
	TMap<FName, TArray<FTransform>> ByVisual;
	for (int32 I = Debris.Num() - 1; I >= 0; --I)
	{
		FDebrisChunk& D = Debris[I];
		D.Age += DeltaSeconds;
		if (D.Age > Life)
		{
			Debris.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		const double Half = D.Scale.Z * 50.0;
		if (D.Location.Z - Half > D.GroundZ)
		{
			D.Velocity.Z -= Gravity * DeltaSeconds;
			D.Location += D.Velocity * DeltaSeconds;
			D.Rotation += D.Spin * DeltaSeconds;
		}
		D.Location.Z = FMath::Max(D.Location.Z, D.GroundZ + Half);
		// Sink into the ground over the last second.
		const double Sink = FMath::Clamp(D.Age - (Life - 1.0f), 0.0f, 1.0f);
		ByVisual.FindOrAdd(D.Visual).Add(FTransform(D.Rotation, D.Location - FVector(0.0, 0.0, Sink * Half * 2.0), D.Scale));
	}
	for (TPair<FName, TObjectPtr<UInstancedStaticMeshComponent>>& Pair : DebrisIsms)
	{
		if (!ByVisual.Contains(Pair.Key) && Pair.Value && Pair.Value->GetInstanceCount() > 0)
		{
			Pair.Value->ClearInstances();
		}
	}
	for (TPair<FName, TArray<FTransform>>& Pair : ByVisual)
	{
		TObjectPtr<UInstancedStaticMeshComponent>& Ism = DebrisIsms.FindOrAdd(Pair.Key);
		if (!Ism)
		{
			Ism = NewInstances(Pair.Key, false, true, TEXT("Debris_"));
		}
		if (Ism->GetInstanceCount() == Pair.Value.Num())
		{
			Ism->BatchUpdateInstancesTransforms(0, Pair.Value, true, true, false);
		}
		else
		{
			Ism->ClearInstances();
			Ism->AddInstances(Pair.Value, false, true);
		}
	}
}

uint64 ASVZoneActor::BlockingHash(int32* OutShapes) const
{
	TArray<FIntVector4> Shapes;
	auto Gather = [&Shapes](const UInstancedStaticMeshComponent* Ism)
	{
		if (!Ism || Ism->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
		{
			return;
		}
		for (int32 I = 0; I < Ism->GetInstanceCount(); ++I)
		{
			FTransform T;
			if (!Ism->GetInstanceTransform(I, T, true) || T.GetLocation().Z < ParkedBelowZ)
			{
				continue;
			}
			const FVector L = T.GetLocation();
			const FVector S = T.GetScale3D() * 100.0;
			Shapes.Add(FIntVector4(FMath::RoundToInt(L.X), FMath::RoundToInt(L.Y), FMath::RoundToInt(L.Z), FMath::RoundToInt(S.X) * 1000003 + FMath::RoundToInt(S.Y) * 1009 + FMath::RoundToInt(S.Z)));
		}
	};
	for (const TObjectPtr<UInstancedStaticMeshComponent>& Ism : ContentInstances)
	{
		Gather(Ism.Get());
	}
	Gather(RubbleBlockers.Get());
	Shapes.Sort([](const FIntVector4& A, const FIntVector4& B)
	{
		return A.X != B.X ? A.X < B.X : A.Y != B.Y ? A.Y < B.Y : A.Z != B.Z ? A.Z < B.Z : A.W < B.W;
	});
	if (OutShapes)
	{
		*OutShapes = Shapes.Num();
	}
	return Shapes.IsEmpty() ? 0 : CityHash64(reinterpret_cast<const char*>(Shapes.GetData()), Shapes.Num() * sizeof(FIntVector4));
}
