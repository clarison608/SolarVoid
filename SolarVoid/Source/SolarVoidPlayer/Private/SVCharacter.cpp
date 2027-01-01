#include "SVCharacter.h"

#include "SVCueSubsystem.h"
#include "SVMovementComponent.h"
#include "SVPlayerState.h"

#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/OverlapResult.h"
#include "SVCrafting.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/Crc.h"
#include "Net/UnrealNetwork.h"
#include "SVGameData.h"
#include "SVDrone.h"
#include "SVLootContainer.h"
#include "SVSeed.h"
#include "SVVehicle.h"
#include "SolarVoidPlayerLog.h"
#include "TimerManager.h"

namespace
{
	constexpr double CmPerM = 100.0;
	constexpr int32 MaxRememberedTransfers = 64;
	const FName Hush(TEXT("hush"));
	const FName Mend(TEXT("mend"));
	const FName Timesense(TEXT("timesense"));
	// M6.3 abilities (GAME_SPEC 7.3).
	const FName Blink(TEXT("blink"));
	const FName Brace(TEXT("brace"));
	const FName Pulse(TEXT("pulse"));
	const FName Shove(TEXT("shove"));
	const FName Overclock(TEXT("overclock"));
	const FName Farsight(TEXT("farsight"));
	// Skills (GAME_SPEC 7.4) and their actions and effects (progression.json skills).
	const FName SkillFirearms(TEXT("firearms"));
	const FName SkillMelee(TEXT("melee"));
	const FName SkillStealth(TEXT("stealth"));
	const FName SkillBuilding(TEXT("building"));
	const FName SkillMedicine(TEXT("medicine"));
	const FName SkillScavenging(TEXT("scavenging"));

	uint32 KeyOf(const UObject* Thing)
	{
		return Thing ? FCrc::StrCrc32(*Thing->GetPathName()) : 0u;
	}

	float Round1(double V)
	{
		return float(FMath::RoundToDouble(V * 10.0) / 10.0);
	}

	FSVAttributeSet AttributesFrom(const TArray<int32>& Values)
	{
		FSVAttributeSet A;
		A.Values = Values;
		A.Progress.Init(0.0, Values.Num());
		return A;
	}
}

ASVCharacter::ASVCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<USVMovementComponent>(ACharacter::CharacterMovementComponentName))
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
	GetMesh()->PrimaryComponentTick.bCanEverTick = false;
	GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	GetCharacterMovement()->NavAgentProps.bCanCrouch = true;
}

void ASVCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetVitals, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetInventory, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetBank, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetAttributes, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetProgress, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetAbilities, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetChoices, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetSkills, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, FarsightUntil, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, ReloadUntil, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetStation, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetCraft, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetAlignment, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetPvpFlags, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetGroup, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetMarkers, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetInvites, COND_OwnerOnly);
	DOREPLIFETIME(ASVCharacter, AlignmentTier);
	DOREPLIFETIME(ASVCharacter, Equipped);
	DOREPLIFETIME(ASVCharacter, bSprinting);
	DOREPLIFETIME(ASVCharacter, bDead);
	DOREPLIFETIME_CONDITION(ASVCharacter, NetFuelStation, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVCharacter, ActiveDrone, COND_OwnerOnly);
	DOREPLIFETIME(ASVCharacter, SeatVehicle);
	DOREPLIFETIME(ASVCharacter, SeatIndex);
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
	Requests = FSVRateLimiter(P.RequestRatePerS, P.RequestBurst);
	UpdateMovementSpeed();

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

FString ASVCharacter::GetCharacterName() const
{
	const APlayerState* PS = GetPlayerState();
	const ASVPlayerState* SVPS = Cast<ASVPlayerState>(PS);
	if (SVPS && !SVPS->CharacterName.IsEmpty())
	{
		return SVPS->CharacterName;
	}
	return PS ? PS->GetPlayerName() : FString();
}

FString ASVCharacter::GetAlignmentTierName() const
{
	const FSVAlignmentData& A = FSVGameData::Get().Alignment;
	return AlignmentTier == 0 ? A.HostileName : (AlignmentTier == 2 ? A.TrustedName : A.NeutralName);
}

FString ASVCharacter::GetLabelText() const
{
	// Others see the alignment tier next to the name (owner ruling, M4: shown, no other effect yet).
	const FString Name = GetCharacterName();
	return Name.IsEmpty() ? Name : FString::Printf(TEXT("%s [%s]"), *Name, *GetAlignmentTierName());
}

void ASVCharacter::OnRep_AlignmentTier()
{
	RefreshLabel();
}

void ASVCharacter::ServerAddAlignment(double Delta, const FString& Reason)
{
	if (!bLoaded)
	{
		return;
	}
	const FSVAlignmentData& A = FSVGameData::Get().Alignment;
	const double Before = Alignment;
	Alignment = A.Clamp(Alignment + Delta);
	NetAlignment = float(Alignment);
	AlignmentTier = A.IsHostile(Alignment) ? 0 : (Alignment >= A.TrustedAtOrAbove ? 2 : 1);
	RefreshLabel();
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVAlignment: %s %+.2f (%s): %.2f -> %.2f %s"), *PlayerKey, Delta, *Reason, Before, Alignment, *GetAlignmentTierName());
}

void ASVCharacter::ServerSetSocial(TArray<FSVNetPvpFlag> Flags, TArray<FSVNetGroupMember> Group, TArray<FSVNetMarker> Markers, TArray<FString> Invites)
{
	if (NetPvpFlags != Flags) { NetPvpFlags = MoveTemp(Flags); }
	if (NetGroup != Group) { NetGroup = MoveTemp(Group); }
	if (NetMarkers != Markers) { NetMarkers = MoveTemp(Markers); }
	if (NetInvites != Invites) { NetInvites = MoveTemp(Invites); }
}

void ASVCharacter::ClientAlert_Implementation(const FString& Text, bool bUrgent)
{
	AlertText = Text;
	AlertAt = float(ServerNow());
	bAlertUrgent = bUrgent;
	UE_LOG(LogSolarVoidPlayer, Display, TEXT("SVAlert: %s"), *Text);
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
	if (FSVGameData::IsGlobalValid())
	{
		// M7 (player.json net): sent to others at a data rate, not the engine's 100 per second for characters.
		SetNetUpdateFrequency(float(FSVGameData::Get().Player.SendHz));
		SetMinNetUpdateFrequency(float(FSVGameData::Get().Player.MinSendHz));
	}
	Super::PossessedBy(NewController);
	RefreshLabel();
}

double ASVCharacter::ServerNow() const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return 0.0;
	}
	const AGameStateBase* GameState = World->GetGameState();
	return GameState ? GameState->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
}

FVector ASVCharacter::EyeLocation() const
{
	return GetPawnViewLocation();
}

void ASVCharacter::UpdateMovementSpeed()
{
	if (!FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVAttributeSet A = HasAuthority() ? Attributes : AttributesFrom(NetAttributes);
	const double Mult = A.Values.IsEmpty() ? 1.0 : SolarVoid::PlayerRules::MoveSpeedMultiplier(Data, A);
	// The owning client predicts with its last known stamina; the server decides.
	const double Stamina = HasAuthority() ? Vitals.Stamina : NetVitals.Stamina;
	const bool bCanSprint = bSprinting && Stamina > 0.0;
	const double Speed = (bCanSprint ? Data.Player.SprintSpeedMps : Data.Player.WalkSpeedMps) * Mult;
	// Farsight (GAME_SPEC 7.3): the body cannot move while the view is away. Server and owner agree, so no corrections.
	const double Hold = IsFarsightActive() ? 0.0 : 1.0;
	GetCharacterMovement()->MaxWalkSpeed = float(Speed * CmPerM * Hold);
	GetCharacterMovement()->MaxWalkSpeedCrouched = float(Data.Player.CrouchSpeedMps * Mult * CmPerM * Hold);
}

bool ASVCharacter::IsFarsightActive() const
{
	return ServerNow() < FarsightUntil;
}

double ASVCharacter::GetDamageTakenMultiplier() const
{
	return ServerNow() < BraceUntil ? 1.0 - BraceReduction : 1.0;
}

double ASVCharacter::SpeedBonus() const
{
	return ServerNow() < OverclockUntil ? 1.0 + OverclockBonus : 1.0;
}

double ASVCharacter::ServerSkillGain(FName Skill, FName Action, uint32 Key, double Scale)
{
	if (!bLoaded || bDead)
	{
		return 0.0;
	}
	const double Gained = Skills.Gain(FSVGameData::Get(), Skill, Action, Key, ServerNow(), Scale);
	if (Gained > 0.0)
	{
		UE_LOG(LogSolarVoidPlayer, Verbose, TEXT("SVSkill: %s %s +%.3f (%s) = %.2f"), *PlayerKey, *Skill.ToString(), Gained, *Action.ToString(), Skills.Get(FSVGameData::Get(), Skill));
	}
	return Gained;
}

double ASVCharacter::SkillReduction(FName Skill, FName Effect) const
{
	const FSVGameData& Data = FSVGameData::Get();
	return SolarVoid::SkillRules::Reduction(Data, Skills, Skill, Effect, Attributes.Level(Data));
}

double ASVCharacter::SkillBonus(FName Skill, FName Effect) const
{
	const FSVGameData& Data = FSVGameData::Get();
	return SolarVoid::SkillRules::Bonus(Data, Skills, Skill, Effect, Attributes.Level(Data));
}

bool ASVCharacter::ServerSetSkill(FName Skill, double Value)
{
	const FSVGameData& Data = FSVGameData::Get();
	if (!bLoaded || Data.Progression.Skills.Index(Skill) == INDEX_NONE)
	{
		return false;
	}
	Skills.Set(Data, Skill, Value);
	PublishToOwner();
	return true;
}

bool ASVCharacter::ServerSetWear(FName Item, int32 Wear)
{
	const int32 Index = Inventory.Find(Item);
	if (!bLoaded || Index == INDEX_NONE)
	{
		return false;
	}
	Inventory.Stacks[Index].Wear = FMath::Max(0, Wear);
	PublishInventory();
	return true;
}

bool ASVCharacter::ServerSetLoaded(FName Item, int32 Loaded)
{
	const int32 Index = Inventory.Find(Item);
	if (!bLoaded || Index == INDEX_NONE)
	{
		return false;
	}
	Inventory.Stacks[Index].Loaded = FMath::Max(0, Loaded);
	PublishInventory();
	return true;
}

bool ASVCharacter::ServerGrantAbility(FName Id, int32 Rank)
{
	const FSVGameData& Data = FSVGameData::Get();
	if (!bLoaded || !Data.Abilities.Find(Id))
	{
		return false;
	}
	Rank = FMath::Clamp(Rank, 1, Data.Progression.MaxAbilityRank());
	for (FSVAbilitySlot& Slot : Abilities)
	{
		if (Slot.Id == Id)
		{
			Slot.Rank = Rank;
			PublishToOwner();
			return true;
		}
	}
	Abilities.Add({ Id, Rank });
	AbilityReadyAt.Add(0.0);
	AbilityActiveUntil.Add(0.0);
	Choices.Remove(Id);
	PublishToOwner();
	return true;
}

void ASVCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	Super::CalcCamera(DeltaTime, OutResult);
	if (IsLocallyControlled() && IsFarsightActive() && bFarsightWasActive)
	{
		OutResult.Location = FarsightView;
	}
}

void ASVCharacter::AddMovementInput(FVector WorldDirection, float ScaleValue, bool bForce)
{
	if (SeatVehicle || ActiveDrone)
	{
		return; // M6.5: the body stays put in a seat or while flying the drone
	}
	if (IsLocallyControlled() && IsFarsightActive())
	{
		FarsightInput += WorldDirection * ScaleValue;
		return;
	}
	Super::AddMovementInput(WorldDirection, ScaleValue, bForce);
}

void ASVCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UpdateMovementSpeed();

	if (HasAuthority())
	{
		ServerTick(DeltaSeconds);
	}

	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	if (GetWorld()->GetTimeSeconds() >= NextLabelRefresh)
	{
		NextLabelRefresh = GetWorld()->GetTimeSeconds() + 1.0;
		RefreshLabel();
	}

	if (IsLocallyControlled())
	{
		// Farsight (GAME_SPEC 7.3): movement input moves the view, up to the ability's distance from the body, never through walls.
		const bool bFarsight = IsFarsightActive();
		if (bFarsight)
		{
			const FSVGameData& FData = FSVGameData::Get();
			const FSVAbilityDef* Def = FData.Abilities.Find(Farsight);
			const FVector Eye = FirstPersonCamera ? FirstPersonCamera->GetComponentLocation() : EyeLocation();
			if (!bFarsightWasActive)
			{
				FarsightView = Eye;
			}
			const FVector Step = FarsightInput.GetClampedToMaxSize(1.0) * (Def ? Def->SpeedMps : 8.0) * CmPerM * DeltaSeconds;
			FVector Next = FarsightView + Step;
			const double Reach = (Def ? Def->Amount : 30.0) * CmPerM;
			if (FVector::Dist(Next, Eye) > Reach)
			{
				Next = Eye + (Next - Eye).GetSafeNormal() * Reach;
			}
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(SVFarsight), false, this);
			if (GetWorld()->SweepSingleByChannel(Hit, FarsightView, Next, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(15.0f), Params))
			{
				Next = Hit.Location;
			}
			FarsightView = Next;
		}
		FarsightInput = FVector::ZeroVector;
		bFarsightWasActive = bFarsight;

		// Hand tremor below 50 Stability (GAME_SPEC 6.2): the view drifts a little; aim spread grows on the server.
		const FSVGameData& Data = FSVGameData::Get();
		if (NetVitals.MaxHealth > 0.0f && NetVitals.Stability < Data.Player.Survival.TremorBelow && !bDead)
		{
			const double T = GetWorld()->GetTimeSeconds();
			const double Shake = Data.Player.TremorCameraShakeDeg;
			const FRotator Wanted(Shake * FMath::PerlinNoise1D(float(T * 2.3)), Shake * FMath::PerlinNoise1D(float(T * 1.7 + 11.0)), 0.0);
			if (APlayerController* PC = Cast<APlayerController>(GetController()))
			{
				PC->SetControlRotation(PC->GetControlRotation() + (Wanted - TremorOffset));
			}
			TremorOffset = Wanted;
		}
		else
		{
			TremorOffset = FRotator::ZeroRotator;
		}
		return;
	}

	if (!NameLabel->IsVisible())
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

// ---------------------------------------------------------------------------------------------------------------------
// Server: loading, saving, ticking

void ASVCharacter::ServerLoad(const FSVCharacterRecord& Record, const FString& InPlayerKey, TSharedPtr<FSVPlayerServices> InServices)
{
	const FSVGameData& Data = FSVGameData::Get();
	PlayerKey = InPlayerKey;
	Services = InServices;
	Attributes = Record.Attributes;
	Vitals = Record.Vitals;
	if (Vitals.Health <= 0.0)
	{
		Vitals = FSVVitals::Full(Data, Attributes);
	}
	Inventory = Record.Inventory;
	Bank = Record.Bank;
	Equipped = Inventory.Find(Record.Equipped) != INDEX_NONE ? Record.Equipped : NAME_None;
	Abilities = Record.Abilities;
	AbilityReadyAt.Init(0.0, Abilities.Num());
	AbilityActiveUntil.Init(0.0, Abilities.Num());
	Choices = Record.AbilityChoices;
	Skills = Record.Skills;
	Skills.Ensure(Data);
	KillsByStage = Record.KillsByStage;
	KillsByStage.SetNumZeroed(Data.Echoes.Stages.Num());
	AppliedTransfers = Record.AppliedTransfers;
	SecondsSurvived = Record.SecondsSurvived;
	CitizensKilled = Record.CitizensKilled;
	PlayersKilled = Record.PlayersKilled;
	Alignment = Record.Alignment;
	bLoaded = true;
	ServerAddAlignment(0.0, TEXT("loaded"));
	LastServerLocation = GetActorLocation();
	bDead = false;
	CheckAbilitySlots();
	PublishInventory();
	UpdateMovementSpeed();
}

void ASVCharacter::ServerSave(FSVCharacterRecord& Record) const
{
	if (!bLoaded)
	{
		return;
	}
	Record.Attributes = Attributes;
	Record.Vitals = Vitals;
	Record.Inventory = Inventory;
	Record.Bank = Bank;
	Record.Equipped = Equipped;
	Record.Abilities = Abilities;
	Record.AbilityChoices = Choices;
	Record.Skills = Skills;
	Record.Skills.Recent.Reset();
	Record.KillsByStage = KillsByStage;
	Record.AppliedTransfers = AppliedTransfers;
	Record.SecondsSurvived = SecondsSurvived;
	Record.Alignment = Alignment;
	Record.CitizensKilled = CitizensKilled;
	Record.PlayersKilled = PlayersKilled;
}

void ASVCharacter::ServerTick(float DeltaSeconds)
{
	if (!bLoaded || bDead)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const double Now = ServerNow();
	CheckTalkReach(); // M6.6
	const FVector Here = GetActorLocation();
	const double Moved = FVector::Dist2D(Here, LastServerLocation);
	LastServerLocation = Here;

	const bool bMovingFast = GetVelocity().Size2D() > Data.Player.WalkSpeedMps * CmPerM * 0.5;
	if (bSprinting && Vitals.Stamina <= 0.0)
	{
		bSprinting = false;
	}
	const bool bSprintingNow = bSprinting && bMovingFast && !bIsCrouched;
	Sprint.Record(Now, Moved, bSprintingNow);

	FSVVitalsContext Context;
	Context.ZoneStabilityMultiplier = (Services && Services->StabilityMultiplierAt) ? Services->StabilityMultiplierAt(Here) : 1.0;
	Context.bSprinting = bSprintingNow;
	Context.HealPerS = Now < MendUntil ? MendPerS : 0.0;
	SecondsSurvived += DeltaSeconds;
	if (SolarVoid::PlayerRules::TickVitals(Data, Attributes, Vitals, Context, DeltaSeconds))
	{
		ServerKill(Vitals.Stability <= 0.0 ? TEXT("Stability ran out (at 0 Stability you lose 1 Health a second)") : LastDamageCause);
		return;
	}
	// Pulse keeps the revealed Echoes current once a second while it lasts.
	if (Now < PulseUntil && Now >= NextPulseAt)
	{
		SendPulse();
	}
	// M6.4 crafting: the station in reach (for the owner's panel), and the job: moving away cancels it, time finishes it.
	if (Now >= NextStationCheck)
	{
		NextStationCheck = Now + 0.5;
		NetStation = uint8(StationHere());
		// M6.5: fuel left at a gas station in reach, for the panel.
		const double Litres = (Services && Services->FuelStationLitres) ? Services->FuelStationLitres(GetActorLocation()) : -1.0;
		NetFuelStation = int16(Litres < 0.0 ? -1 : FMath::Min(30000, FMath::FloorToInt32(Litres)));
	}
	// M6.5: a body left without a player (logged out) gets out of its seat and lands its drone.
	if (!GetController())
	{
		if (SeatVehicle) { SeatVehicle->ServerUnseat(*this); }
		if (ActiveDrone) { ActiveDrone->ServerLand(TEXT("the pilot left")); }
	}
	// M6.5: carried drones recharge.
	if (Now >= NextRechargeAt)
	{
		const double Step = NextRechargeAt > 0.0 ? Now - NextRechargeAt + 1.0 : 1.0;
		NextRechargeAt = Now + 1.0;
		bool bCharged = false;
		for (FSVItemStack& S : Inventory.Stacks)
		{
			const FSVItemDef* Def = Data.Items.Find(S.Item);
			if (Def && Def->Tool == TEXT("drone") && S.Loaded < Def->Capacity)
			{
				const int32 Before = S.Loaded;
				S.Loaded = SolarVoid::Vehicles::Recharge(Data.Vehicles.Drone, S.Loaded, Def->Capacity, Step, DroneRechargeCarry);
				bCharged |= S.Loaded != Before;
			}
		}
		if (bCharged)
		{
			PublishInventory();
		}
	}
	if (CraftKind != 0)
	{
		if (FVector::Dist2D(GetActorLocation(), CraftFrom) > Data.Recipes.CancelMoveM * CmPerM || SeatVehicle || ActiveDrone)
		{
			CancelCraft(TEXT("You moved: crafting stopped"));
		}
		else if (Now >= CraftUntil)
		{
			FinishCraft();
		}
	}
	if (Now >= NextPublish)
	{
		NextPublish = Now + 0.1;
		PublishToOwner();
	}
}

void ASVCharacter::PublishToOwner()
{
	const FSVGameData& Data = FSVGameData::Get();
	FSVNetVitals V;
	V.Health = Round1(Vitals.Health);
	V.MaxHealth = Round1(SolarVoid::PlayerRules::MaxHealth(Data, Attributes, Vitals.Stability));
	V.Stamina = Round1(Vitals.Stamina);
	V.MaxStamina = Round1(SolarVoid::PlayerRules::MaxStamina(Data, Attributes));
	V.Stability = Round1(Vitals.Stability);
	V.Hunger = Round1(Vitals.Hunger);
	V.Thirst = Round1(Vitals.Thirst);
	V.CarriedKg = Round1(Inventory.WeightKg(Data));
	V.CarryKg = Round1(SolarVoid::PlayerRules::CarryKg(Data, Attributes));
	NetVitals = V;
	NetAttributes = Attributes.Values;
	NetProgress.SetNum(Attributes.Progress.Num());
	for (int32 I = 0; I < Attributes.Progress.Num(); ++I)
	{
		NetProgress[I] = Round1(Attributes.Progress[I]);
	}
	NetAbilities.SetNum(Abilities.Num());
	for (int32 I = 0; I < Abilities.Num(); ++I)
	{
		NetAbilities[I].Id = Abilities[I].Id;
		NetAbilities[I].Rank = Abilities[I].Rank;
		NetAbilities[I].ReadyAt = float(AbilityReadyAt[I]);
		NetAbilities[I].ActiveUntil = float(AbilityActiveUntil[I]);
	}
	NetChoices = Choices;
	NetSkills.SetNum(Skills.Values.Num());
	for (int32 I = 0; I < Skills.Values.Num(); ++I)
	{
		NetSkills[I] = float(FMath::RoundToDouble(Skills.Values[I] * 100.0) / 100.0);
	}
}

void ASVCharacter::PublishInventory()
{
	NetInventory = FSVNetItem::From(Inventory);
	NetBank = OpenChest.IsValid() ? FSVNetItem::From(OpenChest->GetContents()) : FSVNetItem::From(Bank);
	if (!Equipped.IsNone() && Inventory.Find(Equipped) == INDEX_NONE)
	{
		Equipped = NAME_None;
	}
	PublishToOwner();
}

void ASVCharacter::ServerAddKillProgress(const TArray<double>& ProgressByAttribute, int32 Stage)
{
	const FSVGameData& Data = FSVGameData::Get();
	const int32 LevelBefore = Attributes.Level(Data);
	FString Gains;
	for (int32 I = 0; I < ProgressByAttribute.Num() && I < Attributes.Values.Num(); ++I)
	{
		if (ProgressByAttribute[I] <= 0.0)
		{
			continue;
		}
		const int32 Points = Attributes.AddProgress(Data, I, ProgressByAttribute[I]);
		Gains += FString::Printf(TEXT(" %s=%.4f"), *Data.Progression.Attributes[I].ToString(), ProgressByAttribute[I]);
		if (Points > 0)
		{
			Gains += FString::Printf(TEXT("(+%d point)"), Points);
		}
	}
	if (KillsByStage.IsValidIndex(Stage - 1))
	{
		KillsByStage[Stage - 1] += 1;
	}
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVProgress: %s stage %d kill:%s level %d -> %d"), *PlayerKey, Stage, *Gains, LevelBefore, Attributes.Level(Data));
	CheckAbilitySlots();
	PublishToOwner();
}

