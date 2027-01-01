#include "SVLifeCharacter.h"
#include "SVLifeSubsystem.h"
#include "SVCueSubsystem.h"

#include "AIController.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UnrealNetwork.h"
#include "SVGameData.h"
#include "SVLifeSim.h"
#include "SolarVoidCreaturesLog.h"

namespace
{
	TAutoConsoleVariable<int32> CVarLifeLabels(TEXT("sv.Life.Labels"), 0,
		TEXT("Show kind, record id and behaviour above people, animals and Echoes (debug)."), ECVF_Default);

	const TCHAR* MindName(uint8 Mind)
	{
		static const TCHAR* Names[] = { TEXT("Idle"), TEXT("Wander"), TEXT("Investigate"), TEXT("Hunt"), TEXT("Attack"), TEXT("Feed"), TEXT("Flee"), TEXT("Migrate"), TEXT("Follow"), TEXT("Fight"), TEXT("Gather") };
		return Mind < UE_ARRAY_COUNT(Names) ? Names[Mind] : TEXT("?");
	}
}

ASVLifeCharacter::ASVLifeCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	SetReplicateMovement(true);
	AIControllerClass = AAIController::StaticClass();
	AutoPossessAI = EAutoPossessAI::Spawned;
	bUseControllerRotationYaw = false;
	GetCharacterMovement()->bOrientRotationToMovement = true;
	GetCharacterMovement()->RotationRate = FRotator(0.0, 540.0, 0.0);
	GetCharacterMovement()->bUseRVOAvoidance = false;
	// Characters refuse to be stood on (ECB_No), so one that lands on a player is pushed off at once. It must not keep the
	// player's speed when it leaves: otherwise a citizen on a sprinting player's head hops along at sprint speed (M4 soak).
	GetCharacterMovement()->bImpartBaseVelocityX = false;
	GetCharacterMovement()->bImpartBaseVelocityY = false;
	GetCharacterMovement()->bImpartBaseVelocityZ = false;
	GetCapsuleComponent()->SetCollisionProfileName(TEXT("Pawn"));
	GetMesh()->SetVisibility(false);
	// M7.2: the unused skeletal mesh ticked 6,000 times a second on a busy server (trace), for nothing: never tick it.
	GetMesh()->PrimaryComponentTick.bCanEverTick = false;
	GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	// M7.2: floor checks were the second-largest server cost; skip them while walking on an unchanged floor.
	GetCharacterMovement()->bAlwaysCheckFloor = false;

	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(GetCapsuleComponent());
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	StageLabel = CreateDefaultSubobject<UTextRenderComponent>(TEXT("StageLabel"));
	StageLabel->SetupAttachment(GetCapsuleComponent());
	StageLabel->SetHorizontalAlignment(EHTA_Center);
	StageLabel->SetVerticalAlignment(EVRTA_TextBottom);
	StageLabel->SetWorldSize(40.0f);
	StageLabel->SetTextRenderColor(FColor::White);
	StageLabel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	StageLabel->SetVisibility(false);
}

void ASVLifeCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVLifeCharacter, Look);
}

bool ASVLifeCharacter::AreLabelsEnabled()
{
	return CVarLifeLabels.GetValueOnGameThread() != 0;
}

void ASVLifeCharacter::BodySize(uint8 Kind, uint8 Stage, double& OutRadiusCm, double& OutHalfHeightCm)
{
	const FSVEchoData& E = FSVGameData::Get().Echoes;
	switch (ESVLifeKind(Kind))
	{
	case ESVLifeKind::Person:
		OutRadiusCm = E.People.PersonCapsuleRadiusCm;
		OutHalfHeightCm = E.People.PersonCapsuleHalfHeightCm;
		break;
	case ESVLifeKind::Animal:
		OutRadiusCm = E.People.AnimalCapsuleRadiusCm;
		OutHalfHeightCm = E.People.AnimalCapsuleHalfHeightCm;
		break;
	default:
		OutRadiusCm = E.StageDef(Stage).CapsuleRadiusCm;
		OutHalfHeightCm = E.StageDef(Stage).CapsuleHalfHeightCm;
		break;
	}
}

