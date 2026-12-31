#include "SVStructureActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Hash/CityHash.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UnrealNetwork.h"
#include "SVBuildRules.h"
#include "SVGameData.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"

DEFINE_LOG_CATEGORY(LogSolarVoidBuild);

TFunction<void(ASVStructureActor&, int32, const FSVHit&)> ASVStructureActor::OnPieceHit;

namespace
{
	/** What a piece looks like: furniture has its own look, structure pieces their material's. */
	FName VisualOf(const FSVPieceDef& Def)
	{
		switch (Def.Kind)
		{
		case ESVPieceKind::Chest: return TEXT("chest");
		case ESVPieceKind::Bank: return TEXT("bank");
		case ESVPieceKind::ClaimMarker: return TEXT("claim_marker");
		case ESVPieceKind::Core: return TEXT("core");
		case ESVPieceKind::Workbench: return TEXT("workbench");
		case ESVPieceKind::Workshop: return TEXT("workshop");
		default: return FName(*FString::Printf(TEXT("building_%s"), *Def.Material.ToString()));
		}
	}
}

void FSVPieceRep::PostReplicatedAdd(const FSVPieceList& List)
{
	if (List.Owner) { List.Owner->MarkShapesDirty(); }
}

void FSVPieceRep::PostReplicatedChange(const FSVPieceList& List)
{
	if (List.Owner) { List.Owner->MarkShapesDirty(); }
}

void FSVPieceRep::PreReplicatedRemove(const FSVPieceList& List)
{
	if (List.Owner) { List.Owner->OnPieceRemoved(*this); }
}

ASVStructureActor::ASVStructureActor()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	// Blocking shapes must be the same for every player (GAME_SPEC M5), wherever they are.
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(10.0f);
	SetMinNetUpdateFrequency(1.0f);
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);
	Pieces.Owner = this;
}

void ASVStructureActor::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVStructureActor, Coord);
	DOREPLIFETIME(ASVStructureActor, Pieces);
	DOREPLIFETIME(ASVStructureActor, Plots);
}

void ASVStructureActor::ServerSetPiece(int32 Id, FName Piece, const FTransform& Transform, double Health01)
{
	FSVPieceRep* Rep = Pieces.Items.FindByPredicate([Id](const FSVPieceRep& P) { return P.Id == Id; });
	if (!Rep)
	{
		Rep = &Pieces.Items.AddDefaulted_GetRef();
		Rep->Id = Id;
	}
	Rep->Piece = Piece;
	Rep->Location = Transform.GetLocation();
	Rep->Yaw = uint8(FMath::RoundToInt(FRotator::ClampAxis(Transform.Rotator().Yaw) / 90.0) % 4);
	Rep->Health = uint8(FMath::Clamp(FMath::RoundToInt(Health01 * 255.0), 1, 255));
	Pieces.MarkItemDirty(*Rep);
	bShapesDirty = true;
	RebuildShapes(); // the server's own traces must see it at once
}

void ASVStructureActor::ServerSetHealth(int32 Id, double Health01)
{
	if (FSVPieceRep* Rep = Pieces.Items.FindByPredicate([Id](const FSVPieceRep& P) { return P.Id == Id; }))
	{
		const uint8 H = uint8(FMath::Clamp(FMath::RoundToInt(Health01 * 255.0), 1, 255));
		if (H != Rep->Health)
		{
			Rep->Health = H;
			Pieces.MarkItemDirty(*Rep);
		}
	}
}

void ASVStructureActor::ServerRemovePiece(int32 Id)
{
	const int32 Index = Pieces.Items.IndexOfByPredicate([Id](const FSVPieceRep& P) { return P.Id == Id; });
	if (Index != INDEX_NONE)
	{
		if (GetNetMode() != NM_DedicatedServer)
		{
			OnPieceRemoved(Pieces.Items[Index]);
		}
		Pieces.Items.RemoveAt(Index);
		Pieces.MarkArrayDirty();
		bShapesDirty = true;
		RebuildShapes();
	}
}

void ASVStructureActor::ServerSetPlots(const TArray<FSVPlotRep>& InPlots)
{
	Plots = InPlots;
}

void ASVStructureActor::OnPieceRemoved(const FSVPieceRep& Piece)
{
	bShapesDirty = true;
	if (GetNetMode() == NM_DedicatedServer || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	// Cosmetic debris, shown by the zone (GAME_SPEC 9.2: debris is simulated on clients).
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef* Def = Data.Building.FindPiece(Piece.Piece);
	const USVZoneManagerSubsystem* Zones = GetWorld() ? GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
	ASVZoneActor* Zone = Zones ? Zones->FindZoneActor(Coord) : nullptr;
	if (!Def || !Zone)
	{
		for (TActorIterator<ASVZoneActor> It(GetWorld()); It; ++It)
		{
			if (It->GetPublicState().Coord == Coord) { Zone = *It; break; }
		}
	}
	if (Def && Zone)
	{
		Zone->SpawnDebris(VisualOf(*Def), SolarVoid::BuildRules::PieceBoundsCm(*Def, Piece.Transform()));
	}
}

void ASVStructureActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bShapesDirty)
	{
		RebuildShapes();
	}
}

