#include "SVDrone.h"

#include "Camera/CameraComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UnrealNetwork.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVVehicle.h"
#include "SolarVoidPlayerLog.h"

namespace
{
	constexpr double Cm = 100.0;
	constexpr float Radius = 25.0f;

	double DroneServerSeconds(const UWorld* World)
	{
		const AGameStateBase* GS = World ? World->GetGameState() : nullptr;
		return GS ? GS->GetServerWorldTimeSeconds() : (World ? World->GetTimeSeconds() : 0.0);
	}
}

ASVDrone::ASVDrone()
{
	bReplicates = true;
	SetReplicatingMovement(true);
	PrimaryActorTick.bCanEverTick = true;
	SetNetCullDistanceSquared(FMath::Square(250.0 * Cm));
	SetNetUpdateFrequency(20.0f);
	Sphere = CreateDefaultSubobject<USphereComponent>(TEXT("Sphere"));
	SetRootComponent(Sphere);
	Sphere->InitSphereRadius(Radius);
	// Weapons hit it (they look for pawns); it moves only by teleport, with its own sweeps.
	Sphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Sphere->SetCollisionObjectType(ECC_Pawn);
	Sphere->SetCollisionResponseToAllChannels(ECR_Ignore);
	Sphere->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Sphere->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	Mesh->SetupAttachment(Sphere);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(Sphere);
}

void ASVDrone::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVDrone, Body);
	DOREPLIFETIME(ASVDrone, Battery);
	DOREPLIFETIME(ASVDrone, Health);
}

void ASVDrone::BeginPlay()
{
	Super::BeginPlay();
	if (GetNetMode() == NM_DedicatedServer || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVVisualDef* Visual = FSVGameData::Get().FindVisual(TEXT("drone"));
	UStaticMesh* Asset = Visual ? LoadObject<UStaticMesh>(nullptr, *Visual->Mesh) : nullptr;
	if (Asset)
	{
		Mesh->SetStaticMesh(Asset);
		const FBoxSphereBounds Bounds = Asset->GetBounds();
		const FVector Scale = FVector(Radius, Radius, Radius * 0.5f) / Bounds.BoxExtent.ComponentMax(FVector(1.0));
		Mesh->SetRelativeScale3D(Scale);
		Mesh->SetRelativeLocation(-Bounds.Origin * Scale);
		if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *Visual->Material))
		{
			UMaterialInstanceDynamic* Tinted = UMaterialInstanceDynamic::Create(Base, this);
			Tinted->SetVectorParameterValue(TEXT("Color"), Visual->Color);
			Mesh->SetMaterial(0, Tinted);
		}
	}
}

void ASVDrone::EndPlay(const EEndPlayReason::Type Reason)
{
	// Torn down by the world (server shutting down) while flying: the drone goes back into its item, not lost.
	if (HasAuthority() && !bLanded && Body && Reason != EEndPlayReason::Destroyed)
	{
		Body->ServerDroneGone(Item, false);
	}
	Super::EndPlay(Reason);
}

bool ASVDrone::IsPilotHere() const
{
	return Body && Body->IsLocallyControlled() && GetNetMode() != NM_DedicatedServer;
}

double ASVDrone::GetRangeM() const
{
	return Body ? FVector::Dist2D(GetActorLocation(), Body->GetActorLocation()) / Cm : 0.0;
}

void ASVDrone::PostNetReceiveLocationAndRotation()
{
	// The pilot's client flies it itself; only corrections move it there.
	if (IsPilotHere())
	{
		return;
	}
	Super::PostNetReceiveLocationAndRotation();
}

void ASVDrone::ServerStart(ASVCharacter& InBody, const FSVItemStack& InItem)
{
	const FSVDroneData& D = FSVGameData::Get().Vehicles.Drone;
	Body = &InBody;
	Item = InItem;
	Item.Count = 1;
	Battery = float(InItem.Loaded);
	Health = float(D.Health);
	SetOwner(InBody.GetController());
	LastMoveAt = -1.0;
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVDrone: %s launched a drone at %s (battery %.0f s)"), *InBody.GetPlayerKey(), *GetActorLocation().ToCompactString(), Battery);
}