int32 ASVCharacter::ServerGiveItem(FName Item, int32 Count)
{
	const FSVGameData& Data = FSVGameData::Get();
	const int32 Added = Inventory.Add(Data, Item, Count, Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes));
	PublishInventory();
	return Added;
}

void ASVCharacter::ServerSetAttribute(FName Attribute, int32 Value)
{
	Attributes.Set(FSVGameData::Get(), Attribute, Value);
	CheckAbilitySlots();
	PublishToOwner();
}

bool ASVCharacter::ServerSetVital(FName Vital, double Value)
{
	const FString Name = Vital.ToString().ToLower();
	double* Target = Name == TEXT("health") ? &Vitals.Health : Name == TEXT("stamina") ? &Vitals.Stamina : Name == TEXT("stability") ? &Vitals.Stability
		: Name == TEXT("hunger") ? &Vitals.Hunger : Name == TEXT("thirst") ? &Vitals.Thirst : nullptr;
	if (!Target)
	{
		return false;
	}
	*Target = FMath::Max(0.0, Value);
	PublishToOwner();
	return true;
}

void ASVCharacter::ServerKill(const FString& Cause, const FString& KillerKey)
{
	if (bDead || !HasAuthority())
	{
		return;
	}
	CancelCraft(TEXT("Crafting stopped"));
	if (SeatVehicle)
	{
		SeatVehicle->ServerUnseat(*this); // M6.5: the body falls beside the vehicle
	}
	if (ActiveDrone)
	{
		ActiveDrone->ServerLand(TEXT("the pilot died"));
	}
	bDead = true;
	bSprinting = false;
	Vitals.Health = 0.0;
	LastDamageCause = Cause;
	PublishToOwner();
	GetCharacterMovement()->DisableMovement();
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVBodyDied: %s at %s: %s"), *PlayerKey, *GetActorLocation().ToCompactString(), *Cause);
	if (Services && Services->OnDied)
	{
		Services->OnDied(*this, Cause, KillerKey);
	}
}

void ASVCharacter::SVApplyHit(const FSVHit& Hit)
{
	if (!HasAuthority() || bDead || !bLoaded || Hit.Damage <= 0.0)
	{
		return;
	}
	// M6.5: a car (shields_riders) takes the hits meant for the people in it while it stands.
	if (SeatVehicle && !SeatVehicle->IsWrecked() && SeatVehicle->GetType() && SeatVehicle->GetType()->bShieldsRiders && Hit.Instigator.Get() != SeatVehicle)
	{
		SeatVehicle->SVApplyHit(Hit);
		return;
	}
	// Brace (GAME_SPEC 7.3): never above max_damage_reduction.
	Vitals.Health -= Hit.Damage * GetDamageTakenMultiplier();
	CancelCraft(TEXT("You were hurt: crafting stopped")); // M6.4
	LastDamageCause = Hit.Cause;
	if (Vitals.Health <= 0.0)
	{
		ServerKill(Hit.Cause, Hit.InstigatorKey);
	}
	else
	{
		PublishToOwner();
	}
}

double ASVCharacter::SVNoiseMultiplier() const
{
	if (ServerNow() < HushUntil)
	{
		return 0.0;
	}
	return bLoaded ? SolarVoid::PlayerRules::NoiseMultiplier(FSVGameData::Get(), Attributes) * SkillReduction(SkillStealth, TEXT("stealth_noise")) : 1.0;
}

void ASVCharacter::Refuse(const FString& Why)
{
	RefusedRequests += 1;
	UE_LOG(LogSolarVoidPlayer, Warning, TEXT("SVRequestRefused: %s %s"), *PlayerKey, *Why);
}

bool ASVCharacter::ConsumeRequest()
{
	if (!bLoaded || bDead)
	{
		return false;
	}
	if (!Requests.TryConsume(ServerNow()))
	{
		Refuse(TEXT("is sending requests too fast"));
		return false;
	}
	return true;
}

void ASVCharacter::CheckAbilitySlots()
{
	const FSVGameData& Data = FSVGameData::Get();
	if (!Choices.IsEmpty() || SolarVoid::PlayerRules::AbilitySlotsAt(Data, Attributes.Level(Data)) <= Abilities.Num())
	{
		return;
	}
	TArray<FName> Owned;
	for (const FSVAbilitySlot& Slot : Abilities)
	{
		Owned.Add(Slot.Id);
	}
	const uint64 Seed = SolarVoid::Seed::Combine(FCrc::StrCrc32(*PlayerKey), uint64(Abilities.Num()) + 0xab11ull);
	Choices = SolarVoid::PlayerRules::RollAbilityChoices(Data, Owned, Seed);
	if (!Choices.IsEmpty())
	{
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVAbilitySlot: %s unlocked a slot at level %d"), *PlayerKey, Attributes.Level(Data));
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Weapons

const FSVWeaponDef* ASVCharacter::EquippedWeapon(FSVItemStack** OutStack)
{
	const FSVGameData& Data = FSVGameData::Get();
	// M6.3: of several of the same weapon, the first that is not broken is the one in hand.
	const int32 Index = Inventory.FindUsable(Data, Equipped);
	if (Index == INDEX_NONE)
	{
		return nullptr;
	}
	const FSVItemDef* Item = Data.Items.Find(Equipped);
	if (!Item || Item->Kind != ESVItemKind::Weapon)
	{
		return nullptr;
	}
	if (OutStack)
	{
		*OutStack = &Inventory.Stacks[Index];
	}
	return Data.Weapons.Find(Item->Weapon);
}

void ASVCharacter::RequestAttack()
{
	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		FVector Origin;
		FRotator Rotation;
		PC->GetPlayerViewPoint(Origin, Rotation);
		ServerAttack(Origin, Rotation.Vector());
	}
}

void ASVCharacter::ServerAttack_Implementation(FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction)
{
	if (!ConsumeRequest())
	{
		return;
	}
	CancelCraft(TEXT("Crafting stopped")); // M6.4: attacking stops a craft
	if (IsDriving() || ActiveDrone)
	{
		ClientNotice(IsDriving() ? TEXT("You cannot fight while driving") : TEXT("You cannot fight while flying the drone"));
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FSVItemStack* Stack = nullptr;
	const FSVWeaponDef* Weapon = EquippedWeapon(&Stack);
	if (!Weapon || !Stack)
	{
		Refuse(TEXT("attacked with no weapon in hand"));
		return;
	}
	const FVector Dir = FVector(Direction).GetSafeNormal();
	if (Dir.IsNearlyZero())
	{
		Refuse(TEXT("attacked in no direction"));
		return;
	}
	const double Now = ServerNow();
	if (IsFarsightActive())
	{
		return;
	}
	// M6.3: a broken weapon cannot be used until it is repaired.
	if (Data.IsBroken(*Stack))
	{
		ClientNotice(FString::Printf(TEXT("Your %s is broken"), *Data.Items.Find(Stack->Item)->Name.ToLower()));
		return;
	}
	// Rate: never faster than the weapon allows (with a little tolerance for network jitter). Overclock raises it.
	const double MinGap = (1.0 / (Weapon->RatePerS * SpeedBonus())) * (1.0 - Data.Weapons.RateTolerance);
	if (!AttackClock.TryAttack(Now, MinGap, Data.Weapons.RateJitterS))
	{
		Refuse(TEXT("attacked faster than the weapon allows"));
		return;
	}
	// The attack starts at this body's eyes, wherever the client claims.
	FVector From = Origin;
	if (FVector::Dist(From, EyeLocation()) > Data.Player.AimOriginToleranceCm)
	{
		Refuse(FString::Printf(TEXT("claimed an aim origin %.1f m from its eyes (the eyes are used)"), FVector::Dist(From, EyeLocation()) / CmPerM));
		From = EyeLocation();
	}
	if (Weapon->Kind == ESVWeaponKind::Melee)
	{
		if (!SolarVoid::PlayerRules::SpendStamina(Data, Vitals, Weapon->Stamina * SkillReduction(SkillMelee, TEXT("melee_stamina"))))
		{
			ClientNotice(TEXT("Too tired to swing"));
			return;
		}
		LastAttackAt = Now;
		Stack->Wear += 1;
		const FName Item = Stack->Item;
		MeleeAttack(*Weapon, From, Dir);
		if (Data.IsBroken(*Stack))
		{
			ClientNotice(FString::Printf(TEXT("Your %s broke"), *Data.Items.Find(Item)->Name.ToLower()));
		}
		PublishInventory();
	}
	else if (Weapon->Kind == ESVWeaponKind::Bow)
	{
		// A bow draws one arrow from the inventory per shot (no magazine).
		if (Inventory.Count(Weapon->Ammo) <= 0)
		{
			ClientNotice(TEXT("No arrows"));
			return;
		}
		LastAttackAt = Now;
		const FName Item = Stack->Item;
		Stack->Wear += 1;
		const bool bBroke = Data.IsBroken(*Stack);
		// Removing the arrow can reorder stacks: the weapon is found again inside FireAttack's caller only through Item.
		FireAttack(*Weapon, *Stack, From, Dir);
		Inventory.Remove(Weapon->Ammo, 1);
		if (bBroke)
		{
			ClientNotice(FString::Printf(TEXT("Your %s broke"), *Data.Items.Find(Item)->Name.ToLower()));
		}
		PublishInventory();
	}
	else
	{
		if (ReloadUntil > Now)
		{
			return;
		}
		if (Stack->Loaded <= 0)
		{
			ClientNotice(TEXT("Empty - press R to reload"));
			return;
		}
		LastAttackAt = Now;
		Stack->Loaded -= 1;
		Stack->Wear += 1;
		if (Data.IsBroken(*Stack))
		{
			ClientNotice(FString::Printf(TEXT("Your %s broke"), *Data.Items.Find(Stack->Item)->Name.ToLower()));
		}
		FireAttack(*Weapon, *Stack, From, Dir);
	}
	PublishToOwner();
}

void ASVCharacter::MeleeAttack(const FSVWeaponDef& Weapon, const FVector& Origin, const FVector& Direction)
{
	const FSVGameData& Data = FSVGameData::Get();
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVMelee), false, this);
	if (SeatVehicle) { Params.AddIgnoredActor(SeatVehicle); }
	TArray<FHitResult> Hits;
	GetWorld()->SweepMultiByObjectType(Hits, Origin, Origin + Direction * Weapon.RangeM * CmPerM, FQuat::Identity, Objects, FCollisionShape::MakeSphere(25.0f), Params);
	Hits.Sort([](const FHitResult& A, const FHitResult& B) { return A.Distance < B.Distance; });
	AActor* Target = nullptr;
	FVector Where = FVector::ZeroVector;
	const FHitResult* Struck = nullptr;
	for (const FHitResult& Hit : Hits)
	{
		AActor* Actor = Hit.GetActor();
		const ISVHittable* Hittable = Cast<ISVHittable>(Actor);
		// Players too (M4): whether a hit on a player does damage is the game mode's call (GAME_SPEC 10.1).
		// Structures too (M5): only their breakable parts, never the ground under them.
		if (Hittable && Hittable->SVIsAlive() && Hittable->SVIsHittablePart(Hit.GetComponent(), Hit.Item))
		{
			Target = Actor;
			Where = Hit.ImpactPoint;
			Struck = &Hit;
			break;
		}
		if (Hit.Component.IsValid() && Hit.Component->GetCollisionObjectType() == ECC_WorldStatic)
		{
			break;
		}
	}
	MakeNoise(Weapon.NoiseM);
	USVCueSubsystem::Send(this, SolarVoid::Cues::FireMelee, Origin + Direction * 60.0);
	if (UE_LOG_ACTIVE(LogSolarVoidPlayer, Verbose))
	{
		FString Others;
		for (TActorIterator<ASVCharacter> It(GetWorld()); It; ++It)
		{
			if (*It != this)
			{
				const UObject* OtherBase = It->GetMovementBaseObject();
				Others += FString::Printf(TEXT(" %s@%s(%.0f cm, on %s, mode %d)"), *It->GetPlayerKey().Left(5), *It->GetActorLocation().ToCompactString(), FVector::Dist(It->GetActorLocation(), Origin),
					OtherBase ? *OtherBase->GetFullName() : TEXT("nothing"), It->GetCharacterMovement() ? (int32)It->GetCharacterMovement()->MovementMode : -1);
			}
		}
		UE_LOG(LogSolarVoidPlayer, Verbose, TEXT("SVSwing: %s from %s dir %s range %.1f m: %d contact(s), first %s, target %s; others:%s"), *PlayerKey,
			*Origin.ToCompactString(), *Direction.ToCompactString(), Weapon.RangeM, Hits.Num(),
			Hits.Num() > 0 && Hits[0].GetActor() ? *Hits[0].GetActor()->GetName() : TEXT("none"), Target ? *Target->GetName() : TEXT("none"), *Others);
	}
	if (!Target)
	{
		return;
	}
	const double Now = ServerNow();
	const ISVHittable* Hittable = Cast<ISVHittable>(Target);
	const bool bRunning = Sprint.IsRunning(Data, Now);
	// Behind: the attacker stands within behind_angle_deg of the target's back.
	const FVector ToTarget = (Target->GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
	const bool bBehind = FVector::DotProduct(Target->GetActorForwardVector().GetSafeNormal2D(), ToTarget) >= FMath::Cos(FMath::DegreesToRadians(Data.Weapons.BehindAngleDeg * 0.5));
	const bool bUnaware = !Hittable->SVIsHunting(GetController());
	double Damage = Weapon.Damage * SolarVoid::PlayerRules::MeleeDamageMultiplier(Data, Attributes) * SkillBonus(SkillMelee, TEXT("melee_damage"));
	{
		const int32 InHand = Inventory.FindUsable(Data, Equipped);
		Damage *= Inventory.Stacks.IsValidIndex(InHand) ? Data.DamageMultiplier(Inventory.Stacks[InHand]) : 1.0; // M6.4 damage upgrades
	}
	ESVHitMethod Method = ESVHitMethod::Melee;
	if (Weapon.BehindMultiplier > 1.0 && bBehind && bUnaware && !bRunning)
	{
		Method = ESVHitMethod::StealthKill;
		Damage *= Weapon.BehindMultiplier;
	}
	else if (bRunning)
	{
		Method = ESVHitMethod::MeleeRunning;
	}
	LandHit(Target, Where, Damage, Method, Weapon.StaggerS, Struck);
}

void ASVCharacter::FireAttack(const FSVWeaponDef& Weapon, FSVItemStack& Stack, const FVector& Origin, const FVector& Direction)
{
	// The caller has taken the round (magazine or arrow) and the wear. Pellets (shotgun) are traced one by one; those that
	// land on the same thing count as one hit of their summed damage (GAME_SPEC 8: 9 x 12).
	const FSVGameData& Data = FSVGameData::Get();
	double Spread = Weapon.SpreadDeg * SolarVoid::PlayerRules::AimMultiplier(Data, Attributes) * SkillReduction(SkillFirearms, TEXT("firearms_spread"));
	if (SolarVoid::PlayerRules::HasTremor(Data, Vitals))
	{
		Spread += Data.Player.TremorAimSpreadDeg;
	}
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVShot), false, this);
	if (SeatVehicle) { Params.AddIgnoredActor(SeatVehicle); }
	struct FStruck
	{
		TWeakObjectPtr<AActor> Actor;
		FHitResult Hit;
		double Damage = 0.0;
	};
	TArray<FStruck> Struck;
	for (int32 P = 0; P < FMath::Max(1, Weapon.Pellets); ++P)
	{
		const FVector Shot = Spread > 0.0 ? FMath::VRandCone(Direction, float(FMath::DegreesToRadians(Spread * 0.5))) : Direction;
		FHitResult Hit;
		if (!GetWorld()->LineTraceSingleByObjectType(Hit, Origin, Origin + Shot * Weapon.RangeM * CmPerM, Objects, Params))
		{
			continue;
		}
		AActor* Actor = Hit.GetActor();
		const ISVHittable* Hittable = Cast<ISVHittable>(Actor);
		if (!Hittable || !Hittable->SVIsAlive() || !Hittable->SVIsHittablePart(Hit.GetComponent(), Hit.Item))
		{
			continue;
		}
		// Structures: each piece is its own target; everything else: one hit per body, weak point if any pellet found it.
		FStruck* Same = Struck.FindByPredicate([&](const FStruck& S) { return S.Actor.Get() == Actor && S.Hit.GetComponent() == Hit.GetComponent() && S.Hit.Item == Hit.Item; });
		if (!Same)
		{
			Same = &Struck.AddDefaulted_GetRef();
			Same->Actor = Actor;
			Same->Hit = Hit;
		}
		else if (Hit.ImpactPoint.Z > Same->Hit.ImpactPoint.Z)
		{
			Same->Hit = Hit;
		}
		Same->Damage += Weapon.Damage * Data.DamageMultiplier(Stack); // M6.4 damage upgrades
	}
	MakeNoise(Weapon.NoiseM);
	USVCueSubsystem::Send(this, Weapon.Kind == ESVWeaponKind::Bow ? SolarVoid::Cues::FireBow : SolarVoid::Cues::FireGun, Origin + Direction * 60.0);
	PublishInventory();
	const bool bMoving = GetVelocity().Size2D() > Data.Weapons.MovingShotSpeedMps * CmPerM;
	const ESVHitMethod Method = Weapon.Kind == ESVWeaponKind::Bow ? ESVHitMethod::Bow : bMoving ? ESVHitMethod::FirearmMoving : ESVHitMethod::FirearmStanding;
	for (const FStruck& S : Struck)
	{
		if (AActor* Actor = S.Actor.Get())
		{
			LandHit(Actor, S.Hit.ImpactPoint, S.Damage, Method, 0.0, &S.Hit);
		}
	}
}