FVector ASVLifeCharacter::GetFeet() const
{
	return GetActorLocation() - FVector(0.0, 0.0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

void ASVLifeCharacter::ServerSetLook(const FSVLifeRecord& Record)
{
	FSVLifeLook New;
	New.Kind = uint8(Record.Kind);
	New.Stage = Record.Stage;
	New.Exposure = uint8(FMath::Clamp(FMath::RoundToInt(Record.Exposure), 0, 100));
	New.Mind = uint8(Record.Mind);
	New.RecordId = int64(Record.Id);
	if (Record.Kind == ESVLifeKind::Person)
	{
		New.Name = Record.Name;
		New.bSurvivor = Record.bResists;
		New.OwnerName = Record.OwnerName;
	}
	if (!(New == Look))
	{
		const bool bBodyChanged = New.Kind != Look.Kind || New.Stage != Look.Stage || New.RecordId != Look.RecordId;
		Look = New;
		if (bBodyChanged || BodyMaterial == nullptr)
		{
			ApplyLook();
		}
		else if (BodyMaterial && ESVLifeKind(Look.Kind) == ESVLifeKind::Person)
		{
			ApplyLook();
		}
	}
}

TFunction<void(ASVLifeCharacter&, const FSVHit&)> ASVLifeCharacter::OnGhostHit;

void ASVLifeCharacter::ServerMakeGhost(const FSVLifeLook& InLook, const FString& InGhostKey)
{
	bGhost = true;
	GhostKey = InGhostKey;
	// Moved by the border code from the owner's snapshots: no walking, no gravity (its ground may not be built here).
	GetCharacterMovement()->GravityScale = 0.0f;
	GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	if (!(InLook == Look) || BodyMaterial == nullptr)
	{
		Look = InLook;
		ApplyLook();
	}
}

void ASVLifeCharacter::OnRep_Look()
{
	ApplyLook();
}

void ASVLifeCharacter::ApplyLook()
{
	const FSVGameData& Data = FSVGameData::Get();
	const ESVLifeKind Kind = ESVLifeKind(Look.Kind);
	double Radius = 0.0;
	double HalfHeight = 0.0;
	BodySize(Look.Kind, Look.Stage, Radius, HalfHeight);
	if (Look.bPlayer)
	{
		Radius = Data.Player.CapsuleRadiusCm;
		HalfHeight = Data.Player.CapsuleHalfHeightCm;
	}
	if (!FMath::IsNearlyEqual(GetCapsuleComponent()->GetUnscaledCapsuleRadius(), float(Radius)) || !FMath::IsNearlyEqual(GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), float(HalfHeight)))
	{
		GetCapsuleComponent()->SetCapsuleSize(Radius, HalfHeight);
	}

	const FName VisualId = Look.bPlayer ? Data.Player.VisualId
		: Kind == ESVLifeKind::Person ? Data.Echoes.People.PersonVisualId
		: Kind == ESVLifeKind::Animal ? Data.Echoes.People.AnimalVisualId
		: Data.Echoes.StageDef(Look.Stage).VisualId;
	const FSVVisualDef* Visual = Data.FindVisual(VisualId);
	if (!Visual)
	{
		UE_LOG(LogSolarVoidCreatures, Error, TEXT("No visual '%s' in visuals.json"), *VisualId.ToString());
		return;
	}
	if (AppliedVisual != VisualId)
	{
		AppliedVisual = VisualId;
		UStaticMesh* BodyMesh = LoadObject<UStaticMesh>(nullptr, *Visual->Mesh);
		Body->SetStaticMesh(BodyMesh);
		if (UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, *Visual->Material))
		{
			BodyMaterial = UMaterialInstanceDynamic::Create(Material, this);
			Body->SetMaterial(0, BodyMaterial);
		}
		if (BodyMesh && Visual->bFitToCollision)
		{
			// The model is scaled to the gameplay capsule, so swapping art never changes gameplay size.
			const FBoxSphereBounds Bounds = BodyMesh->GetBounds();
			const FVector Extent = Bounds.BoxExtent.ComponentMax(FVector(1.0));
			const FVector Scale(Radius / Extent.X, Radius / Extent.Y, HalfHeight / Extent.Z);
			Body->SetRelativeScale3D(Scale);
			Body->SetRelativeLocation(-Bounds.Origin * Scale);
		}
	}
	if (BodyMaterial)
	{
		FLinearColor Colour = Visual->Color;
		if (Kind == ESVLifeKind::Person && !Look.bPlayer)
		{
			// White to orange as Exposure rises (GAME_SPEC 13.1).
			if (const FSVVisualDef* Exposed = Data.FindVisual(TEXT("person_exposed")))
			{
				Colour = FMath::Lerp(Visual->Color, Exposed->Color, Look.Exposure / 100.0f);
			}
		}
		BodyMaterial->SetVectorParameterValue(TEXT("Color"), Colour);
	}
	StageLabel->SetRelativeLocation(FVector(0.0, 0.0, HalfHeight + 20.0));
	StageLabel->SetVisibility((Kind == ESVLifeKind::Echo || HasNameLabel()) && Visual->bShowLabel && GetNetMode() != NM_DedicatedServer);
	StageLabel->SetText(Kind == ESVLifeKind::Echo ? FText::AsNumber(Look.Stage) : FText::FromString(NameLabel()));
	if (HasAuthority() && !bGhost)
	{
		GetCharacterMovement()->MaxWalkSpeed = 0.0f; // set every frame by the life subsystem
	}
}

void ASVLifeCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const ESVLifeKind Kind = ESVLifeKind(Look.Kind);
	// Labels face the local camera so the stage number reads from any side.
	if (StageLabel->IsVisible())
	{
		if (const APlayerController* Pc = GetWorld()->GetFirstPlayerController())
		{
			if (Pc->PlayerCameraManager)
			{
				const FVector ToCamera = Pc->PlayerCameraManager->GetCameraLocation() - StageLabel->GetComponentLocation();
				StageLabel->SetWorldRotation(FRotator(0.0, ToCamera.Rotation().Yaw, 0.0));
			}
		}
	}
	if (AreLabelsEnabled())
	{
		StageLabel->SetVisibility(true);
		StageLabel->SetText(FText::FromString(FString::Printf(TEXT("%s %lld %s%s"),
			Kind == ESVLifeKind::Person ? TEXT("Person") : Kind == ESVLifeKind::Animal ? TEXT("Animal") : *FString::Printf(TEXT("Echo %d"), Look.Stage),
			Look.RecordId, MindName(Look.Mind), Kind != ESVLifeKind::Echo ? *FString::Printf(TEXT(" E%d"), Look.Exposure) : TEXT(""))));
	}
	else if (Kind == ESVLifeKind::Echo)
	{
		StageLabel->SetText(FText::AsNumber(Look.Stage));
	}
	else if (HasNameLabel())
	{
		StageLabel->SetVisibility(true);
		StageLabel->SetText(FText::FromString(NameLabel()));
	}
	else if (StageLabel->IsVisible())
	{
		StageLabel->SetVisibility(false);
	}
	if (Kind == ESVLifeKind::Echo)
	{
		TickEchoSound();
	}
}

