#include "SVVehicle.h"

#include "SVCueSubsystem.h"
#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UnrealNetwork.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SolarVoidPlayerLog.h"

TFunction<void(const FVector& Location, double RadiusCm, AActor* Instigator)> ASVVehicle::OnNoise;
TFunction<bool(ASVCharacter& Driver, ASVCharacter& Victim)> ASVVehicle::CanRunOver;

namespace
{
	constexpr double Cm = 100.0;
	constexpr double Gravity = 981.0;

	double ServerSeconds(const UWorld* World)
	{
		const AGameStateBase* GS = World ? World->GetGameState() : nullptr;
		return GS ? GS->GetServerWorldTimeSeconds() : (World ? World->GetTimeSeconds() : 0.0);
	}
}

ASVVehicle::ASVVehicle()
{
	bReplicates = true;
	SetReplicatingMovement(false);
	PrimaryActorTick.bCanEverTick = true;
	SetNetCullDistanceSquared(FMath::Square(300.0 * Cm));
	SetNetUpdateFrequency(2.0f);
	Hull = CreateDefaultSubobject<UBoxComponent>(TEXT("Hull"));
	SetRootComponent(Hull);
	Hull->SetBoxExtent(FVector(220.0, 95.0, 75.0));
	// A body in the world: pawns walk into it, weapons and the use trace hit it. It moves only by teleport (its own sweeps).
	Hull->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Hull->SetCollisionObjectType(ECC_Pawn);
	Hull->SetCollisionResponseToAllChannels(ECR_Block);
	Hull->SetCanEverAffectNavigation(false);
	Hull->SetMobility(EComponentMobility::Movable);
	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(Hull);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Label = CreateDefaultSubobject<UTextRenderComponent>(TEXT("Label"));
	Label->SetupAttachment(Hull);
	Label->SetHorizontalAlignment(EHTA_Center);
	Label->SetWorldSize(30.0f);
	Label->SetTextRenderColor(FColor(230, 230, 230));
	Label->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ASVVehicle::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVVehicle, TypeId);
	DOREPLIFETIME(ASVVehicle, Health);
	DOREPLIFETIME(ASVVehicle, Fuel);
	DOREPLIFETIME(ASVVehicle, Plates);
	DOREPLIFETIME(ASVVehicle, bWrecked);
	DOREPLIFETIME(ASVVehicle, TrunkCount);
	DOREPLIFETIME(ASVVehicle, Occupants);
	DOREPLIFETIME(ASVVehicle, NetMove);
}

const FSVVehicleTypeDef* ASVVehicle::GetType() const
{
	return FSVGameData::IsGlobalValid() ? FSVGameData::Get().Vehicles.Find(TypeId) : nullptr;
}

FString ASVVehicle::GetDisplayName() const
{
	const FSVVehicleTypeDef* Type = GetType();
	return Type ? Type->Name : TypeId.ToString();
}

FVector ASVVehicle::GetHalfExtent() const
{
	const FSVVehicleTypeDef* Type = GetType();
	// Size is width, length, height; the hull's X runs along the vehicle.
	return Type ? FVector(Type->SizeM.Y, Type->SizeM.X, Type->SizeM.Z) * Cm * 0.5 : Hull->GetUnscaledBoxExtent();
}

int32 ASVVehicle::NumSeats() const
{
	const FSVVehicleTypeDef* Type = GetType();
	return Type ? Type->Seats.Num() : 0;
}

int32 ASVVehicle::SeatOf(const ASVCharacter* Who) const
{
	for (int32 I = 0; I < Occupants.Num(); ++I)
	{
		if (Who && Occupants[I] == Who)
		{
			return I;
		}
	}
	return INDEX_NONE;
}

int32 ASVVehicle::FreeSeat() const
{
	for (int32 I = 0; I < NumSeats(); ++I)
	{
		if (!GetOccupant(I))
		{
			return I;
		}
	}
	return INDEX_NONE;
}

void ASVVehicle::BeginPlay()
{
	Super::BeginPlay();
	ApplyHull();
	ApplyLook();
}