UMaterialInstanceDynamic* ASVStructureActor::MaterialFor(FName Visual)
{
	if (TObjectPtr<UMaterialInstanceDynamic>* Found = Materials.Find(Visual))
	{
		return *Found;
	}
	const FSVVisualDef* Def = FSVGameData::Get().FindVisual(Visual);
	UMaterialInterface* Base = Def ? LoadObject<UMaterialInterface>(nullptr, *Def->Material) : nullptr;
	UMaterialInstanceDynamic* Mid = Base ? UMaterialInstanceDynamic::Create(Base, this) : nullptr;
	if (Mid && Def)
	{
		Mid->SetVectorParameterValue(TEXT("Color"), Def->Color);
	}
	Materials.Add(Visual, Mid);
	return Mid;
}

void ASVStructureActor::RebuildShapes()
{
	bShapesDirty = false;
	if (!FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const bool bDedicated = GetNetMode() == NM_DedicatedServer;
	for (UInstancedStaticMeshComponent* Old : Shapes)
	{
		if (Old)
		{
			Old->DestroyComponent();
		}
	}
	Shapes.Reset();
	ShapePieces.Reset();

	TMap<FName, UInstancedStaticMeshComponent*> ByVisual;
	for (const FSVPieceRep& Rep : Pieces.Items)
	{
		const FSVPieceDef* Def = Data.Building.FindPiece(Rep.Piece);
		if (!Def)
		{
			continue;
		}
		const FName Visual = VisualOf(*Def);
		UInstancedStaticMeshComponent*& Ism = ByVisual.FindOrAdd(Visual);
		if (!Ism)
		{
			const FSVVisualDef* V = Data.FindVisual(Visual);
			Ism = NewObject<UInstancedStaticMeshComponent>(this);
			Ism->SetupAttachment(Root);
			Ism->SetStaticMesh(V ? LoadObject<UStaticMesh>(nullptr, *V->Mesh) : nullptr);
			if (!bDedicated)
			{
				Ism->SetMaterial(0, MaterialFor(Visual));
			}
			Ism->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
			// Banks and chests are drawn by their own actors (the game mode spawns them for use); their shape here only blocks.
			const bool bFurniture = Def->Kind == ESVPieceKind::Bank || Def->Kind == ESVPieceKind::Chest;
			if (bFurniture)
			{
				Ism->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
			}
			Ism->SetHiddenInGame(bDedicated || bFurniture);
			Ism->RegisterComponent();
			Shapes.Add(Ism);
		}
		const FTransform PieceT = Rep.Transform();
		for (const FSVPieceShape& Shape : Def->Shapes)
		{
			const int32 Instance = Ism->AddInstance(SolarVoid::BuildRules::ShapeTransform(Shape, PieceT), true);
			ShapePieces.Add(TPair<const UPrimitiveComponent*, int32>(Ism, Instance), Rep.Id);
		}
	}
}

int32 ASVStructureActor::PieceAt(const UPrimitiveComponent* Component, int32 Item) const
{
	const int32* Id = Component ? ShapePieces.Find(TPair<const UPrimitiveComponent*, int32>(Component, Item)) : nullptr;
	return Id ? *Id : INDEX_NONE;
}

void ASVStructureActor::SVApplyHit(const FSVHit& Hit)
{
	const int32 Id = PieceAt(Hit.Component.Get(), Hit.Item);
	if (HasAuthority() && Id != INDEX_NONE && OnPieceHit)
	{
		OnPieceHit(*this, Id, Hit);
	}
}

uint64 ASVStructureActor::BlockingHash(int32* OutShapes) const
{
	TArray<FIntVector4> All;
	for (const UInstancedStaticMeshComponent* Ism : Shapes)
	{
		if (!Ism)
		{
			continue;
		}
		for (int32 I = 0; I < Ism->GetInstanceCount(); ++I)
		{
			FTransform T;
			Ism->GetInstanceTransform(I, T, true);
			const FVector L = T.GetLocation();
			const FVector S = T.GetScale3D() * 100.0;
			All.Add(FIntVector4(FMath::RoundToInt(L.X), FMath::RoundToInt(L.Y), FMath::RoundToInt(L.Z),
				FMath::RoundToInt(S.X) * 1000003 + FMath::RoundToInt(S.Y) * 1009 + FMath::RoundToInt(S.Z) + FMath::RoundToInt(T.Rotator().Yaw) * 7));
		}
	}
	All.Sort([](const FIntVector4& A, const FIntVector4& B)
	{
		return A.X != B.X ? A.X < B.X : A.Y != B.Y ? A.Y < B.Y : A.Z != B.Z ? A.Z < B.Z : A.W < B.W;
	});
	if (OutShapes)
	{
		*OutShapes = All.Num();
	}
	return All.IsEmpty() ? 0 : CityHash64(reinterpret_cast<const char*>(All.GetData()), All.Num() * sizeof(FIntVector4));
}
