#include "SVCharge.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "SVGameData.h"
#include "TimerManager.h"

ASVCharge::ASVCharge()
{
	bReplicates = true;
	SetNetCullDistanceSquared(FMath::Square(300.0 * 100.0));
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	Mesh->SetupAttachment(GetRootComponent());
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetMobility(EComponentMobility::Movable);
}

void ASVCharge::BeginPlay()
{
	Super::BeginPlay();
	if (!FSVGameData::IsGlobalValid() || GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVWorldObjectDef& Def = Data.Items.WorldObject(TEXT("explosive"));
	const FSVVisualDef* Visual = Data.FindVisual(Def.VisualId);
	UStaticMesh* Asset = Visual ? LoadObject<UStaticMesh>(nullptr, *Visual->Mesh) : nullptr;
	if (!Asset)
	{
		return;
	}
	Mesh->SetStaticMesh(Asset);
	const FBoxSphereBounds Bounds = Asset->GetBounds();
	const FVector Scale = (Def.SizeCm * 0.5) / Bounds.BoxExtent.ComponentMax(FVector(1.0));
	Mesh->SetRelativeScale3D(Scale);
	Mesh->SetRelativeLocation(-Bounds.Origin * Scale + FVector(0.0, 0.0, Def.SizeCm.Z * 0.5));
	if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *Visual->Material))
	{
		UMaterialInstanceDynamic* Tinted = UMaterialInstanceDynamic::Create(Base, this);
		Tinted->SetVectorParameterValue(TEXT("Color"), Visual->Color);
		Mesh->SetMaterial(0, Tinted);
	}
}

void ASVCharge::ServerArm(FName InExplosive, const FString& InOwnerKey)
{
	Explosive = InExplosive;
	OwnerKey = InOwnerKey;
	const FSVExplosiveDef* Def = FSVGameData::Get().Weapons.FindExplosive(Explosive);
	GetWorldTimerManager().SetTimer(Fuse, FTimerDelegate::CreateUObject(this, &ASVCharge::Explode), Def ? float(FMath::Max(0.1, Def->FuseS)) : 1.0f, false);
}

void ASVCharge::Explode()
{
	if (OnExploded)
	{
		OnExploded(*this);
	}
	Destroy();
}