void ASVVehicle::ServerInit(FName InType, double InHealth, double InFuel, int32 InPlates, bool bInWrecked, const TArray<FSVItemStack>& InTrunk)
{
	TypeId = InType;
	const FSVVehicleTypeDef* Type = GetType();
	Health = Type ? float(FMath::Clamp(InHealth, 0.0, Type->Health)) : 0.0f;
	Fuel = Type ? float(FMath::Clamp(InFuel, 0.0, Type->TankL)) : 0.0f;
	Plates = Type ? uint8(FMath::Clamp(InPlates, 0, Type->MaxPlates)) : 0;
	bWrecked = bInWrecked || Health <= 0.0f;
	Trunk = InTrunk;
	TrunkChanged();
	Occupants.SetNum(Type ? Type->Seats.Num() : 0);
	const FRotator R = GetActorRotation();
	NetMove.Location = GetActorLocation();
	NetMove.Yaw = float(R.Yaw);
	NetMove.Pitch = float(R.Pitch);
	NetMove.Roll = float(R.Roll);
	NetMove.Speed = 0.0f;
	ApplyHull();
	ApplyLook();
}

void ASVVehicle::TrunkChanged()
{
	int32 N = 0;
	for (const FSVItemStack& S : Trunk) { N += S.Count; }
	TrunkCount = uint8(FMath::Min(N, 255));
}

void ASVVehicle::ApplyHull()
{
	if (GetType())
	{
		Hull->SetBoxExtent(GetHalfExtent());
	}
}

void ASVVehicle::OnRep_Look()
{
	ApplyHull();
	ApplyLook();
}

void ASVVehicle::ApplyLook()
{
	const FSVVehicleTypeDef* Type = GetType();
	if (!Type || GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FVector Half = GetHalfExtent();
	if (LookType != TypeId)
	{
		LookType = TypeId;
		const FSVVisualDef* Visual = Data.FindVisual(Type->Visual);
		UStaticMesh* Asset = Visual ? LoadObject<UStaticMesh>(nullptr, *Visual->Mesh) : nullptr;
		if (Asset)
		{
			Body->SetStaticMesh(Asset);
			const FBoxSphereBounds Bounds = Asset->GetBounds();
			const FVector Scale = Half / Bounds.BoxExtent.ComponentMax(FVector(1.0));
			Body->SetRelativeScale3D(Scale);
			Body->SetRelativeLocation(-Bounds.Origin * Scale);
			if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *Visual->Material))
			{
				Material = UMaterialInstanceDynamic::Create(Base, this);
				Body->SetMaterial(0, Material);
			}
		}
		Label->SetRelativeLocation(FVector(0.0, 0.0, Half.Z + 40.0));
	}
	if (Material)
	{
		const FSVVisualDef* Own = Data.FindVisual(Type->Visual);
		const FSVVisualDef* Wreck = Data.FindVisual(TEXT("vehicle_wreck"));
		const FSVVisualDef* Plate = Data.FindVisual(TEXT("vehicle_plate"));
		FLinearColor Colour = Own ? Own->Color : FLinearColor::White;
		if (Plate && Type->MaxPlates > 0)
		{
			Colour = FLinearColor::LerpUsingHSV(Colour, Plate->Color, 0.7f * float(Plates) / float(Type->MaxPlates));
		}
		if (bWrecked && Wreck)
		{
			Colour = Wreck->Color;
		}
		Material->SetVectorParameterValue(TEXT("Color"), Colour);
	}
	Label->SetText(FText::FromString(bWrecked ? FString::Printf(TEXT("Wrecked %s"), *Type->Name.ToLower()) : Type->Name));
}

void ASVVehicle::OnRep_Occupants()
{
	// The driver's own client takes over from where the server has it.
	const bool bWas = bLocalDrive;
	const ASVCharacter* Driver = GetDriver();
	bLocalDrive = Driver && Driver->IsLocallyControlled() && GetNetMode() != NM_DedicatedServer && !HasAuthority();
	if (bLocalDrive && !bWas)
	{
		Local = StateFromNet();
		Local.Location = GetActorLocation();
		SendAccumulator = 0.0;
	}
	for (ASVCharacter* C : Occupants)
	{
		if (C)
		{
			C->OnSeatChanged();
		}
	}
}

ASVVehicle::FState ASVVehicle::StateFromNet() const
{
	FState S;
	S.Location = NetMove.Location;
	S.Yaw = NetMove.Yaw;
	S.Pitch = NetMove.Pitch;
	S.Roll = NetMove.Roll;
	S.Speed = NetMove.Speed;
	return S;
}

void ASVVehicle::CollectIgnored(FCollisionQueryParams& Params) const
{
	Params.AddIgnoredActor(this);
	for (const ASVCharacter* C : Occupants)
	{
		if (C) { Params.AddIgnoredActor(C); }
	}
}