FVector ASVDrone::GroundBelow(const FVector& At) const
{
	FHitResult Hit;
	FCollisionObjectQueryParams Objects(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVDroneGround), false, this);
	if (GetWorld()->LineTraceSingleByObjectType(Hit, At, At - FVector(0.0, 0.0, 20000.0), Objects, Params))
	{
		return Hit.ImpactPoint;
	}
	return At;
}

void ASVDrone::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVDroneData& D = FSVGameData::Get().Vehicles.Drone;
	if (HasAuthority())
	{
		if (bLanded)
		{
			return;
		}
		Battery = FMath::Max(0.0f, Battery - DeltaSeconds);
		Item.Loaded = FMath::CeilToInt32(Battery);
		const double Now = DroneServerSeconds(GetWorld());
		if (Now >= NextNoiseAt)
		{
			NextNoiseAt = Now + 1.0;
			if (ASVVehicle::OnNoise)
			{
				ASVVehicle::OnNoise(GetActorLocation(), D.NoiseM * Cm, Body);
			}
		}
		if (!Body || !Body->SVIsAlive())
		{
			ServerLand(TEXT("the pilot is gone"));
		}
		else if (Battery <= 0.0f)
		{
			ServerLand(TEXT("the battery is flat"));
		}
		else if (GetRangeM() > D.RangeM)
		{
			ServerLand(FString::Printf(TEXT("out of range: signal lost past %.0f m"), D.RangeM));
		}
		return;
	}
	if (!IsPilotHere())
	{
		return;
	}
	// The pilot flies it: along the view, up and down, never into walls.
	const APlayerController* PC = Cast<APlayerController>(Body->GetController());
	const FRotator View = PC ? PC->GetControlRotation() : GetActorRotation();
	Camera->SetWorldRotation(View);
	const FRotator Yaw(0.0, View.Yaw, 0.0);
	const FVector Flat = Yaw.RotateVector(FVector(LocalInput.X, LocalInput.Y, 0.0)).GetClampedToMaxSize(1.0) * D.SpeedMps * Cm;
	const FVector Velocity = Flat + FVector(0.0, 0.0, FMath::Clamp(LocalInput.Z, -1.0, 1.0) * D.VerticalMps * Cm);
	LocalInput = FVector::ZeroVector;
	FVector Next = GetActorLocation() + Velocity * FMath::Min(DeltaSeconds, 0.1f);
	Next.Z = FMath::Min(Next.Z, Body->GetActorLocation().Z + D.MaxHeightM * Cm);
	FHitResult Hit;
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVDroneSweep), false, this);
	Params.AddIgnoredActor(Body);
	if (GetWorld()->SweepSingleByObjectType(Hit, GetActorLocation(), Next, FQuat::Identity, Objects, FCollisionShape::MakeSphere(Radius), Params))
	{
		Next = Hit.bStartPenetrating ? GetActorLocation() : Hit.Location + Hit.ImpactNormal * 2.0;
	}
	SetActorLocation(Next, false, nullptr, ETeleportType::TeleportPhysics);
	SendAccumulator += DeltaSeconds;
	if (SendAccumulator >= 1.0 / D.SendHz)
	{
		SendAccumulator = 0.0;
		ServerDroneMove(Next);
	}
}