void ASVCharacter::LandHit(AActor* Target, const FVector& Where, double Damage, ESVHitMethod Method, double StaggerS, const FHitResult* Struck)
{
	ISVHittable* Hittable = Cast<ISVHittable>(Target);
	if (!Hittable)
	{
		return;
	}
	if (ASVCharacter* Victim = Cast<ASVCharacter>(Target))
	{
		// GAME_SPEC 10.1: inside Anchors a hit may only flag, or start a fight, and do no damage.
		if (!Victim->IsLoaded() || !Services || !Services->ResolvePlayerHit || !Services->ResolvePlayerHit(*this, *Victim, true))
		{
			UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVHit: %s %s 0.0 (no damage) on %s"), *PlayerKey, *HitMethodName(Method).ToString(), *Victim->GetPlayerKey());
			return;
		}
	}
	FSVHit Hit;
	Hit.Damage = Damage;
	Hit.Method = Method;
	Hit.bWeakPoint = Where.Z >= Hittable->SVWeakPointZ();
	Hit.StaggerS = StaggerS;
	Hit.Location = Where;
	Hit.Instigator = GetController();
	Hit.InstigatorKey = PlayerKey;
	Hit.Cause = FString::Printf(TEXT("Killed by %s"), *GetLabelText());
	if (Struck)
	{
		Hit.Component = Struck->GetComponent();
		Hit.Item = Struck->Item;
	}
	const bool bFirearm = Method == ESVHitMethod::FirearmMoving || Method == ESVHitMethod::FirearmStanding || Method == ESVHitMethod::Bow;
	Hit.StructureSource = bFirearm ? FName(TEXT("firearm")) : FName(TEXT("melee"));
	const bool bEcho = Hittable->SVIsEcho();
	USVCueSubsystem::Send(this, bEcho ? SolarVoid::Cues::HitEcho : Target->IsA<APawn>() ? SolarVoid::Cues::HitBody : SolarVoid::Cues::HitStructure, Where);
	Hittable->SVApplyHit(Hit);
	// Skills grow through use on Echoes only (players and people cannot be farmed), GAME_SPEC 7.4. Bows train Firearms.
	if (bEcho)
	{
		const uint32 Key = KeyOf(Target);
		if (bFirearm) { ServerSkillGain(SkillFirearms, TEXT("firearms_hit"), Key); }
		else if (Method == ESVHitMethod::StealthKill) { ServerSkillGain(SkillStealth, TEXT("stealth_hit"), Key); ServerSkillGain(SkillMelee, TEXT("melee_hit"), Key); }
		else if (Method == ESVHitMethod::Melee || Method == ESVHitMethod::MeleeRunning) { ServerSkillGain(SkillMelee, TEXT("melee_hit"), Key); }
	}
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVHit: %s %s %.1f%s on %s"), *PlayerKey, *HitMethodName(Method).ToString(), Damage, Hit.bWeakPoint ? TEXT(" weak point") : TEXT(""), *Target->GetName());
	ClientHitConfirm(Hit.bWeakPoint, !Hittable->SVIsAlive());
}

void ASVCharacter::MakeNoise(double RadiusM)
{
	if (ServerNow() < HushUntil || RadiusM <= 0.0 || !Services || !Services->ReportNoise)
	{
		return;
	}
	Services->ReportNoise(GetActorLocation(), RadiusM * CmPerM, this);
}

void ASVCharacter::RequestReload()
{
	ServerReload();
}

void ASVCharacter::ServerReload_Implementation()
{
	if (!ConsumeRequest())
	{
		return;
	}
	FSVItemStack* Stack = nullptr;
	const FSVWeaponDef* Weapon = EquippedWeapon(&Stack);
	const double Now = ServerNow();
	if (!Weapon || !Stack || Weapon->Kind != ESVWeaponKind::Firearm || ReloadUntil > Now || Stack->Loaded >= Weapon->Magazine)
	{
		return;
	}
	if (Inventory.Count(Weapon->Ammo) <= 0)
	{
		ClientNotice(TEXT("No ammunition"));
		return;
	}
	// Firearms skill shortens reloads; Overclock speeds them up (GAME_SPEC 7.3, 7.4).
	const double ReloadS = Weapon->ReloadS * SkillReduction(SkillFirearms, TEXT("firearms_reload")) / SpeedBonus();
	ReloadUntil = float(Now + ReloadS);
	GetWorldTimerManager().SetTimer(ReloadTimer, this, &ASVCharacter::FinishReload, float(ReloadS), false);
}

void ASVCharacter::FinishReload()
{
	ReloadUntil = 0.0f;
	FSVItemStack* Stack = nullptr;
	const FSVWeaponDef* Weapon = EquippedWeapon(&Stack);
	if (!Weapon || !Stack || Weapon->Kind != ESVWeaponKind::Firearm || bDead)
	{
		return;
	}
	const FName WeaponItem = Stack->Item;
	const int32 Want = Weapon->Magazine - Stack->Loaded;
	// Removing the rounds can reorder stacks; find the weapon again afterwards.
	const int32 Took = Inventory.Remove(Weapon->Ammo, Want);
	const int32 Index = Inventory.FindUsable(FSVGameData::Get(), WeaponItem);
	if (Index != INDEX_NONE)
	{
		Inventory.Stacks[Index].Loaded += Took;
	}
	PublishInventory();
}

void ASVCharacter::RequestEquip(FName Item)
{
	ServerEquip(Item);
}

void ASVCharacter::ServerEquip_Implementation(FName Item)
{
	if (!ConsumeRequest())
	{
		return;
	}
	if (Item.IsNone())
	{
		Equipped = NAME_None;
	}
	else
	{
		const FSVItemDef* Def = FSVGameData::Get().Items.Find(Item);
		if (!Def || Def->Kind != ESVItemKind::Weapon || Inventory.Find(Item) == INDEX_NONE)
		{
			Refuse(FString::Printf(TEXT("tried to equip %s, which it does not carry"), *Item.ToString().Left(64)));
			return;
		}
		Equipped = Item;
	}
	ReloadUntil = 0.0f;
	GetWorldTimerManager().ClearTimer(ReloadTimer);
}