bool ASVVehicle::WallBetween(const FVector& From, const FVector& To, double Yaw, FHitResult& OutHit) const
{
	// The server's wall check (the driver's client runs it too, so it never sends a move the server would refuse).
	FCollisionObjectQueryParams Objects(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVVehicleCheck), false);
	CollectIgnored(Params);
	const FVector Half = GetHalfExtent();
	const FCollisionShape Shape = FCollisionShape::MakeBox(FVector(Half.X, Half.Y, Half.Z * 0.4) * 0.8);
	const FVector Lift(0.0, 0.0, Half.Z * 0.5);
	return GetWorld()->SweepSingleByObjectType(OutHit, From + Lift, To + Lift, FRotator(0.0, Yaw, 0.0).Quaternion(), Objects, Shape, Params) && !OutHit.bStartPenetrating
		&& OutHit.Time < 0.9f;
}

bool ASVVehicle::GroundAt(const FVector& At, double& OutZ, double StepUpCm) const
{
	FCollisionObjectQueryParams Objects(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVVehicleGround), false);
	CollectIgnored(Params);
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByObjectType(Hit, At + FVector(0.0, 0.0, StepUpCm), At - FVector(0.0, 0.0, 400.0), Objects, Params))
	{
		OutZ = Hit.ImpactPoint.Z;
		return true;
	}
	return false;
}

void ASVVehicle::Simulate(FState& S, const FSVDriveInput& Input, double Dt) const
{
	const FSVVehicleTypeDef* Type = GetType();
	if (!Type || Dt <= 0.0)
	{
		return;
	}
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	const FVector Half = GetHalfExtent();
	const bool bGrounded = S.VZ == 0.0;
	if (bGrounded)
	{
		S.Speed = SolarVoid::Vehicles::StepSpeed(V, *Type, Plates, S.Speed, Input, Dt, Fuel > 0.0f && !bWrecked, FMath::Sin(FMath::DegreesToRadians(S.Pitch)));
		S.Yaw = FRotator::NormalizeAxis(S.Yaw + SolarVoid::Vehicles::TurnRate(*Type, S.Speed, Input.Steer) * Dt);
	}
	const FVector Start = S.Location;
	const FVector Forward = FRotator(0.0, S.Yaw, 0.0).Vector();
	FVector Delta = Forward * S.Speed * Cm * Dt;

	// Walls and bodies: the hull, raised clear of the ground it stands on, swept along the move; slide along what it meets.
	if (!Delta.IsNearlyZero(0.01))
	{
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		Objects.AddObjectTypesToQuery(ECC_Pawn);
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SVVehicleSweep), false);
		CollectIgnored(Params);
		// People and Echoes do not stop a vehicle: it runs into them (the server's ram deals the damage). Walls and other
		// vehicles do.
		{
			TArray<FOverlapResult> Bodies;
			FCollisionObjectQueryParams PawnsOnly(ECC_Pawn);
			GetWorld()->OverlapMultiByObjectType(Bodies, S.Location, FQuat::Identity, PawnsOnly, FCollisionShape::MakeSphere(float(Half.Size() + Delta.Size() + 50.0)), Params);
			for (const FOverlapResult& O : Bodies)
			{
				if (AActor* Actor = O.GetActor(); Actor && !Cast<ASVVehicle>(Actor))
				{
					Params.AddIgnoredActor(Actor);
				}
			}
		}
		const double Lift = FMath::Min(55.0, Half.Z * 0.6);
		const FCollisionShape Shape = FCollisionShape::MakeBox(FVector(Half.X, Half.Y, Half.Z - Lift * 0.5) * 0.98);
		const FQuat Rot = RotationOf(S).Quaternion();
		const FVector Up = Rot.GetUpVector() * (Lift * 0.5);
		for (int32 Pass = 0; Pass < 2 && !Delta.IsNearlyZero(0.01); ++Pass)
		{
			FHitResult Hit;
			const FVector From = S.Location + Up;
			if (!GetWorld()->SweepSingleByObjectType(Hit, From, From + Delta, Rot, Objects, Shape, Params) || Hit.bStartPenetrating)
			{
				S.Location += Delta;
				break;
			}
			S.Location += Delta * FMath::Max(0.0f, Hit.Time - 0.02f);
			const FVector Normal = FVector(Hit.ImpactNormal.X, Hit.ImpactNormal.Y, 0.0).GetSafeNormal();
			const double Into = FMath::Abs(FVector::DotProduct(Forward * FMath::Sign(S.Speed), -Normal));
			S.Speed *= (1.0 - Into);
			const FVector Rest = Delta * (1.0f - Hit.Time);
			Delta = Rest - Normal * FVector::DotProduct(Rest, Normal);
		}
		// And what the server checks: stop short of it rather than be sent back.
		FHitResult Wall;
		const FVector Before = S.Location;
		if (WallBetween(Start, S.Location, S.Yaw, Wall))
		{
			S.Location = Start + (Before - Start) * FMath::Max(0.0f, Wall.Time - 0.15f);
			S.Speed = 0.0;
		}
	}

	// Wheels: ground under the four corners sets height, pitch and roll; off the ground it falls.
	const FQuat YawQ = FRotator(0.0, S.Yaw, 0.0).Quaternion();
	const FVector Fwd = YawQ.GetForwardVector() * Half.X * 0.8;
	const FVector Right = YawQ.GetRightVector() * Half.Y * 0.8;
	const FVector Base = S.Location - FVector(0.0, 0.0, Half.Z);
	// A wheel climbs what passes under the hull's sweep (kerbs, low rubble) and slopes up to 45 degrees; anything taller
	// is a wall the sweep above already met, never ground to drive up onto (a crate is not a ramp).
	const double StepUp = FMath::Min(55.0, Half.Z * 0.6) + FVector::Dist2D(S.Location, Start) + 5.0;
	double Z[4] = { 0.0, 0.0, 0.0, 0.0 };
	const FVector Corners[4] = { Base + Fwd - Right, Base + Fwd + Right, Base - Fwd - Right, Base - Fwd + Right };
	int32 Found = 0;
	double Sum = 0.0;
	for (int32 I = 0; I < 4; ++I)
	{
		if (GroundAt(Corners[I], Z[I], StepUp)) { ++Found; Sum += Z[I]; }
		else { Z[I] = Base.Z - 400.0; }
	}
	if (Found == 0)
	{
		S.VZ -= Gravity * Dt;
		S.Location.Z += S.VZ * Dt;
		return;
	}
	const double Ground = Sum / Found;
	const double Wanted = Ground + Half.Z + 5.0;
	if (S.Location.Z > Wanted + 15.0)
	{
		S.VZ -= Gravity * Dt;
		S.Location.Z = FMath::Max(Wanted, S.Location.Z + S.VZ * Dt);
		if (S.Location.Z <= Wanted) { S.VZ = 0.0; }
	}
	else
	{
		S.VZ = 0.0;
		S.Location.Z = Wanted;
	}
	if (Found == 4)
	{
		const double Front = (Z[0] + Z[1]) * 0.5;
		const double Back = (Z[2] + Z[3]) * 0.5;
		const double Left = (Z[0] + Z[2]) * 0.5;
		const double RightZ = (Z[1] + Z[3]) * 0.5;
		const double WantPitch = FMath::RadiansToDegrees(FMath::Atan2(Front - Back, Half.X * 1.6));
		const double WantRoll = FMath::RadiansToDegrees(FMath::Atan2(Left - RightZ, Half.Y * 1.6));
		S.Pitch = FMath::FInterpTo(S.Pitch, FMath::Clamp(WantPitch, -40.0, 40.0), Dt, 10.0);
		S.Roll = FMath::FInterpTo(S.Roll, FMath::Clamp(WantRoll, -40.0, 40.0), Dt, 10.0);
	}
}