void ASVLifeCharacter::TickEchoSound()
{
	// M6.8 (GAME_SPEC 13: players often hear an Echo first): each client plays what it sees in the replicated mind, so
	// the sound costs no traffic. A call now and then while it idles; a cry when it starts hunting; one when it attacks.
	USVCueSubsystem* Cues = GetWorld()->GetSubsystem<USVCueSubsystem>();
	if (!Cues || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVAudioData& A = FSVGameData::Get().Audio;
	const double Now = GetWorld()->GetTimeSeconds();
	const ESVMind Mind = ESVMind(Look.Mind);
	const bool bHunting = Mind == ESVMind::Hunt || Mind == ESVMind::Investigate;
	const ESVMind Was = ESVMind(HeardMind);
	const bool bWasHunting = Was == ESVMind::Hunt || Was == ESVMind::Investigate;
	if (NextIdleCallAt <= 0.0)
	{
		// Spread out, so a pack does not call in step.
		NextIdleCallAt = Now + FMath::FRandRange(0.2, 1.0) * A.EchoIdleMaxS;
	}
	else if (HeardMind != Look.Mind && Mind == ESVMind::Attack)
	{
		Cues->Play(SolarVoid::Cues::Echo(Look.Stage, TEXT("attack")), GetActorLocation());
	}
	else if (HeardMind != Look.Mind && bHunting && !bWasHunting && Now - LastAlertAt >= A.EchoIdleMinS)
	{
		// Its mind flickers between hunting and searching; one cry per echo_idle_min_s is enough.
		LastAlertAt = Now;
		Cues->Play(SolarVoid::Cues::Echo(Look.Stage, TEXT("alert")), GetActorLocation());
	}
	else if (Now >= NextIdleCallAt)
	{
		Cues->Play(SolarVoid::Cues::Echo(Look.Stage, TEXT("idle")), GetActorLocation());
		NextIdleCallAt = Now + FMath::FRandRange(A.EchoIdleMinS, A.EchoIdleMaxS);
	}
	HeardMind = Look.Mind;
}

void ASVLifeCharacter::SVApplyHit(const FSVHit& Hit)
{
	if (bGhost)
	{
		if (OnGhostHit)
		{
			OnGhostHit(*this, Hit);
		}
		return;
	}
	if (USVLifeSubsystem* Life = GetWorld() ? GetWorld()->GetSubsystem<USVLifeSubsystem>() : nullptr)
	{
		Life->ApplyHitToEcho(GetRecordId(), Hit);
	}
}

bool ASVLifeCharacter::SVIsHunting(const UObject* Attacker) const
{
	if (bGhost)
	{
		return true; // its mind is on the other server: no stealth bonus across the border
	}
	const USVLifeSubsystem* Life = GetWorld() ? GetWorld()->GetSubsystem<USVLifeSubsystem>() : nullptr;
	return Life && Life->IsHunting(GetRecordId(), Attacker);
}

double ASVLifeCharacter::SVWeakPointZ() const
{
	// Placeholder art has no head: the top of the capsule stands in for it (echoes.json weak_point_top_fraction).
	if (Look.Kind != uint8(ESVLifeKind::Echo))
	{
		return TNumericLimits<double>::Max();
	}
	const double Half = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	return GetActorLocation().Z + Half - 2.0 * Half * FSVGameData::Get().Echoes.WeakPointTopFraction;
}

FString ASVLifeCharacter::SVTalkName() const
{
	if (bGhost || Look.bPlayer)
	{
		return FString(); // no talking or trading across the border (M7.4)
	}
	return Look.Kind == uint8(ESVLifeKind::Person) ? (Look.Name.IsEmpty() ? FString(TEXT("Stranger")) : Look.Name) : FString();
}

bool ASVLifeCharacter::HasNameLabel() const
{
	return Look.bPlayer || (Look.Kind == uint8(ESVLifeKind::Person) && (Look.bSurvivor || !Look.OwnerName.IsEmpty()));
}

FString ASVLifeCharacter::NameLabel() const
{
	return Look.OwnerName.IsEmpty() ? Look.Name : FString::Printf(TEXT("%s (%s)"), *Look.Name, *Look.OwnerName);
}

bool ASVLifeCharacter::SVIsEcho() const
{
	return Look.Kind == uint8(ESVLifeKind::Echo) && !Look.bPlayer;
}

bool ASVLifeCharacter::SVIsAlive() const
{
	if (bGhost)
	{
		return true; // removed when the owner's snapshot no longer has it
	}
	const USVLifeSubsystem* Life = GetWorld() ? GetWorld()->GetSubsystem<USVLifeSubsystem>() : nullptr;
	return Life && Life->GetSim().Find(GetRecordId()) != nullptr;
}