// ---------------------------------------------------------------------------------------------------------------------
// Items, interaction and the bank

void ASVCharacter::RequestUseItem(FName Item)
{
	ServerUseItem(Item);
}

void ASVCharacter::ServerUseItem_Implementation(FName Item)
{
	if (!ConsumeRequest())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVItemDef* Def = Data.Items.Find(Item);
	if (!Def || Inventory.Count(Item) <= 0)
	{
		Refuse(FString::Printf(TEXT("tried to use %s, which it does not carry"), *Item.ToString().Left(64)));
		return;
	}
	switch (Def->Kind)
	{
	case ESVItemKind::Catalyst:
		Inventory.Remove(Item, 1);
		SolarVoid::PlayerRules::UseCatalyst(Data, Vitals);
		break;
	case ESVItemKind::Food:
		Inventory.Remove(Item, 1);
		Vitals.Hunger = FMath::Min(Data.Player.Survival.HungerMax, Vitals.Hunger + Def->Restores);
		break;
	case ESVItemKind::Drink:
		Inventory.Remove(Item, 1);
		Vitals.Thirst = FMath::Min(Data.Player.Survival.ThirstMax, Vitals.Thirst + Def->Restores);
		break;
	case ESVItemKind::Explosive:
		// The game mode places it where this body looks and takes the item (GAME_SPEC 9.2).
		if (!Services || !Services->PlaceExplosive || !Services->PlaceExplosive(*this, *Def, EyeLocation(), GetBaseAimRotation().Vector()))
		{
			return;
		}
		break;
	default:
		Refuse(FString::Printf(TEXT("tried to use %s, which cannot be used"), *Item.ToString()));
		return;
	}
	PublishInventory();
}

AActor* ASVCharacter::FindFocus() const
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC || !FSVGameData::IsGlobalValid())
	{
		return nullptr;
	}
	FVector Origin;
	FRotator Rotation;
	PC->GetPlayerViewPoint(Origin, Rotation);
	const double Reach = FSVGameData::Get().Player.InteractReachM * CmPerM + 100.0;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVFocus), false, this);
	const bool bWorldHit = GetWorld()->LineTraceSingleByChannel(Hit, Origin, Origin + Rotation.Vector() * Reach, ECC_Visibility, Params);
	// M6.6: people are pawns, which the visibility channel passes through: a person in view before anything else is talked to.
	FHitResult PawnHit;
	FCollisionObjectQueryParams Pawns(ECC_Pawn);
	if (GetWorld()->SweepSingleByObjectType(PawnHit, Origin, Origin + Rotation.Vector() * Reach, FQuat::Identity, Pawns, FCollisionShape::MakeSphere(15.0f), Params)
		&& (!bWorldHit || PawnHit.Distance <= Hit.Distance))
	{
		const ISVHittable* Person = Cast<ISVHittable>(PawnHit.GetActor());
		if (Person && !Person->SVTalkName().IsEmpty())
		{
			return PawnHit.GetActor();
		}
	}
	if (!bWorldHit)
	{
		return nullptr;
	}
	AActor* Actor = Hit.GetActor();
	return (Cast<ASVLootContainer>(Actor) || Cast<ASVBank>(Actor) || Cast<ASVVehicle>(Actor)) ? Actor : nullptr;
}

FString ASVCharacter::GetFocusText() const
{
	const AActor* Focus = FindFocus();
	if (const ASVLootContainer* Container = Cast<ASVLootContainer>(Focus))
	{
		const FName Kind = Container->GetObjectKind();
		if (Kind == ASVLootContainer::ChestKind)
		{
			return TEXT("[E] Open chest");
		}
		if (Kind == TEXT("loose_items"))
		{
			return TEXT("[E] Pick up");
		}
		if (Container->IsEmpty())
		{
			return TEXT("Empty");
		}
		return Kind == TEXT("player_body") ? TEXT("[E] Search body") : Kind == TEXT("catalyst_drop") ? TEXT("[E] Take Catalyst") : TEXT("[E] Open box");
	}
	if (Cast<ASVBank>(Focus))
	{
		return TEXT("[E] Use bank");
	}
	if (const ISVHittable* Person = Cast<ISVHittable>(Focus); Person && !Person->SVTalkName().IsEmpty())
	{
		return FString::Printf(TEXT("[E] Talk to %s"), *Person->SVTalkName());
	}
	if (const ASVVehicle* Vehicle = Cast<ASVVehicle>(Focus))
	{
		const FSVVehicleTypeDef* Type = Vehicle->GetType();
		if (!Type)
		{
			return FString();
		}
		if (Vehicle->IsWrecked())
		{
			return FString::Printf(TEXT("Wrecked %s"), *Type->Name.ToLower());
		}
		const int32 Free = Vehicle->FreeSeat();
		if (Free == INDEX_NONE)
		{
			return FString::Printf(TEXT("%s (full)"), *Type->Name);
		}
		return FString::Printf(TEXT("[E] %s %s (fuel %.0f/%.0f L, %.0f%%)"), Free == 0 ? TEXT("Drive") : TEXT("Ride in"), *Type->Name.ToLower(), Vehicle->GetFuel(), Type->TankL,
			100.0 * Vehicle->GetHealth() / Type->Health);
	}
	return FString();
}

void ASVCharacter::RequestInteract()
{
	if (bBankOpen)
	{
		CloseBank();
		return;
	}
	if (TalkView.bOpen)
	{
		CloseTalk(); // M6.6
		return;
	}
	if (SeatVehicle)
	{
		ServerExitVehicle(); // M6.5
		return;
	}
	if (AActor* Focus = FindFocus())
	{
		if (ASVVehicle* Vehicle = Cast<ASVVehicle>(Focus))
		{
			ServerEnterVehicle(Vehicle);
			return;
		}
		if (const ISVHittable* Person = Cast<ISVHittable>(Focus); Person && !Person->SVTalkName().IsEmpty())
		{
			RequestTalk(FSVTalkRequest(), Focus); // M6.6
			return;
		}
		ServerInteract(Focus);
	}
}

void ASVCharacter::ServerInteract_Implementation(AActor* Target)
{
	if (!ConsumeRequest())
	{
		return;
	}
	if (SeatVehicle || ActiveDrone)
	{
		return; // M6.5
	}
	if (!IsValid(Target) || (!Cast<ASVLootContainer>(Target) && !Cast<ASVBank>(Target)))
	{
		Refuse(FString::Printf(TEXT("tried to use %s, which is not a box, body or bank"), IsValid(Target) ? *Target->GetClass()->GetName() : TEXT("nothing")));
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FVector Half = FVector(50.0);
	if (const ASVLootContainer* C = Cast<ASVLootContainer>(Target)) { Half = C->GetHalfExtent(); }
	else if (const ASVBank* B = Cast<ASVBank>(Target)) { Half = B->GetHalfExtent(); }
	// Reach: from the body's centre to the nearest point of the object's box.
	const FVector Centre = Target->GetActorLocation() + FVector(0.0, 0.0, Half.Z);
	const FVector Closest = Centre + (GetActorLocation() - Centre).BoundToBox(-Half, Half);
	if (FVector::Dist(GetActorLocation(), Closest) > Data.Player.InteractReachM * CmPerM + Data.Player.CapsuleHalfHeightCm)
	{
		Refuse(FString::Printf(TEXT("tried to use %s from too far away"), *Target->GetName()));
		return;
	}
	if (ASVLootContainer* Chest = Cast<ASVLootContainer>(Target); Chest && Chest->GetObjectKind() == ASVLootContainer::ChestKind)
	{
		// M5: a built chest opens like the Bank, with its own contents (GAME_SPEC 9.1).
		if (Services && Services->CanOpenChest && !Services->CanOpenChest(*this, *Chest))
		{
			ClientNotice(TEXT("This chest is not yours"));
			return;
		}
		OpenChest = Chest;
		PublishInventory();
		ClientOpenChest(true);
		ClientOpenBank(true);
		return;
	}
	if (ASVLootContainer* Container = Cast<ASVLootContainer>(Target))
	{
		// M6.3 Scavenging (GAME_SPEC 7.4): the first search of a loot box by each player trains it; the box's first search may
		// turn up one more roll from its table (chance grows with the skill).
		if (Container->GetObjectKind() == TEXT("loot_box") && !Container->SearchedBy.Contains(PlayerKey))
		{
			Container->SearchedBy.Add(PlayerKey);
			if (!Container->ExtraRollTable.IsNone())
			{
				const double Chance = Data.Progression.Skills.Effect(TEXT("scavenging_extra_roll")) *
					SolarVoid::SkillRules::Fraction(Data, Skills, SkillScavenging, Attributes.Level(Data));
				FSVRandom Rng(Container->ExtraRollSeed);
				if (Rng.NextUnit() < Chance && Services && Services->ExtraLootRoll && Services->ExtraLootRoll(*Container))
				{
					UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVScavenge: %s found more in a loot box (chance %.2f)"), *PlayerKey, Chance);
				}
				Container->ExtraRollTable = NAME_None;
			}
			ServerSkillGain(SkillScavenging, TEXT("scavenging_container"), KeyOf(Container));
		}
		// M6 (GAME_SPEC 6.3): a spare life is used the moment it is taken; it never goes into the inventory.
		TArray<FSVItemStack>& Stacks = Container->GetContents().Stacks;
		for (int32 I = Stacks.Num() - 1; I >= 0; --I)
		{
			const FSVItemDef* Def = Data.Items.Find(Stacks[I].Item);
			if (!Def || Def->Kind != ESVItemKind::Life)
			{
				continue;
			}
			while (Stacks.IsValidIndex(I) && Stacks[I].Count > 0)
			{
				FString Why;
				if (!Services || !Services->GainLife || !Services->GainLife(*this, Why))
				{
					ClientNotice(Why.IsEmpty() ? FString(TEXT("You cannot take a life now")) : Why);
					UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVLifeTaken: %s left a spare life (%s)"), *PlayerKey, *Why);
					break;
				}
				Stacks[I].Count -= 1;
				UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVLifeTaken: %s took a spare life"), *PlayerKey);
				ClientNotice(TEXT("You gained a life"));
			}
			if (Stacks.IsValidIndex(I) && Stacks[I].Count <= 0)
			{
				Stacks.RemoveAt(I);
			}
		}
		// A life that was refused stays in the drop: set it aside while the rest is moved.
		TArray<FSVItemStack> KeptLives;
		for (int32 I = Stacks.Num() - 1; I >= 0; --I)
		{
			const FSVItemDef* Def = Data.Items.Find(Stacks[I].Item);
			if (Def && Def->Kind == ESVItemKind::Life)
			{
				KeptLives.Add(Stacks[I]);
				Stacks.RemoveAt(I);
			}
		}
		const int32 Moved = FSVInventory::MoveAll(Data, Container->GetContents(), Inventory, Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes));
		Container->GetContents().Stacks.Append(KeptLives);
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVLootTaken: %s took %d item(s) from a %s; %d stack(s) left"), *PlayerKey, Moved,
			*Container->GetObjectKind().ToString(), Container->GetContents().Stacks.Num());
		ClientNotice(Moved > 0 ? FString::Printf(TEXT("Took %d item(s)"), Moved) : Container->GetContents().IsEmpty() ? FString(TEXT("Empty")) : FString(TEXT("Nothing more fits")));
		Container->ServerContentsChanged();
		PublishInventory();
	}
	else if (Cast<ASVBank>(Target))
	{
		OpenChest = nullptr;
		PublishInventory();
		ClientOpenChest(false);
		ClientOpenBank(true);
	}
}