void ASVVehicle::TickEngineSound(const FSVVehicleTypeDef& Type)
{
	// M6.8: the engine runs while someone drives with fuel; its pitch rises with speed (the artist's loop replaces the tone).
	const bool bRunning = GetDriver() && Fuel > 0.0f && !bWrecked;
	if (bRunning && !bEngineSounding)
	{
		bEngineSounding = true;
		if (USVCueSubsystem* Cues = GetWorld()->GetSubsystem<USVCueSubsystem>())
		{
			EngineAudio = Cues->StartLoop(SolarVoid::Cues::EngineSound(Type.Id), GetRootComponent());
		}
	}
	else if (!bRunning && bEngineSounding)
	{
		bEngineSounding = false;
		if (EngineAudio)
		{
			EngineAudio->Stop();
			EngineAudio->DestroyComponent();
			EngineAudio = nullptr;
		}
	}
	if (EngineAudio)
	{
		const FSVAudioData& A = FSVGameData::Get().Audio;
		const double T = FMath::Clamp(GetVelocity().Size() / Cm / A.EngineSpeedForMaxMps, 0.0, 1.0);
		EngineAudio->SetPitchMultiplier(float(FMath::Lerp(A.EnginePitchMin, A.EnginePitchMax, T)));
	}
}

void ASVVehicle::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const FSVVehicleTypeDef* Type = GetType();
	if (!Type)
	{
		return;
	}
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	if (GetNetMode() != NM_DedicatedServer)
	{
		TickEngineSound(*Type);
	}
	if (HasAuthority())
	{
		// Engine noise while someone drives with fuel in the tank (GAME_SPEC 5.4: vehicle 80 m).
		const double Now = ServerSeconds(GetWorld());
		if (GetDriver() && Fuel > 0.0f && !bWrecked && Now >= NextNoiseAt)
		{
			NextNoiseAt = Now + V.NoiseIntervalS;
			if (OnNoise)
			{
				OnNoise(GetActorLocation(), Type->NoiseM * Cm, GetDriver());
			}
		}
		// Idling burns fuel too.
		if (GetDriver() && Fuel > 0.0f && !bWrecked)
		{
			Fuel = float(FMath::Max(0.0, Fuel - SolarVoid::Vehicles::FuelUsed(*Type, 0.0, DeltaSeconds, true)));
		}
		return;
	}
	if (bLocalDrive)
	{
		Simulate(Local, LocalInput, FMath::Min(double(DeltaSeconds), 0.1));
		SetActorLocationAndRotation(Local.Location, RotationOf(Local), false, nullptr, ETeleportType::TeleportPhysics);
		SendAccumulator += DeltaSeconds;
		if (SendAccumulator >= 1.0 / V.SendHz)
		{
			SendAccumulator = 0.0;
			ServerDriveMove(Local.Location, float(Local.Yaw), float(Local.Pitch), float(Local.Roll), float(Local.Speed));
		}
		return;
	}
	// Everyone else: towards where the server has it, a little ahead by its speed.
	const FVector Target = FVector(NetMove.Location) + FRotator(0.0, NetMove.Yaw, 0.0).Vector() * NetMove.Speed * Cm * 0.05;
	const FRotator TargetRot(NetMove.Pitch, NetMove.Yaw, NetMove.Roll);
	if (!bRenderInit || FVector::Dist(Target, GetActorLocation()) > 800.0)
	{
		bRenderInit = true;
		SetActorLocationAndRotation(Target, TargetRot, false, nullptr, ETeleportType::TeleportPhysics);
		return;
	}
	SetActorLocationAndRotation(FMath::VInterpTo(GetActorLocation(), Target, DeltaSeconds, 12.0f), FMath::RInterpTo(GetActorRotation(), TargetRot, DeltaSeconds, 12.0f), false,
		nullptr, ETeleportType::TeleportPhysics);
}

