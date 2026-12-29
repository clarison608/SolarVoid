#include "SVCharacter.h"

#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "SVGameData.h"
#include "SolarVoidPlayerLog.h"

ASVCharacter::ASVCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	bUseControllerRotationYaw = true;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;

	FirstPersonCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FirstPersonCamera"));
	FirstPersonCamera->SetupAttachment(GetCapsuleComponent());
	FirstPersonCamera->bUsePawnControlRotation = true;

	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(GetCapsuleComponent());
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetOwnerNoSee(true);
	Body->SetCastShadow(true);

	NameLabel = CreateDefaultSubobject<UTextRenderComponent>(TEXT("NameLabel"));
	NameLabel->SetupAttachment(GetCapsuleComponent());
	NameLabel->SetOwnerNoSee(true);
	NameLabel->SetHorizontalAlignment(EHTA_Center);
	NameLabel->SetVerticalAlignment(EVRTA_TextBottom);
	NameLabel->SetWorldSize(24.0f);
	NameLabel->SetTextRenderColor(FColor::White);
	NameLabel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	NameLabel->SetVisibility(false);

	// The skeletal mesh from ACharacter is unused until real art arrives; visuals.json drives Body instead.
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ASVCharacter::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	ApplyGameData();
}

void ASVCharacter::ApplyGameData()
{
	if (!FSVGameData::IsGlobalValid())
	{
		UE_LOG(LogSolarVoidPlayer, Error, TEXT("%s: game data is invalid; keeping engine defaults."), *GetName());
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPlayerData& P = Data.Player;

	// Collision, eye height and movement come from data, not from the model.
	const float Radius = static_cast<float>(P.CapsuleRadiusCm);
	const float HalfHeight = static_cast<float>(P.CapsuleHalfHeightCm);
	GetCapsuleComponent()->SetCapsuleSize(Radius, HalfHeight);
	BaseEyeHeight = static_cast<float>(P.EyeHeightCm - P.CapsuleHalfHeightCm);
	FirstPersonCamera->SetRelativeLocation(FVector(0.0, 0.0, BaseEyeHeight));
	GetCharacterMovement()->MaxWalkSpeed = static_cast<float>(P.WalkSpeedMps * 100.0);

	// Cosmetics are not needed on a dedicated server.
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	const FSVVisualDef* Visual = Data.FindVisual(P.VisualId);
	if (!Visual)
	{
		UE_LOG(LogSolarVoidPlayer, Error, TEXT("No visual '%s' in visuals.json"), *P.VisualId.ToString());
		return;
	}
	UStaticMesh* BodyMesh = LoadObject<UStaticMesh>(nullptr, *Visual->Mesh);
	if (!BodyMesh)
	{
		UE_LOG(LogSolarVoidPlayer, Error, TEXT("visuals.json '%s': cannot load mesh %s"), *Visual->Id.ToString(), *Visual->Mesh);
		return;
	}
	Body->SetStaticMesh(BodyMesh);

	if (UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, *Visual->Material))
	{
		UMaterialInstanceDynamic* Tinted = UMaterialInstanceDynamic::Create(Material, this);
		Tinted->SetVectorParameterValue(TEXT("Color"), Visual->Color);
		Body->SetMaterial(0, Tinted);
	}
	else
	{
		UE_LOG(LogSolarVoidPlayer, Error, TEXT("visuals.json '%s': cannot load material %s"), *Visual->Id.ToString(), *Visual->Material);
	}

	if (Visual->bFitToCollision)
	{
		// Scale the model to the gameplay capsule so swapping art never changes gameplay size.
		const FBoxSphereBounds Bounds = BodyMesh->GetBounds();
		const FVector Extent = Bounds.BoxExtent.ComponentMax(FVector(1.0));
		const FVector Scale(Radius / Extent.X, Radius / Extent.Y, HalfHeight / Extent.Z);
		Body->SetRelativeScale3D(Scale);
		Body->SetRelativeLocation(-Bounds.Origin * Scale);
	}

	NameLabel->SetRelativeLocation(FVector(0.0, 0.0, HalfHeight + 25.0));
	NameLabel->SetVisibility(Visual->bShowLabel);
	RefreshLabel();
}

FString ASVCharacter::GetLabelText() const
{
	const APlayerState* PS = GetPlayerState();
	return PS ? PS->GetPlayerName() : FString();
}

void ASVCharacter::RefreshLabel()
{
	NameLabel->SetText(FText::FromString(GetLabelText()));
}

void ASVCharacter::OnRep_PlayerState()
{
	Super::OnRep_PlayerState();
	RefreshLabel();
}

void ASVCharacter::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	RefreshLabel();
}

void ASVCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (GetNetMode() == NM_DedicatedServer || IsLocallyControlled() || !NameLabel->IsVisible())
	{
		return;
	}

	// Player names can arrive after the pawn; keep the label current and turned towards the local camera.
	const FString Wanted = GetLabelText();
	if (!NameLabel->Text.ToString().Equals(Wanted))
	{
		RefreshLabel();
	}
	if (const APlayerController* LocalPC = GetWorld()->GetFirstPlayerController())
	{
		if (LocalPC->PlayerCameraManager)
		{
			const FVector ToCamera = LocalPC->PlayerCameraManager->GetCameraLocation() - NameLabel->GetComponentLocation();
			NameLabel->SetWorldRotation(FRotator(0.0, ToCamera.Rotation().Yaw, 0.0));
		}
	}
}