bool ASVCharacter::IsNearBank() const
{
	const double Reach = FSVGameData::Get().Player.InteractReachM * CmPerM + FSVGameData::Get().Player.CapsuleHalfHeightCm;
	for (TActorIterator<ASVBank> It(GetWorld()); It; ++It)
	{
		if (FVector::Dist2D(It->GetActorLocation(), GetActorLocation()) <= Reach + It->GetHalfExtent().Size2D())
		{
			return true;
		}
	}
	return false;
}

void ASVCharacter::RequestBank(ESVBankOp Op, FName Item, int32 Count)
{
	ServerBank(Op, Item, Count, FGuid::NewGuid().ToString(EGuidFormats::Digits));
}

void ASVCharacter::ServerBank_Implementation(ESVBankOp Op, FName Item, int32 Count, const FString& RequestId)
{
	if (!ConsumeRequest())
	{
		return;
	}
	ASVLootContainer* Chest = OpenChest.Get();
	if (Chest)
	{
		const double Reach = FSVGameData::Get().Player.InteractReachM * CmPerM + FSVGameData::Get().Player.CapsuleHalfHeightCm;
		if (FVector::Dist2D(Chest->GetActorLocation(), GetActorLocation()) > Reach + Chest->GetHalfExtent().Size2D() || (Services && Services->CanOpenChest && !Services->CanOpenChest(*this, *Chest)))
		{
			OpenChest = nullptr;
			Refuse(TEXT("used a chest from too far away or without the right"));
			PublishInventory();
			return;
		}
	}
	else if (!IsNearBank())
	{
		Refuse(TEXT("used a bank from too far away"));
		return;
	}
	// One request id moves items at most once (GAME_SPEC 11.4: transfers are atomic and never duplicate).
	if (RequestId.IsEmpty() || RequestId.Len() > 64 || AppliedTransfers.Contains(RequestId))
	{
		Refuse(AppliedTransfers.Contains(RequestId) ? TEXT("repeated a bank transfer that was already made") : TEXT("sent a bank transfer without a valid id"));
		return;
	}
	if (uint8(Op) > uint8(ESVBankOp::Withdraw) || (!Item.IsNone() && !FSVGameData::Get().Items.Find(Item)))
	{
		Refuse(TEXT("sent a malformed bank transfer"));
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FSVInventory& Store = Chest ? Chest->GetContents() : Bank;
	FSVInventory& From = Op == ESVBankOp::Deposit ? Inventory : Store;
	FSVInventory& To = Op == ESVBankOp::Deposit ? Store : Inventory;
	const FSVPieceDef* ChestDef = Data.Building.FirstOfKind(ESVPieceKind::Chest);
	const int32 StoreSlots = Chest ? (ChestDef ? ChestDef->Slots : 0) : -1;
	const int32 ToSlots = Op == ESVBankOp::Deposit ? StoreSlots : Data.Player.Slots;
	const double ToKg = Op == ESVBankOp::Deposit ? -1.0 : SolarVoid::PlayerRules::CarryKg(Data, Attributes);
	const int32 Moved = Item.IsNone() ? FSVInventory::MoveAll(Data, From, To, ToSlots, ToKg)
		: FSVInventory::Move(Data, From, To, Item, Count < 0 ? From.Count(Item) : Count, ToSlots, ToKg);
	AppliedTransfers.Add(RequestId);
	if (AppliedTransfers.Num() > MaxRememberedTransfers)
	{
		AppliedTransfers.RemoveAt(0, AppliedTransfers.Num() - MaxRememberedTransfers);
	}
	if (Chest)
	{
		Chest->ServerContentsChanged();
		if (Services && Services->ChestChanged)
		{
			Services->ChestChanged(*Chest);
		}
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVChest: %s %s %s moved %d; chest holds %d stack(s)"), *PlayerKey, Op == ESVBankOp::Deposit ? TEXT("deposit") : TEXT("withdraw"),
			Item.IsNone() ? TEXT("everything") : *Item.ToString(), Moved, Chest->GetContents().Stacks.Num());
		PublishInventory();
		return;
	}
	BankTransfers += 1;
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVBank: %s %s %s moved %d; bank holds %d Catalyst, carried %d"), *PlayerKey,
		Op == ESVBankOp::Deposit ? TEXT("deposit") : TEXT("withdraw"), Item.IsNone() ? TEXT("everything") : *Item.ToString(), Moved,
		Bank.Count(Data.Items.CatalystItem), Inventory.Count(Data.Items.CatalystItem));
	PublishInventory();
}

void ASVCharacter::ClientOpenBank_Implementation(bool bOpen)
{
	bBankOpen = bOpen;
}

void ASVCharacter::ClientOpenChest_Implementation(bool bOpen)
{
	bChestOpen = bOpen;
}

void ASVCharacter::CloseBank()
{
	if (bBankOpen && bChestOpen)
	{
		ServerCloseStorage();
	}
	bBankOpen = false;
	bChestOpen = false;
}

void ASVCharacter::ServerCloseStorage_Implementation()
{
	if (OpenChest.IsValid())
	{
		OpenChest = nullptr;
		PublishInventory();
	}
}

bool ASVCharacter::ServerTakeItems(const TArray<FSVItemCost>& Items)
{
	TMap<FName, int32> Need;
	for (const FSVItemCost& C : Items)
	{
		Need.FindOrAdd(C.Item) += C.Count;
	}
	for (const TPair<FName, int32>& N : Need)
	{
		if (Inventory.Count(N.Key) < N.Value)
		{
			return false;
		}
	}
	for (const TPair<FName, int32>& N : Need)
	{
		Inventory.Remove(N.Key, N.Value);
	}
	PublishInventory();
	return true;
}

FVector ASVCharacter::CheckedOrigin(const FVector& Origin, const TCHAR* What)
{
	const FSVGameData& Data = FSVGameData::Get();
	if (FVector::Dist(Origin, EyeLocation()) > Data.Player.AimOriginToleranceCm)
	{
		Refuse(FString::Printf(TEXT("claimed a %s origin %.1f m from its eyes (the eyes are used)"), What, FVector::Dist(Origin, EyeLocation()) / CmPerM));
		return EyeLocation();
	}
	return Origin;
}

void ASVCharacter::RequestBuild(FName Piece, double YawDeg)
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return;
	}
	FVector Origin;
	FRotator Rotation;
	PC->GetPlayerViewPoint(Origin, Rotation);
	ServerBuild(Piece, float(YawDeg), Origin, Rotation.Vector());
}

void ASVCharacter::ServerBuild_Implementation(FName Piece, float YawDeg, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction)
{
	if (!ConsumeRequest() || bDead || SeatVehicle || ActiveDrone)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FVector Dir = FVector(Direction).GetSafeNormal();
	if (Dir.IsNearlyZero() || !Data.Building.FindPiece(Piece))
	{
		Refuse(FString::Printf(TEXT("asked to build %s in no direction or an unknown piece"), *Piece.ToString().Left(64)));
		return;
	}
	const FVector Where = BuildAimPoint(CheckedOrigin(Origin, TEXT("build")), Dir);
	if (Services && Services->BuildPiece)
	{
		Services->BuildPiece(*this, Piece, Where, YawDeg);
	}
}

FVector ASVCharacter::BuildAimPoint(const FVector& From, const FVector& Dir) const
{
	// The piece goes where the view meets the world, never further than build_reach_m (the Build rules check reach again).
	const FVector To = From + Dir * FSVGameData::Get().Building.BuildReachM * CmPerM;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVBuildAim), false, this);
	return GetWorld()->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Params) ? Hit.ImpactPoint : To;
}

void ASVCharacter::RequestMoveCore(double YawDeg)
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC || !bMovingCore)
	{
		return;
	}
	FVector Origin;
	FRotator Rotation;
	PC->GetPlayerViewPoint(Origin, Rotation);
	ServerMoveCore(float(YawDeg), Origin, Rotation.Vector());
}

void ASVCharacter::ServerMoveCore_Implementation(float YawDeg, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction)
{
	if (!ConsumeRequest() || bDead)
	{
		return;
	}
	const FVector Dir = FVector(Direction).GetSafeNormal();
	if (Dir.IsNearlyZero())
	{
		Refuse(TEXT("asked to move a Core in no direction"));
		return;
	}
	FString Why;
	if (Services && Services->MoveCore && Services->MoveCore(*this, BuildAimPoint(CheckedOrigin(Origin, TEXT("move core")), Dir), YawDeg, Why))
	{
		ClientCoreMove(false, YawDeg);
		ClientNotice(TEXT("Core moved"));
	}
	else
	{
		ClientNotice(Why); // still moving: the Core stays where it was
	}
}

void ASVCharacter::RequestPlacementCheck(FName Piece, double YawDeg, bool bMoveCore)
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return;
	}
	FVector Origin;
	FRotator Rotation;
	PC->GetPlayerViewPoint(Origin, Rotation);
	ServerCheckPlacement(Piece, float(YawDeg), Origin, Rotation.Vector(), bMoveCore);
}

void ASVCharacter::ServerCheckPlacement_Implementation(FName Piece, float YawDeg, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction, bool bMoveCore)
{
	// A preview, not an action: too-frequent checks are dropped quietly (no request token, never counted as refused).
	const double Now = ServerNow();
	if (!bLoaded || bDead || Now - LastPlacementCheckAt < 0.15 || !Services || !Services->CheckPlacement)
	{
		return;
	}
	LastPlacementCheckAt = Now;
	const FVector Dir = FVector(Direction).GetSafeNormal();
	if (Dir.IsNearlyZero() || FVector::Dist(Origin, EyeLocation()) > 300.0)
	{
		return;
	}
	FString Why;
	const bool bOk = Services->CheckPlacement(*this, Piece, BuildAimPoint(Origin, Dir), YawDeg, bMoveCore, Why);
	ClientPlacementResult(bOk, Why);
}

void ASVCharacter::ClientPlacementResult_Implementation(bool bOk, const FString& Why)
{
	bPlacementOk = bOk;
	PlacementWhy = Why;
	PlacementAt = GetWorld()->GetTimeSeconds();
}

bool ASVCharacter::IsPlacementOk(FString& OutWhy) const
{
	if (GetWorld()->GetTimeSeconds() - PlacementAt > 1.0)
	{
		OutWhy.Reset();
		return false;
	}
	OutWhy = PlacementWhy;
	return bPlacementOk;
}

void ASVCharacter::ClientCoreMove_Implementation(bool bMoving, float YawDeg)
{
	bMovingCore = bMoving;
	CoreMoveYaw = YawDeg;
	PlacementAt = -1000.0;
}

void ASVCharacter::RequestStructure(ESVStructureOp Op)
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return;
	}
	FVector Origin;
	FRotator Rotation;
	PC->GetPlayerViewPoint(Origin, Rotation);
	ServerStructure(Op, Origin, Rotation.Vector());
}

void ASVCharacter::ServerStructure_Implementation(ESVStructureOp Op, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction)
{
	if (!ConsumeRequest() || bDead)
	{
		return;
	}
	const FVector Dir = FVector(Direction).GetSafeNormal();
	if (Dir.IsNearlyZero() || uint8(Op) > uint8(ESVStructureOp::MoveCore))
	{
		Refuse(TEXT("sent a malformed salvage or repair request"));
		return;
	}
	if (Services && Services->StructureOp)
	{
		Services->StructureOp(*this, Op, CheckedOrigin(Origin, TEXT("salvage/repair")), Dir);
	}
}

void ASVCharacter::ClientNotice_Implementation(const FString& Text)
{
	HitText = Text;
	HitTextAt = float(ServerNow());
}

void ASVCharacter::ClientHitConfirm_Implementation(bool bWeakPoint, bool bKilled)
{
	HitText = bKilled ? TEXT("Kill") : bWeakPoint ? TEXT("Weak point") : TEXT("Hit");
	HitTextAt = float(ServerNow());
}

// ---------------------------------------------------------------------------------------------------------------------
// Abilities