void ASVVehicle::ServerDriveMove_Implementation(FVector_NetQuantize10 Location, float Yaw, float Pitch, float Roll, float Speed)
{
	ASVCharacter* Driver = GetDriver();
	const FSVVehicleTypeDef* Type = GetType();
	if (!Driver || !Type || bWrecked || Driver->GetController() != GetOwner())
	{
		return;
	}
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	const double Now = ServerSeconds(GetWorld());
	// Moves earn time as real time passes (at most half a second saved up), so a fast sender cannot outrun the clock.
	if (LastMoveAt < 0.0) { LastMoveAt = Now - 1.0 / V.SendHz; }
	MoveBudgetS = FMath::Min(0.5, MoveBudgetS + (Now - LastMoveAt));
	LastMoveAt = Now;
	FState S;
	S.Location = Location;
	S.Yaw = Yaw;
	S.Pitch = FMath::Clamp<double>(Pitch, -45.0, 45.0);
	S.Roll = FMath::Clamp<double>(Roll, -45.0, 45.0);
	S.Speed = FMath::Clamp<double>(Speed, -Type->ReverseMps * V.SpeedTolerance, SolarVoid::Vehicles::MaxSpeed(V, *Type, Plates) * V.SpeedTolerance);
	const FVector From = GetActorLocation();
	const double Moved = FVector::Dist(From, S.Location) / Cm;
	FString Why;
	if (Moved > SolarVoid::Vehicles::AllowedMoveM(V, *Type, Plates, MoveBudgetS))
	{
		Why = FString::Printf(TEXT("moved %.1f m in %.2f s"), Moved, MoveBudgetS);
	}
	else if (Fuel <= 0.0f && S.Speed > NetMove.Speed + 0.5)
	{
		Why = TEXT("sped up with no fuel");
	}
	else if (Moved > 0.05)
	{
		// Never through a wall: the hull, a little smaller, swept from where the server has it.
		FHitResult Hit;
		if (WallBetween(From, S.Location, Yaw, Hit))
		{
			Why = FString::Printf(TEXT("went through %s (%s at %s)"), Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("a wall"),
				Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("?"), *(Hit.ImpactPoint / Cm).ToCompactString());
		}
	}
	if (!Why.IsEmpty())
	{
		++MovesRefused;
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleRefused: %s %s %s; corrected"), *Driver->GetPlayerKey(), *GetName(), *Why);
		MoveBudgetS = 0.0;
		ClientCorrect(From, NetMove.Yaw, 0.0f);
		NetMove.Speed = 0.0f;
		return;
	}
	MoveBudgetS = FMath::Max(0.0, MoveBudgetS - Moved / FMath::Max(1.0, SolarVoid::Vehicles::MaxSpeed(V, *Type, Plates) * V.SpeedTolerance));
	ServerAccept(S, Now);
}