void ASVDrone::ServerDroneMove_Implementation(FVector_NetQuantize10 Location)
{
	if (bLanded || !Body || Body->GetController() != GetOwner())
	{
		return;
	}
	const FSVDroneData& D = FSVGameData::Get().Vehicles.Drone;
	const double Now = DroneServerSeconds(GetWorld());
	if (LastMoveAt < 0.0) { LastMoveAt = Now - 1.0 / D.SendHz; }
	MoveBudgetS = FMath::Min(0.5, MoveBudgetS + (Now - LastMoveAt));
	LastMoveAt = Now;
	const FVector From = GetActorLocation();
	const FVector To = Location;
	const double Allowed = FMath::Sqrt(FMath::Square(D.SpeedMps) + FMath::Square(D.VerticalMps)) * 1.25 * MoveBudgetS + 0.5;
	const double Moved = FVector::Dist(From, To) / Cm;
	FString Why;
	if (Moved > Allowed)
	{
		Why = FString::Printf(TEXT("moved %.1f m in %.2f s"), Moved, MoveBudgetS);
	}
	else if (To.Z > Body->GetActorLocation().Z + D.MaxHeightM * Cm + 50.0)
	{
		Why = TEXT("flew too high");
	}
	else if (Moved > 0.05)
	{
		FHitResult Hit;
		FCollisionObjectQueryParams Objects(ECC_WorldStatic);
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SVDroneCheck), false, this);
		if (GetWorld()->SweepSingleByObjectType(Hit, From, To, FQuat::Identity, Objects, FCollisionShape::MakeSphere(Radius * 0.6f), Params) && !Hit.bStartPenetrating && Hit.Time < 0.9f)
		{
			Why = TEXT("went through a wall");
		}
	}
	if (!Why.IsEmpty())
	{
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVDroneRefused: %s %s; corrected"), *Body->GetPlayerKey(), *Why);
		MoveBudgetS = 0.0;
		ClientDroneCorrect(From);
		return;
	}
	MoveBudgetS = FMath::Max(0.0, MoveBudgetS - Moved / FMath::Max(1.0, D.SpeedMps * 1.25));
	SetActorLocation(To, false, nullptr, ETeleportType::TeleportPhysics);
}

void ASVDrone::ClientDroneCorrect_Implementation(FVector_NetQuantize10 Location)
{
	SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
}

void ASVDrone::ServerLand(const FString& Why)
{
	if (!HasAuthority() || bLanded)
	{
		return;
	}
	bLanded = true;
	const FSVDroneData& D = FSVGameData::Get().Vehicles.Drone;
	const FVector Feet = GroundBelow(GetActorLocation());
	Item.Loaded = FMath::Max(0, FMath::FloorToInt32(Battery));
	const bool bNear = Body && Body->SVIsAlive() && FVector::Dist(Feet, Body->GetActorLocation() - FVector(0.0, 0.0, Body->GetSimpleCollisionHalfHeight())) <= D.PickupReachM * Cm;
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVDrone: %s drone landed at %s, %.0f m from the body (%s); %s"), Body ? *Body->GetPlayerKey() : TEXT("?"), *Feet.ToCompactString(),
		GetRangeM(), *Why, bNear ? TEXT("back in hand") : TEXT("lying on the ground"));
	if (Body)
	{
		Body->ServerDroneGone(Item, !bNear, Feet, Why);
	}
	Destroy();
}

void ASVDrone::SVApplyHit(const FSVHit& Hit)
{
	if (!HasAuthority() || bLanded || Hit.Damage <= 0.0)
	{
		return;
	}
	Health = float(FMath::Max(0.0, Health - Hit.Damage));
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVDrone: %s drone hit for %.1f (%s), health %.0f"), Body ? *Body->GetPlayerKey() : TEXT("?"), Hit.Damage, *Hit.Cause, Health);
	if (Health > 0.0f)
	{
		return;
	}
	bLanded = true;
	const FVector Feet = GroundBelow(GetActorLocation());
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVDrone: %s drone shot down at %s"), Body ? *Body->GetPlayerKey() : TEXT("?"), *Feet.ToCompactString());
	if (Body)
	{
		Body->ServerDroneShotDown(Feet);
	}
	Destroy();
}