void ASVCharacter::RequestAbility(int32 Slot)
{
	ServerUseAbility(Slot);
}

void ASVCharacter::ServerUseAbility_Implementation(int32 Slot)
{
	if (!ConsumeRequest())
	{
		return;
	}
	if (SeatVehicle || ActiveDrone)
	{
		ClientNotice(TEXT("Not now")); // M6.5: abilities that move the body would pull it out of a seat
		return;
	}
	if (!Abilities.IsValidIndex(Slot))
	{
		Refuse(FString::Printf(TEXT("used ability slot %d, which it does not have"), Slot));
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVAbilityDef* Def = Data.Abilities.Find(Abilities[Slot].Id);
	const double Now = ServerNow();
	if (!Def || Now < AbilityReadyAt[Slot])
	{
		return;
	}
	if (Vitals.Stability < Def->Stability)
	{
		ClientNotice(TEXT("Not enough Stability"));
		return;
	}
	const double Power = SolarVoid::PlayerRules::AbilityPower(Data, Attributes, Abilities[Slot].Rank);
	const double Duration = Def->DurationS * (Def->Scales == ESVAbilityScales::Duration ? Power : 1.0);
	const double Amount = Def->Amount * (Def->Scales == ESVAbilityScales::Strength ? Power : 1.0);
	// Blink must find room first: a blink that cannot go anywhere costs nothing.
	if (Def->Id == Blink && !AbilityBlink(Amount))
	{
		ClientNotice(TEXT("No room to blink there"));
		return;
	}
	if (Def->Id == Farsight && GetCharacterMovement()->IsFalling())
	{
		ClientNotice(TEXT("Not while falling"));
		return;
	}
	// Abilities cost Stability, which ties power back to survival (GAME_SPEC 7.3).
	Vitals.Stability -= Def->Stability;
	if (Def->Id == Hush)
	{
		HushUntil = Now + Duration;
	}
	else if (Def->Id == Mend)
	{
		// Medicine heals more and is trained by what Mend can heal (GAME_SPEC 7.4).
		const double Heal = Amount * SkillBonus(SkillMedicine, TEXT("medicine_heal"));
		MendUntil = Now + Duration;
		MendPerS = Heal / FMath::Max(Duration, 0.1);
		const double Missing = SolarVoid::PlayerRules::MaxHealth(Data, Attributes, Vitals.Stability) - Vitals.Health;
		ServerSkillGain(SkillMedicine, TEXT("medicine_per_health"), 0x3e9du, FMath::Clamp(Missing, 0.0, Heal));
	}
	else if (Def->Id == Brace)
	{
		BraceUntil = Now + Duration;
		BraceReduction = FMath::Min(Amount, Data.Progression.MaxDamageReduction);
	}
	else if (Def->Id == Pulse)
	{
		PulseUntil = Now + Duration;
		PulseRadiusCm = Amount * CmPerM;
		NextPulseAt = Now;
		SendPulse();
	}
	else if (Def->Id == Shove)
	{
		const int32 Pushed = AbilityShove(*Def, Amount, Duration);
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVShove: %s pushed %d"), *PlayerKey, Pushed);
	}
	else if (Def->Id == Overclock)
	{
		OverclockUntil = Now + Duration;
		OverclockBonus = Amount;
	}
	else if (Def->Id == Farsight)
	{
		FarsightUntil = float(Now + Duration);
		ReloadUntil = 0.0f;
		GetWorldTimerManager().ClearTimer(ReloadTimer);
		UpdateMovementSpeed();
	}
	else if (Def->Id == Timesense)
	{
		double Seconds = 0.0;
		FString Zone;
		if (Services && Services->ZoneSecondsLeft && Services->ZoneSecondsLeft(GetActorLocation(), Seconds, Zone))
		{
			ClientTimesense(float(Seconds), float(Duration), Zone);
		}
		else
		{
			ClientTimesense(-1.0f, float(Duration), TEXT("This zone has no end"));
		}
	}
	AbilityActiveUntil[Slot] = Now + Duration;
	AbilityReadyAt[Slot] = Now + Def->CooldownS;
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVAbility: %s used %s rank %d (power %.2f)"), *PlayerKey, *Def->Id.ToString(), Abilities[Slot].Rank, Power);
	PublishToOwner();
}

bool ASVCharacter::AbilityBlink(double DistanceM)
{
	// GAME_SPEC 7.3: up to DistanceM in line of sight. The capsule is swept along the aim (never through anything);
	// it lands where the sweep stops, then TeleportTo finds it a free spot (or refuses).
	const APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return false;
	}
	FVector Dir = PC->GetControlRotation().Vector();
	// Aiming into the ground still blinks forward.
	if (Dir.Z < -0.2)
	{
		Dir.Z = -0.2;
		Dir.Normalize();
	}
	const UCapsuleComponent* Capsule = GetCapsuleComponent();
	const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius(), Capsule->GetScaledCapsuleHalfHeight());
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVBlink), false, this);
	// From step height, so small bumps in the ground do not stop it; the body drops to the ground where it lands.
	const FVector Start = GetActorLocation() + FVector(0.0, 0.0, GetCharacterMovement()->MaxStepHeight + 5.0);
	FHitResult Hit;
	const FVector Wanted = Start + Dir * DistanceM * CmPerM;
	const bool bBlocked = GetWorld()->SweepSingleByChannel(Hit, Start, Wanted, FQuat::Identity, ECC_Pawn, Shape, Params);
	const FVector Dest = bBlocked ? Hit.Location : Wanted;
	if (FVector::Dist(Start, Dest) < 100.0)
	{
		return false;
	}
	const FVector From = GetActorLocation();
	if (!TeleportTo(Dest, GetActorRotation(), false, false))
	{
		return false;
	}
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVBlink: %s moved %.1f m (aim pitch %.0f, %s)"), *PlayerKey, FVector::Dist(From, GetActorLocation()) / CmPerM, PC->GetControlRotation().Pitch, bBlocked && Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("clear"));
	LastServerLocation = GetActorLocation();
	return true;
}

int32 ASVCharacter::AbilityShove(const FSVAbilityDef& Def, double PushMps, double StaggerS)
{
	// GAME_SPEC 7.3: knock back targets in a cone in front. Echoes and people are staggered (and notice who did it);
	// players only where a hit on them would count (GAME_SPEC 10.1).
	const APlayerController* PC = Cast<APlayerController>(GetController());
	const FVector Forward = (PC ? PC->GetControlRotation().Vector() : GetActorForwardVector()).GetSafeNormal2D();
	const double CosHalf = FMath::Cos(FMath::DegreesToRadians(Def.ConeDeg * 0.5));
	TArray<FOverlapResult> Overlaps;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVShove), false, this);
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	GetWorld()->OverlapMultiByObjectType(Overlaps, GetActorLocation(), FQuat::Identity, Objects, FCollisionShape::MakeSphere(float(Def.RangeM * CmPerM)), Params);
	TSet<AActor*> Done;
	int32 Pushed = 0;
	for (const FOverlapResult& O : Overlaps)
	{
		ACharacter* Target = Cast<ACharacter>(O.GetActor());
		ISVHittable* Hittable = Cast<ISVHittable>(Target);
		if (!Target || !Hittable || Done.Contains(Target) || !Hittable->SVIsAlive())
		{
			continue;
		}
		Done.Add(Target);
		const FVector To = (Target->GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
		UE_LOG(LogSolarVoidPlayer, VeryVerbose, TEXT("SVShove: %s sees %s at %.1f m, %.0f deg off the aim"), *PlayerKey, *Target->GetName(),
			FVector::Dist2D(Target->GetActorLocation(), GetActorLocation()) / CmPerM, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(To, Forward), -1.0, 1.0))));
		if (FVector::DotProduct(To, Forward) < CosHalf)
		{
			continue;
		}
		if (ASVCharacter* Victim = Cast<ASVCharacter>(Target))
		{
			if (!Victim->IsLoaded() || !Services || !Services->ResolvePlayerHit || !Services->ResolvePlayerHit(*this, *Victim, true))
			{
				continue;
			}
		}
		else
		{
			// A token hit carries the stagger and tells the Echo who pushed it.
			LandHit(Target, Target->GetActorLocation(), 1.0, ESVHitMethod::Ability, StaggerS);
		}
		Target->LaunchCharacter(To * PushMps * CmPerM + FVector(0.0, 0.0, 250.0), true, true);
		Pushed += 1;
	}
	return Pushed;
}

void ASVCharacter::SendPulse()
{
	TArray<FVector> Found;
	if (Services && Services->EchoesNear)
	{
		Services->EchoesNear(GetActorLocation(), PulseRadiusCm, Found);
	}
	TArray<FVector_NetQuantize> Marks;
	for (const FVector& At : Found)
	{
		Marks.Add(At);
		if (Marks.Num() >= 64)
		{
			break;
		}
	}
	ClientPulse(Marks, float(PulseUntil));
	NextPulseAt = ServerNow() + 1.0;
}

void ASVCharacter::ClientPulse_Implementation(const TArray<FVector_NetQuantize>& Marks, float Until)
{
	PulseMarks = Marks;
	PulseShownUntil = Until;
}

void ASVCharacter::ClientTimesense_Implementation(float SecondsLeft, float Duration, const FString& Zone)
{
	TimesenseSecondsAt = SecondsLeft;
	TimesenseReceivedAt = ServerNow();
	TimesenseUntil = TimesenseReceivedAt + Duration;
	TimesenseZone = Zone;
}

bool ASVCharacter::GetTimesense(double& OutSecondsLeft, FString& OutZone) const
{
	const double Now = ServerNow();
	if (Now >= TimesenseUntil)
	{
		return false;
	}
	OutSecondsLeft = TimesenseSecondsAt < 0.0 ? -1.0 : FMath::Max(0.0, TimesenseSecondsAt - (Now - TimesenseReceivedAt));
	OutZone = TimesenseZone;
	return true;
}

void ASVCharacter::RequestChooseAbility(int32 Index)
{
	ServerChooseAbility(Index);
}

void ASVCharacter::ServerChooseAbility_Implementation(int32 Index)
{
	if (!ConsumeRequest())
	{
		return;
	}
	if (!Choices.IsValidIndex(Index))
	{
		Refuse(FString::Printf(TEXT("chose ability %d, which it was not offered"), Index));
		return;
	}
	FSVAbilitySlot Slot;
	Slot.Id = Choices[Index];
	Slot.Rank = 1;
	Abilities.Add(Slot);
	AbilityReadyAt.Add(0.0);
	AbilityActiveUntil.Add(0.0);
	Choices.Reset();
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVAbilityChosen: %s chose %s"), *PlayerKey, *Slot.Id.ToString());
	CheckAbilitySlots();
	PublishToOwner();
}

void ASVCharacter::RequestRankUp(int32 Slot)
{
	ServerRankUp(Slot);
}