void ASVVehicle::ServerAccept(const FState& S, double Now)
{
	const FSVVehicleTypeDef* Type = GetType();
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	const double Moved = FVector::Dist2D(GetActorLocation(), S.Location) / Cm;
	const double OldSpeed = NetMove.Speed;
	++MovesAccepted;
	SetActorLocationAndRotation(S.Location, RotationOf(S), false, nullptr, ETeleportType::TeleportPhysics);
	NetMove.Location = S.Location;
	NetMove.Yaw = float(S.Yaw);
	NetMove.Pitch = float(S.Pitch);
	NetMove.Roll = float(S.Roll);
	NetMove.Speed = float(S.Speed);
	Fuel = float(FMath::Max(0.0, Fuel - SolarVoid::Vehicles::FuelUsed(*Type, Moved, 0.0, false)));
	// A sudden stop no brakes could make is a crash.
	const double Interval = 1.0 / V.SendHz;
	const double Lost = FMath::Abs(OldSpeed) - FMath::Abs(S.Speed);
	const double Impact = Lost - Type->BrakeMps2 * 1.5 * Interval;
	if (Impact > 0.0)
	{
		const double Damage = SolarVoid::Vehicles::CrashDamage(V, FMath::Abs(OldSpeed) * FMath::Clamp(Impact / FMath::Max(0.1, FMath::Abs(OldSpeed)), 0.0, 1.0));
		if (Damage > 0.0)
		{
			// What it ran into: the server's wall check 1.5 m on along the way it was going.
			FString What = TEXT("nothing found");
			FHitResult Wall;
			const FVector Ahead = S.Location + FRotator(0.0, S.Yaw, 0.0).Vector() * FMath::Sign(OldSpeed) * 150.0;
			if (WallBetween(S.Location, Ahead, S.Yaw, Wall))
			{
				What = FString::Printf(TEXT("%s.%s at %s, normal %s"), Wall.GetActor() ? *Wall.GetActor()->GetName() : TEXT("?"), Wall.GetComponent() ? *Wall.GetComponent()->GetName() : TEXT("?"),
					*Wall.ImpactPoint.ToCompactString(), *Wall.ImpactNormal.ToCompactString());
			}
			UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleCrash: %s at %.1f m/s lost %.1f m/s: %.0f damage (at %s; ahead: %s)"), *GetName(), OldSpeed, Lost, Damage,
				*S.Location.ToCompactString(), *What);
			ServerTakeDamage(Damage, FString::Printf(TEXT("Crashed a %s"), *Type->Name.ToLower()));
		}
	}
	// The ram hits at the speed the vehicle came in with.
	FState RamState = S;
	RamState.Speed = FMath::Abs(OldSpeed) > FMath::Abs(S.Speed) ? OldSpeed : S.Speed;
	ServerRam(RamState);
}

