#include "SVLootContainer.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UnrealNetwork.h"
#include "SVGameData.h"

namespace
{
	/** Loads a visuals.json mesh and tints it; scales it to SizeCm. */
	UMaterialInstanceDynamic* ApplyVisual(UStaticMeshComponent* Mesh, FName VisualId, const FVector& SizeCm, UObject* Outer)
	{
		const FSVVisualDef* Visual = FSVGameData::Get().FindVisual(VisualId);
		if (!Visual)
		{
			return nullptr;
		}
		UStaticMesh* Asset = LoadObject<UStaticMesh>(nullptr, *Visual->Mesh);
		if (!Asset)
		{
			return nullptr;
		}
		Mesh->SetStaticMesh(Asset);
		const FBoxSphereBounds Bounds = Asset->GetBounds();
		const FVector Extent = Bounds.BoxExtent.ComponentMax(FVector(1.0));
		const FVector Scale = (SizeCm * 0.5) / Extent;
		Mesh->SetRelativeScale3D(Scale);
		Mesh->SetRelativeLocation(-Bounds.Origin * Scale + FVector(0.0, 0.0, SizeCm.Z * 0.5));
		UMaterialInstanceDynamic* Tinted = nullptr;
		if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *Visual->Material))
		{
			Tinted = UMaterialInstanceDynamic::Create(Base, Outer);
			Tinted->SetVectorParameterValue(TEXT("Color"), Visual->Color);
			Mesh->SetMaterial(0, Tinted);
		}
		return Tinted;
	}
}

const FName ASVLootContainer::ChestKind(TEXT("chest"));

ASVLootContainer::ASVLootContainer()
{
	bReplicates = true;
	SetNetCullDistanceSquared(FMath::Square(150.0 * 100.0));
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	Box = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Box"));
	Box->SetupAttachment(GetRootComponent());
	// Looked at and clicked, never walked into.
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionObjectType(ECC_WorldDynamic);
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Box->SetMobility(EComponentMobility::Movable);
}

void ASVLootContainer::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVLootContainer, ObjectKind);
	DOREPLIFETIME(ASVLootContainer, bEmpty);
	DOREPLIFETIME(ASVLootContainer, SunLook);
}

void ASVLootContainer::ServerSetSunLook(uint8 Look)
{
	if (Look != SunLook)
	{
		SunLook = Look;
		ApplyLook();
	}
}

void ASVLootContainer::ServerSetup(FName InObjectKind, const TArray<FSVItemStack>& InContents, bool bInDestroyWhenEmpty)
{
	ObjectKind = InObjectKind;
	Contents.Stacks = InContents;
	bDestroyWhenEmpty = bInDestroyWhenEmpty;
	bEmpty = Contents.IsEmpty();
	ApplyLook();
}

void ASVLootContainer::ServerContentsChanged()
{
	bEmpty = Contents.IsEmpty();
	if (bEmpty && bDestroyWhenEmpty)
	{
		Destroy();
		return;
	}
	ApplyLook();
}

FVector ASVLootContainer::GetHalfExtent() const
{
	return FSVGameData::Get().Items.WorldObject(ObjectKind).SizeCm * 0.5;
}

void ASVLootContainer::OnRep_Look()
{
	ApplyLook();
}

void ASVLootContainer::ApplyLook()
{
	if (ObjectKind.IsNone() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVWorldObjectDef& Def = FSVGameData::Get().Items.WorldObject(ObjectKind);
	if (!Box->GetStaticMesh())
	{
		Material = ApplyVisual(Box, Def.VisualId, Def.SizeCm, this);
	}
	if (Material)
	{
		// An emptied box goes dark so players can tell at a glance.
		const FSVVisualDef* Visual = FSVGameData::Get().FindVisual(Def.VisualId);
		const FLinearColor Colour = Visual ? Visual->Color : FLinearColor::White;
		// Loose items fade, then crack, in the sun (GAME_SPEC 9.4): paler, then dark and reddish.
		const FLinearColor Sunned = SunLook >= 2 ? FLinearColor::LerpUsingHSV(Colour, FLinearColor(0.35f, 0.12f, 0.08f), 0.6f) : SunLook == 1 ? FLinearColor::LerpUsingHSV(Colour, FLinearColor::White, 0.5f) : Colour;
		Material->SetVectorParameterValue(TEXT("Color"), bEmpty ? Sunned * 0.25f : Sunned);
	}
}

ASVBank::ASVBank()
{
	bReplicates = true;
	PrimaryActorTick.bCanEverTick = true;
	SetNetCullDistanceSquared(FMath::Square(300.0 * 100.0));
	// Player spawns keep clear of it (USVZoneManagerSubsystem::BlocksSpawnTag; the Player module cannot see World).
	Tags.Add(TEXT("SVBlocksSpawn"));
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	Box = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Box"));
	Box->SetupAttachment(GetRootComponent());
	// M5: Banks are built pieces; their blocking shape is the structure's (same for every player). This box is looked at only.
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionObjectType(ECC_WorldDynamic);
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Box->SetMobility(EComponentMobility::Movable);
	Label = CreateDefaultSubobject<UTextRenderComponent>(TEXT("Label"));
	Label->SetupAttachment(GetRootComponent());
	Label->SetHorizontalAlignment(EHTA_Center);
	Label->SetText(FText::FromString(TEXT("BANK")));
	Label->SetWorldSize(40.0f);
	Label->SetTextRenderColor(FColor(255, 220, 90));
	Label->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

FVector ASVBank::GetHalfExtent() const
{
	return FSVGameData::Get().Items.WorldObject(TEXT("bank")).SizeCm * 0.5;
}

void ASVBank::BeginPlay()
{
	Super::BeginPlay();
	if (!FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVWorldObjectDef& Def = FSVGameData::Get().Items.WorldObject(TEXT("bank"));
	// The server needs the mesh too: players focus it to open the Bank.
	ApplyVisual(Box, Def.VisualId, Def.SizeCm, this);
	Label->SetRelativeLocation(FVector(0.0, 0.0, Def.SizeCm.Z + 40.0));
}

void ASVBank::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	if (const APlayerController* Local = GetWorld()->GetFirstPlayerController())
	{
		if (Local->PlayerCameraManager)
		{
			const FVector To = Local->PlayerCameraManager->GetCameraLocation() - Label->GetComponentLocation();
			Label->SetWorldRotation(FRotator(0.0, To.Rotation().Yaw, 0.0));
		}
	}
}