void ASVCharacter::ServerRankUp_Implementation(int32 Slot)
{
	if (!ConsumeRequest())
	{
		return;
	}
	if (!Abilities.IsValidIndex(Slot))
	{
		Refuse(FString::Printf(TEXT("ranked up ability slot %d, which it does not have"), Slot));
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const int32 Cost = SolarVoid::PlayerRules::RankUpCost(Data, Abilities[Slot].Rank);
	if (Cost < 0)
	{
		ClientNotice(TEXT("Already at the top rank"));
		return;
	}
	if (Inventory.Count(Data.Items.CatalystItem) < Cost)
	{
		ClientNotice(FString::Printf(TEXT("Needs %d Catalyst"), Cost));
		return;
	}
	Inventory.Remove(Data.Items.CatalystItem, Cost);
	Abilities[Slot].Rank += 1;
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVAbilityRank: %s raised %s to rank %d for %d Catalyst"), *PlayerKey, *Abilities[Slot].Id.ToString(), Abilities[Slot].Rank, Cost);
	PublishInventory();
}

// ---------------------------------------------------------------------------------------------------------------------
// Movement

void ASVCharacter::SetSprinting(bool bWant)
{
	if (bWant == bSprinting)
	{
		return;
	}
	bSprinting = bWant;
	UpdateMovementSpeed();
	ServerSetSprint(bWant);
}

void ASVCharacter::ServerSetSprint_Implementation(bool bWant)
{
	if (bWant && Vitals.Stamina < FSVGameData::Get().Player.Survival.MinStaminaToSprint)
	{
		bSprinting = false;
		return;
	}
	bSprinting = bWant && !bDead;
	UpdateMovementSpeed();
}

double ASVCharacter::GetNoiseRadiusM() const
{
	const FSVGameData& Data = FSVGameData::Get();
	const double Speed = GetVelocity().Size2D();
	if (Speed < 20.0 || GetCharacterMovement()->IsFalling())
	{
		return 0.0;
	}
	for (const FSVNetAbility& Ability : NetAbilities)
	{
		if (Ability.Id == Hush && ServerNow() < Ability.ActiveUntil)
		{
			return 0.0;
		}
	}
	const TCHAR* Type = bIsCrouched ? TEXT("crouch") : Speed > Data.Player.WalkSpeedMps * CmPerM * 1.15 ? TEXT("sprint") : TEXT("walk");
	const double* Radius = Data.Echoes.Sim.NoiseRadiiM.Find(FName(Type));
	const FSVAttributeSet A = AttributesFrom(NetAttributes);
	FSVSkillSet S;
	for (const float V : NetSkills) { S.Values.Add(V); }
	const double Stealth = A.Values.IsEmpty() ? 1.0 : SolarVoid::SkillRules::Reduction(Data, S, SkillStealth, TEXT("stealth_noise"), A.Level(Data));
	return (Radius ? *Radius : 0.0) * (A.Values.IsEmpty() ? 1.0 : SolarVoid::PlayerRules::NoiseMultiplier(Data, A)) * Stealth;
}

// ---------------------------------------------------------------------------------------------------------------------
// Groups and markers (GAME_SPEC 10)

void ASVCharacter::RequestGroup(ESVGroupOp Op, const FString& Name)
{
	ASVCharacter* Target = nullptr;
	if (Op == ESVGroupOp::Invite && Name.IsEmpty())
	{
		// The player in front of the camera.
		if (const APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			FVector Origin;
			FRotator Rotation;
			PC->GetPlayerViewPoint(Origin, Rotation);
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(SVInvite), false, this);
			const double Reach = FSVGameData::Get().Player.InviteReachM * CmPerM;
			if (GetWorld()->SweepSingleByChannel(Hit, Origin, Origin + Rotation.Vector() * Reach, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeSphere(30.0f), Params))
			{
				Target = Cast<ASVCharacter>(Hit.GetActor());
			}
		}
		if (!Target)
		{
			HitText = TEXT("No player in front of you to invite");
			HitTextAt = float(ServerNow());
			return;
		}
	}
	ServerGroup(Op, Name, Target);
}

void ASVCharacter::ServerGroup_Implementation(ESVGroupOp Op, const FString& Name, ASVCharacter* Target)
{
	if (!ConsumeRequest())
	{
		return;
	}
	if (Name.Len() > 64 || uint8(Op) > uint8(ESVGroupOp::Kick))
	{
		Refuse(TEXT("sent a malformed group request"));
		return;
	}
	if (Target)
	{
		// Reach: the client may only name a player that really stands in front of it.
		const double Reach = FSVGameData::Get().Player.InviteReachM * CmPerM + 150.0;
		if (Target == this || !Target->IsLoaded() || Target->IsDead() || FVector::Dist(Target->GetActorLocation(), GetActorLocation()) > Reach)
		{
			Refuse(TEXT("invited a player out of reach"));
			ClientNotice(TEXT("That player is too far away"));
			return;
		}
	}
	if (Services && Services->GroupRequest)
	{
		Services->GroupRequest(*this, Op, Name, Target);
	}
}

void ASVCharacter::RequestMarker()
{
	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		FVector Origin;
		FRotator Rotation;
		PC->GetPlayerViewPoint(Origin, Rotation);
		ServerMarker(Origin, Rotation.Vector());
	}
}

void ASVCharacter::ServerMarker_Implementation(FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction)
{
	if (!ConsumeRequest())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FVector From = Origin;
	if (FVector::Dist(From, EyeLocation()) > Data.Player.AimOriginToleranceCm)
	{
		Refuse(FString::Printf(TEXT("claimed a marker origin %.1f m from its eyes (the eyes are used)"), FVector::Dist(From, EyeLocation()) / CmPerM));
		From = EyeLocation();
	}
	const FVector Dir = FVector(Direction).GetSafeNormal();
	if (Dir.IsNearlyZero())
	{
		Refuse(TEXT("placed a marker in no direction"));
		return;
	}
	// The marker goes where the view meets the world, never further than marker_range_m.
	const FVector To = From + Dir * Data.Player.MarkerRangeM * CmPerM;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVMarker), false, this);
	const FVector Where = GetWorld()->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Params) ? Hit.ImpactPoint : To;
	if (Services && Services->PlaceMarker)
	{
		Services->PlaceMarker(*this, Where);
	}
}

// M6.4 crafting (GAME_SPEC 8, owner rulings): one timed job at a time; the inputs are taken only when it finishes, so a
// cancelled job loses nothing. Every check runs again at the end.
ESVStation ASVCharacter::StationHere() const
{
	return Services && Services->StationNear ? Services->StationNear(*this) : ESVStation::Hand;
}

void ASVCharacter::StartCraftJob(uint8 Kind, double Seconds, const FString& What)
{
	CraftKind = Kind;
	CraftFrom = GetActorLocation();
	CraftUntil = ServerNow() + Seconds;
	NetCraft.Kind = Kind;
	NetCraft.What = What;
	NetCraft.Until = float(CraftUntil);
	NetCraft.Seconds = float(Seconds);
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVCraft: %s started %s (%.1f s)"), *PlayerKey, *What, Seconds);
}

void ASVCharacter::CancelCraft(const FString& Why)
{
	if (CraftKind == 0)
	{
		return;
	}
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVCraft: %s cancelled %s: %s"), *PlayerKey, *NetCraft.What, *Why);
	CraftKind = 0;
	NetCraft = FSVNetCraft();
	ClientNotice(Why);
}

void ASVCharacter::ServerCraft_Implementation(FName Recipe)
{
	if (!ConsumeRequest() || bDead || !bLoaded)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVRecipeDef* Def = Data.Recipes.Find(Recipe);
	if (!Def)
	{
		Refuse(FString::Printf(TEXT("asked for recipe %s, which does not exist"), *Recipe.ToString()));
		return;
	}
	if (CraftKind != 0)
	{
		ClientNotice(TEXT("Already crafting"));
		return;
	}
	FString Why;
	if (!SolarVoid::Crafting::CanCraft(Data, Inventory, *Def, StationHere(), Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes), Why))
	{
		ClientNotice(Why);
		return;
	}
	CraftRecipe = Recipe;
	const FSVItemDef* Out = Data.Items.Find(Def->Output);
	const FString What = Def->Count > 1 ? FString::Printf(TEXT("%d %s"), Def->Count, Out ? *Out->Name : *Def->Output.ToString()) : (Out ? Out->Name : Def->Output.ToString());
	StartCraftJob(1, SolarVoid::Crafting::CraftSeconds(*Def, SkillReduction(TEXT("crafting"), TEXT("crafting_time"))), What);
}

void ASVCharacter::ServerRepairItem_Implementation(int32 Slot)
{
	if (!ConsumeRequest() || bDead || !bLoaded)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	if (CraftKind != 0)
	{
		ClientNotice(TEXT("Already crafting"));
		return;
	}
	if (!Inventory.Stacks.IsValidIndex(Slot))
	{
		Refuse(TEXT("asked to repair a slot it does not have"));
		return;
	}
	FString Why;
	if (!SolarVoid::Crafting::CanRepair(Data, Inventory, Slot, StationHere(), Why))
	{
		ClientNotice(Why);
		return;
	}
	CraftSlot = Slot;
	CraftItem = Inventory.Stacks[Slot].Item;
	const FSVItemDef* Def = Data.Items.Find(CraftItem);
	StartCraftJob(2, Data.Recipes.RepairTimeS * SkillReduction(TEXT("crafting"), TEXT("crafting_time")), FString::Printf(TEXT("repairing your %s"), Def ? *Def->Name : *CraftItem.ToString()));
}

void ASVCharacter::ServerUpgradeItem_Implementation(FName Upgrade, int32 Slot)
{
	if (!ConsumeRequest() || bDead || !bLoaded)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	if (CraftKind != 0)
	{
		ClientNotice(TEXT("Already crafting"));
		return;
	}
	if (!Inventory.Stacks.IsValidIndex(Slot) || !Data.Items.Find(Upgrade))
	{
		Refuse(TEXT("asked to upgrade a slot it does not have or with no such item"));
		return;
	}
	FString Why;
	if (!SolarVoid::Crafting::CanUpgrade(Data, Inventory, Upgrade, Slot, StationHere(), Why))
	{
		ClientNotice(Why);
		return;
	}
	CraftSlot = Slot;
	CraftItem = Inventory.Stacks[Slot].Item;
	CraftUpgrade = Upgrade;
	const FSVItemDef* Def = Data.Items.Find(CraftItem);
	StartCraftJob(3, Data.Recipes.UpgradeTimeS * SkillReduction(TEXT("crafting"), TEXT("crafting_time")),
		FString::Printf(TEXT("%s on your %s"), *Data.Items.Find(Upgrade)->Name, Def ? *Def->Name : *CraftItem.ToString()));
}

void ASVCharacter::ServerCancelCraft_Implementation()
{
	if (ConsumeRequest())
	{
		CancelCraft(TEXT("Crafting stopped"));
	}
}

void ASVCharacter::FinishCraft()
{
	const FSVGameData& Data = FSVGameData::Get();
	const uint8 Kind = CraftKind;
	const FString What = NetCraft.What;
	CraftKind = 0;
	NetCraft = FSVNetCraft();
	if (bDead)
	{
		return;
	}
	if (Kind >= uint8(ESVVehicleJob::PourCan))
	{
		FinishVehicleJob(Kind); // M6.5
		return;
	}
	const ESVStation Station = StationHere();
	FString Why;
	bool bDone = false;
	uint32 Key = 0;
	if (Kind == 1)
	{
		const FSVRecipeDef* Def = Data.Recipes.Find(CraftRecipe);
		bDone = Def && SolarVoid::Crafting::Craft(Data, Inventory, *Def, Station, Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes), Why);
		Key = GetTypeHash(CraftRecipe);
	}
	else
	{
		// The item must still be in the same slot (it may have been dropped, banked or moved meanwhile).
		if (!Inventory.Stacks.IsValidIndex(CraftSlot) || Inventory.Stacks[CraftSlot].Item != CraftItem)
		{
			Why = TEXT("The item is no longer there");
		}
		else if (Kind == 2)
		{
			bDone = SolarVoid::Crafting::Repair(Data, Inventory, CraftSlot, Station, Why);
		}
		else
		{
			bDone = SolarVoid::Crafting::UpgradeItem(Data, Inventory, CraftUpgrade, CraftSlot, Station, Why);
		}
		Key = HashCombine(GetTypeHash(CraftItem), uint32(Kind) * 7919u + uint32(CraftSlot));
	}
	if (!bDone)
	{
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVCraft: %s could not finish %s: %s"), *PlayerKey, *What, *Why);
		ClientNotice(Why);
		return;
	}
	const double Gained = ServerSkillGain(TEXT("crafting"), TEXT("crafting_item"), Key);
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVCraft: %s finished %s (crafting +%.3f)"), *PlayerKey, *What, Gained);
	ClientNotice(FString::Printf(TEXT("Done: %s"), *What));
	PublishInventory();
}