void ASVVehicle::ServerRam(const FState& S)
{
	const FSVVehicleTypeDef* Type = GetType();
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	ASVCharacter* Driver = GetDriver();
	const double Damage = SolarVoid::Vehicles::RamDamage(V, S.Speed);
	if (!Type || !Driver || Damage <= 0.0 || bWrecked)
	{
		return;
	}
	const double Now = ServerSeconds(GetWorld());
	TArray<FOverlapResult> Overlaps;
	FCollisionObjectQueryParams Objects(ECC_Pawn);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVVehicleRam), false);
	CollectIgnored(Params);
	const FVector Half = GetHalfExtent() + FVector(30.0, 15.0, 0.0);
	GetWorld()->OverlapMultiByObjectType(Overlaps, S.Location, RotationOf(S).Quaternion(), Objects, FCollisionShape::MakeBox(Half), Params);
	for (const FOverlapResult& O : Overlaps)
	{
		AActor* Actor = O.GetActor();
		ISVHittable* Target = Cast<ISVHittable>(Actor);
		if (!Target || !Target->SVIsAlive() || Cast<ASVVehicle>(Actor))
		{
			continue;
		}
		if (const double* Last = RammedAt.Find(Actor); Last && Now - *Last < V.RamRepeatS)
		{
			continue;
		}
		if (ASVCharacter* Victim = Cast<ASVCharacter>(Actor))
		{
			if (!CanRunOver || !CanRunOver(*Driver, *Victim))
			{
				continue;
			}
		}
		RammedAt.Add(Actor, Now);
		FSVHit Hit;
		Hit.Damage = Damage;
		Hit.Method = ESVHitMethod::Other;
		Hit.Location = Actor->GetActorLocation();
		Hit.Instigator = Driver->GetController();
		Hit.InstigatorKey = Driver->GetPlayerKey();
		Hit.Cause = FString::Printf(TEXT("Run over by %s"), *Driver->GetLabelText());
		Hit.StructureSource = TEXT("vehicle");
		Target->SVApplyHit(Hit);
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleRam: %s (%s) ran into %s at %.1f m/s: %.0f damage"), *GetName(), *Driver->GetPlayerKey(), *Actor->GetName(), S.Speed, Damage);
		ServerTakeDamage(Damage * V.RamSelfFraction, FString::Printf(TEXT("Ran into something with a %s"), *Type->Name.ToLower()));
	}
}

void ASVVehicle::ClientCorrect_Implementation(FVector_NetQuantize10 Location, float Yaw, float Speed)
{
	Local.Location = Location;
	Local.Yaw = Yaw;
	Local.Speed = Speed;
	Local.VZ = 0.0;
	SetActorLocationAndRotation(Local.Location, RotationOf(Local), false, nullptr, ETeleportType::TeleportPhysics);
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleCorrected: %s back to %s"), *GetName(), *Local.Location.ToCompactString());
}

void ASVVehicle::SVApplyHit(const FSVHit& Hit)
{
	const FSVVehicleTypeDef* Type = GetType();
	if (!HasAuthority() || !Type || bWrecked || Hit.Damage <= 0.0)
	{
		return;
	}
	const double Damage = SolarVoid::Vehicles::DamageTaken(FSVGameData::Get().Vehicles, *Type, Plates, Hit.Damage, Hit.EchoStage, Hit.StructureSource);
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleHit: %s took %.1f (%.1f raw, %s) health %.0f -> %.0f"), *GetName(), Damage, Hit.Damage, *Hit.Cause, Health, FMath::Max(0.0, Health - Damage));
	ServerTakeDamage(Damage, Hit.Cause);
}

void ASVVehicle::ServerTakeDamage(double Amount, const FString& Cause)
{
	if (!HasAuthority() || bWrecked || Amount <= 0.0)
	{
		return;
	}
	Health = float(FMath::Max(0.0, Health - Amount));
	ForceNetUpdate();
	if (Health <= 0.0f)
	{
		Wreck(Cause);
	}
}

void ASVVehicle::Wreck(const FString& Cause)
{
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	bWrecked = true;
	Health = 0.0f;
	NetMove.Speed = 0.0f;
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleWrecked: %s %s at %s (%s)"), *GetName(), *TypeId.ToString(), *GetActorLocation().ToCompactString(), *Cause);
	for (int32 I = 0; I < Occupants.Num(); ++I)
	{
		if (ASVCharacter* C = Occupants[I])
		{
			ServerUnseat(*C, V.DestroyedEjectDamage, FString::Printf(TEXT("Thrown from a wrecked %s"), *GetDisplayName().ToLower()));
		}
	}
	ApplyLook();
	ForceNetUpdate();
}

bool ASVVehicle::ServerSeat(ASVCharacter& Who, int32 Seat)
{
	if (!HasAuthority() || bWrecked || Seat < 0 || Seat >= NumSeats() || GetOccupant(Seat) || SeatOf(&Who) != INDEX_NONE)
	{
		return false;
	}
	const FSVVehicleTypeDef* Type = GetType();
	Occupants.SetNum(NumSeats());
	Occupants[Seat] = &Who;
	const FVector SeatCm = FVector(Type->Seats[Seat].X, Type->Seats[Seat].Y, Type->Seats[Seat].Z) * Cm;
	Who.SitIn(this, Seat, SeatCm);
	if (Seat == 0)
	{
		SetOwner(Who.GetController());
		LastMoveAt = -1.0;
		MoveBudgetS = 0.0;
		NetMove.Speed = 0.0f;
	}
	UpdateDrivenRate();
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleSeat: %s got into %s (%s) seat %d"), *Who.GetPlayerKey(), *GetName(), *TypeId.ToString(), Seat);
	ForceNetUpdate();
	return true;
}

void ASVVehicle::ServerUnseat(ASVCharacter& Who, double Damage, const FString& Cause)
{
	const int32 Seat = SeatOf(&Who);
	if (!HasAuthority() || Seat == INDEX_NONE)
	{
		return;
	}
	const FVector Spot = ExitSpot(Seat);
	Occupants[Seat] = nullptr;
	if (Seat == 0)
	{
		SetOwner(nullptr);
		NetMove.Speed = 0.0f;
	}
	Who.StandUp(Spot);
	UpdateDrivenRate();
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleSeat: %s got out of %s seat %d at %s%s"), *Who.GetPlayerKey(), *GetName(), Seat, *Spot.ToCompactString(),
		Damage > 0.0 ? TEXT(" (thrown out)") : TEXT(""));
	if (Damage > 0.0)
	{
		FSVHit Hit;
		Hit.Damage = Damage;
		Hit.Method = ESVHitMethod::Other;
		Hit.Location = Spot;
		Hit.Cause = Cause;
		Who.SVApplyHit(Hit);
	}
	ForceNetUpdate();
}

void ASVVehicle::UpdateDrivenRate()
{
	SetNetUpdateFrequency(GetDriver() ? float(FSVGameData::Get().Vehicles.SendHz) : 2.0f);
}

FVector ASVVehicle::ExitSpot(int32 Seat) const
{
	const FSVVehicleTypeDef* Type = GetType();
	const FVector Half = GetHalfExtent();
	const FQuat Rot = FRotator(0.0, GetActorRotation().Yaw, 0.0).Quaternion();
	const double SideSign = (Type && Type->Seats.IsValidIndex(Seat) && Type->Seats[Seat].Y > 0.0) ? 1.0 : -1.0;
	const double Along = (Type && Type->Seats.IsValidIndex(Seat)) ? Type->Seats[Seat].X * Cm : 0.0;
	const FVector Center = GetActorLocation();
	const TArray<FVector> Tries = {
		Rot.RotateVector(FVector(Along, SideSign * (Half.Y + 60.0), 0.0)),
		Rot.RotateVector(FVector(Along, -SideSign * (Half.Y + 60.0), 0.0)),
		Rot.RotateVector(FVector(-(Half.X + 70.0), 0.0, 0.0)),
		Rot.RotateVector(FVector(Half.X + 70.0, 0.0, 0.0)),
	};
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVVehicleExit), false);
	CollectIgnored(Params);
	const FCollisionShape Capsule = FCollisionShape::MakeCapsule(36.0f, 90.0f);
	for (const FVector& Offset : Tries)
	{
		FVector At = Center + Offset;
		double GroundZ = 0.0;
		if (GroundAt(At, GroundZ))
		{
			At.Z = GroundZ + 95.0;
		}
		if (!GetWorld()->OverlapAnyTestByChannel(At, FQuat::Identity, ECC_Pawn, Capsule, Params))
		{
			return At;
		}
	}
	// Nowhere beside it: on the roof.
	return Center + FVector(0.0, 0.0, Half.Z + 100.0);
}

void ASVVehicle::ServerAddFuel(double Litres)
{
	if (const FSVVehicleTypeDef* Type = GetType())
	{
		Fuel = float(FMath::Clamp(Fuel + Litres, 0.0, Type->TankL));
		ForceNetUpdate();
	}
}

void ASVVehicle::ServerSetFuel(double Litres)
{
	Fuel = 0.0f;
	ServerAddFuel(Litres);
}

void ASVVehicle::ServerSetPlates(int32 InPlates)
{
	if (const FSVVehicleTypeDef* Type = GetType())
	{
		Plates = uint8(FMath::Clamp(InPlates, 0, Type->MaxPlates));
		ApplyLook();
		ForceNetUpdate();
	}
}

void ASVVehicle::ServerSetHealth(double InHealth)
{
	const FSVVehicleTypeDef* Type = GetType();
	if (!Type || bWrecked)
	{
		return;
	}
	Health = float(FMath::Clamp(InHealth, 0.0, Type->Health));
	if (Health <= 0.0f)
	{
		Wreck(TEXT("set to 0 health"));
	}
	ApplyLook();
	ForceNetUpdate();
}
