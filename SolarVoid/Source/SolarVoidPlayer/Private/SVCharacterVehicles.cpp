// M6.5: the player's side of vehicles and the drone (seats, jobs beside a vehicle or at a gas station, launching and
// landing the drone). The vehicle and drone actors are SVVehicle.cpp and SVDrone.cpp.

#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVDrone.h"
#include "SVGameData.h"
#include "SVPlayerRules.h"
#include "SVVehicle.h"
#include "SVVehicleRules.h"
#include "SolarVoidPlayerLog.h"

namespace
{
	constexpr double VCm = 100.0;

	/** Metres from a point to the nearest point of the vehicle's hull. */
	double DistanceToHull(const ASVVehicle& Vehicle, const FVector& At)
	{
		const FVector Local = Vehicle.GetActorTransform().InverseTransformPositionNoScale(At);
		const FVector Half = Vehicle.GetHalfExtent();
		const FVector Clamped(FMath::Clamp(Local.X, -Half.X, Half.X), FMath::Clamp(Local.Y, -Half.Y, Half.Y), FMath::Clamp(Local.Z, -Half.Z, Half.Z));
		return FVector::Dist(Local, Clamped) / VCm;
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Seats

void ASVCharacter::SitIn(ASVVehicle* Vehicle, int32 Seat, const FVector& SeatCm)
{
	if (!HasAuthority() || !Vehicle)
	{
		return;
	}
	CancelCraft(TEXT("Crafting stopped"));
	SeatVehicle = Vehicle;
	SeatIndex = int8(Seat);
	OnSeatChanged();
	ForceNetUpdate();
}

void ASVCharacter::StandUp(const FVector& At)
{
	if (!HasAuthority())
	{
		return;
	}
	SeatVehicle = nullptr;
	SeatIndex = -1;
	OnSeatChanged();
	const FRotator Facing(0.0, GetActorRotation().Yaw, 0.0);
	SetActorLocationAndRotation(At, Facing, false, nullptr, ETeleportType::TeleportPhysics);
	ClientPlaceAt(At); // the owner's client moves its body itself
	ForceNetUpdate();
}

void ASVCharacter::ClientPlaceAt_Implementation(FVector_NetQuantize At)
{
	SeatVehicle = nullptr;
	SeatIndex = -1;
	OnSeatChanged();
	SetActorLocation(At, false, nullptr, ETeleportType::TeleportPhysics);
}

void ASVCharacter::OnRep_Seat()
{
	OnSeatChanged();
}

void ASVCharacter::OnSeatChanged()
{
	ASVVehicle* Vehicle = SeatVehicle;
	const bool bSeated = Vehicle != nullptr && SeatIndex >= 0;
	UCharacterMovementComponent* Move = GetCharacterMovement();
	if (bSeated)
	{
		const FSVVehicleTypeDef* Type = Vehicle->GetType();
		const FVector SeatCm = (Type && Type->Seats.IsValidIndex(SeatIndex)) ? Type->Seats[SeatIndex] * VCm : FVector::ZeroVector;
		if (Move)
		{
			Move->StopMovementImmediately();
			if (HasAuthority())
			{
				Move->SetMovementMode(MOVE_None);
			}
			Move->bIgnoreClientMovementErrorChecksAndCorrection = true;
			Move->SetComponentTickEnabled(false);
		}
		GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		if (GetAttachParentActor() != Vehicle || !bSeatApplied)
		{
			AttachToComponent(Vehicle->GetRootComponent(), FAttachmentTransformRules::SnapToTargetNotIncludingScale);
		}
		SetActorRelativeLocation(SeatCm);
		SetActorRelativeRotation(FRotator::ZeroRotator);
		bSeatApplied = true;
		AppliedVehicle = Vehicle;
		return;
	}
	if (!bSeatApplied)
	{
		return;
	}
	bSeatApplied = false;
	AppliedVehicle = nullptr;
	if (GetAttachParentActor())
	{
		DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	}
	SetActorRotation(FRotator(0.0, GetActorRotation().Yaw, 0.0));
	GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	if (Move)
	{
		// The movement clocks stood still in the seat: both sides start them again, or the server drops every move as expired.
		if (HasAuthority())
		{
			Move->ResetPredictionData_Server();
		}
		else if (IsLocallyControlled())
		{
			Move->ResetPredictionData_Client();
		}
		Move->SetComponentTickEnabled(true);
		Move->bIgnoreClientMovementErrorChecksAndCorrection = false;
		if (HasAuthority() && !bDead)
		{
			Move->SetMovementMode(MOVE_Walking);
		}
	}
}

void ASVCharacter::ServerEnterVehicle_Implementation(ASVVehicle* Vehicle)
{
	if (!ConsumeRequest() || bDead)
	{
		return;
	}
	if (!IsValid(Vehicle) || !Vehicle->GetType())
	{
		Refuse(TEXT("tried to get into something that is not a vehicle"));
		return;
	}
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	if (SeatVehicle || ActiveDrone)
	{
		return;
	}
	if (DistanceToHull(*Vehicle, GetActorLocation()) > V.EnterReachM)
	{
		Refuse(FString::Printf(TEXT("tried to get into %s from %.1f m away"), *Vehicle->GetName(), DistanceToHull(*Vehicle, GetActorLocation())));
		return;
	}
	if (Vehicle->IsWrecked())
	{
		ClientNotice(FString::Printf(TEXT("The %s is a wreck"), *Vehicle->GetDisplayName().ToLower()));
		return;
	}
	const int32 Seat = Vehicle->FreeSeat();
	if (Seat == INDEX_NONE || !Vehicle->ServerSeat(*this, Seat))
	{
		ClientNotice(FString::Printf(TEXT("The %s is full"), *Vehicle->GetDisplayName().ToLower()));
		return;
	}
	ClientNotice(Seat == 0 ? FString::Printf(TEXT("Driving the %s: W/S speed, A/D steer, Space brake, E get out"), *Vehicle->GetDisplayName().ToLower())
		: FString::Printf(TEXT("Riding in the %s: E get out"), *Vehicle->GetDisplayName().ToLower()));
}

void ASVCharacter::ServerExitVehicle_Implementation()
{
	if (!ConsumeRequest() || !SeatVehicle)
	{
		return;
	}
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	if (FMath::Abs(SeatVehicle->GetSpeed()) > V.ExitMaxSpeedMps)
	{
		ClientNotice(TEXT("Slow down to get out"));
		return;
	}
	SeatVehicle->ServerUnseat(*this);
}

void ASVCharacter::EndPlay(const EEndPlayReason::Type Reason)
{
	if (HasAuthority())
	{
		if (SeatVehicle)
		{
			SeatVehicle->ServerUnseat(*this);
		}
		if (ActiveDrone)
		{
			ActiveDrone->ServerLand(TEXT("the pilot left"));
		}
	}
	Super::EndPlay(Reason);
}

// ---------------------------------------------------------------------------------------------------------------------
// Jobs beside a vehicle or at a gas station (timed like crafting; moving, attacking or being hurt cancels them)

bool ASVCharacter::CheckVehicleJob(uint8 Job, ASVVehicle* Vehicle, int32 Slot, FString& OutWhy, double& OutSeconds, FString& OutWhat) const
{
	const FSVGameData& Data = FSVGameData::Get();
	FSVVehicleView View;
	const FSVVehicleView* ViewPtr = nullptr;
	if (IsValid(Vehicle) && Vehicle->GetType() && DistanceToHull(*Vehicle, GetActorLocation()) <= Data.Vehicles.ActionReachM)
	{
		View.Type = Vehicle->GetType();
		View.Fuel = Vehicle->GetFuel();
		View.Health = Vehicle->GetHealth();
		View.Plates = Vehicle->GetPlates();
		View.TrunkCount = Vehicle->GetTrunkCount();
		View.bWrecked = Vehicle->IsWrecked();
		ViewPtr = &View;
	}
	const double Litres = (Services && Services->FuelStationLitres) ? Services->FuelStationLitres(GetActorLocation()) : -1.0;
	return SolarVoid::Vehicles::CanJob(Data, Inventory, ESVVehicleJob(Job), ViewPtr, Slot, Litres, Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes),
		OutWhy, OutSeconds, OutWhat);
}

void ASVCharacter::ServerVehicleJob_Implementation(uint8 Job, ASVVehicle* Vehicle, int32 Slot)
{
	if (!ConsumeRequest() || bDead || !bLoaded)
	{
		return;
	}
	if (Job < uint8(ESVVehicleJob::PourCan) || Job > uint8(ESVVehicleJob::Search))
	{
		Refuse(FString::Printf(TEXT("asked for vehicle job %d"), Job));
		return;
	}
	if (SeatVehicle || ActiveDrone)
	{
		ClientNotice(TEXT("Get out first"));
		return;
	}
	if (CraftKind != 0)
	{
		ClientNotice(TEXT("Already busy"));
		return;
	}
	FString Why;
	FString What;
	double Seconds = 0.0;
	if (!CheckVehicleJob(Job, Vehicle, Slot, Why, Seconds, What))
	{
		ClientNotice(Why);
		return;
	}
	CraftVehicle = Vehicle;
	CraftSlot = Slot;
	CraftItem = Inventory.Stacks.IsValidIndex(Slot) ? Inventory.Stacks[Slot].Item : NAME_None;
	StartCraftJob(Job, Seconds, What);
}

void ASVCharacter::FinishVehicleJob(uint8 Job)
{
	const FSVGameData& Data = FSVGameData::Get();
	const FSVVehicleData& V = Data.Vehicles;
	ASVVehicle* Vehicle = CraftVehicle.Get();
	CraftVehicle = nullptr;
	const ESVVehicleJob Kind = ESVVehicleJob(Job);
	const bool bUsesSlot = Kind == ESVVehicleJob::PourCan || Kind == ESVVehicleJob::FillCan;
	FString Why;
	FString What;
	double Seconds = 0.0;
	if (bUsesSlot && (!Inventory.Stacks.IsValidIndex(CraftSlot) || Inventory.Stacks[CraftSlot].Item != CraftItem))
	{
		Why = TEXT("The fuel can is no longer there");
	}
	else
	{
		CheckVehicleJob(Job, Vehicle, CraftSlot, Why, Seconds, What);
	}
	if (!Why.IsEmpty())
	{
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleJob: %s could not finish job %d: %s"), *PlayerKey, Job, *Why);
		ClientNotice(Why);
		return;
	}
	const FSVVehicleTypeDef* Type = Vehicle ? Vehicle->GetType() : nullptr;
	FString Done;
	switch (Kind)
	{
	case ESVVehicleJob::PourCan:
	{
		FSVItemStack& Can = Inventory.Stacks[CraftSlot];
		const int32 Room = FMath::CeilToInt32(Type->TankL - Vehicle->GetFuel());
		const int32 Poured = FMath::Clamp(Room, 0, Can.Loaded);
		Can.Loaded -= Poured;
		Vehicle->ServerAddFuel(Poured);
		Done = FString::Printf(TEXT("poured %d L into the %s (%.0f/%.0f L)"), Poured, *Type->Name.ToLower(), Vehicle->GetFuel(), Type->TankL);
		break;
	}
	case ESVVehicleJob::Pump:
	{
		const double Wanted = Type->TankL - Vehicle->GetFuel();
		const double Got = Services && Services->DrawStationFuel ? Services->DrawStationFuel(GetActorLocation(), Wanted) : 0.0;
		Vehicle->ServerAddFuel(Got);
		Done = FString::Printf(TEXT("pumped %.0f L into the %s (%.0f/%.0f L)"), Got, *Type->Name.ToLower(), Vehicle->GetFuel(), Type->TankL);
		break;
	}
	case ESVVehicleJob::FillCan:
	{
		FSVItemStack& Can = Inventory.Stacks[CraftSlot];
		const FSVItemDef* Def = Data.Items.Find(Can.Item);
		const int32 Room = Def ? Def->Capacity - Can.Loaded : 0;
		const int32 Got = Services && Services->DrawStationFuel ? FMath::FloorToInt32(Services->DrawStationFuel(GetActorLocation(), Room) + 1e-6) : 0;
		Can.Loaded += Got;
		Done = FString::Printf(TEXT("filled a fuel can with %d L (%d/%d L)"), Got, Can.Loaded, Def ? Def->Capacity : 0);
		break;
	}
	case ESVVehicleJob::FitPlate:
		Inventory.Remove(V.PlateItem, 1);
		Vehicle->ServerSetPlates(Vehicle->GetPlates() + 1);
		Done = FString::Printf(TEXT("fitted a plate to the %s (%d/%d; top speed %.0f km/h)"), *Type->Name.ToLower(), Vehicle->GetPlates(), Type->MaxPlates,
			SolarVoid::Vehicles::MaxSpeed(V, *Type, Vehicle->GetPlates()) * 3.6);
		break;
	case ESVVehicleJob::RemovePlate:
		Vehicle->ServerSetPlates(Vehicle->GetPlates() - 1);
		Inventory.Add(Data, V.PlateItem, 1, Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes));
		Done = FString::Printf(TEXT("took a plate off the %s (%d/%d)"), *Type->Name.ToLower(), Vehicle->GetPlates(), Type->MaxPlates);
		break;
	case ESVVehicleJob::Repair:
		Inventory.RemoveAll(V.RepairCost);
		Vehicle->ServerSetHealth(Vehicle->GetHealth() + Type->Health * V.RepairFraction);
		Done = FString::Printf(TEXT("repaired the %s (%.0f/%.0f)"), *Type->Name.ToLower(), Vehicle->GetHealth(), Type->Health);
		break;
	case ESVVehicleJob::Search:
	{
		TArray<FSVItemStack>& Trunk = Vehicle->GetTrunk();
		int32 Taken = 0;
		for (int32 I = Trunk.Num() - 1; I >= 0; --I)
		{
			const int32 Put = Inventory.AddStack(Data, Trunk[I], Trunk[I].Count, Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes));
			Taken += Put;
			Trunk[I].Count -= Put;
			if (Trunk[I].Count <= 0)
			{
				Trunk.RemoveAt(I);
			}
		}
		Vehicle->TrunkChanged();
		Done = Trunk.IsEmpty() ? FString::Printf(TEXT("took %d item(s) from the %s"), Taken, *Type->Name.ToLower())
			: FString::Printf(TEXT("took %d item(s) from the %s; your hands are full"), Taken, *Type->Name.ToLower());
		break;
	}
	default:
		return;
	}
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVVehicleJob: %s %s"), *PlayerKey, *Done);
	ClientNotice(TEXT("Done: ") + Done);
	PublishInventory();
}

// ---------------------------------------------------------------------------------------------------------------------
// Drone

void ASVCharacter::RequestDrone()
{
	if (ActiveDrone)
	{
		ServerLandDrone();
	}
	else
	{
		ServerLaunchDrone();
	}
}

void ASVCharacter::OnRep_Drone()
{
	APlayerController* PC = Cast<APlayerController>(GetController());
	if (PC && IsLocallyControlled())
	{
		PC->SetViewTargetWithBlend(ActiveDrone ? static_cast<AActor*>(ActiveDrone) : static_cast<AActor*>(this), 0.15f);
	}
}

void ASVCharacter::ServerLaunchDrone_Implementation()
{
	if (!ConsumeRequest() || bDead || !bLoaded || ActiveDrone)
	{
		return;
	}
	if (SeatVehicle)
	{
		ClientNotice(TEXT("Get out to fly the drone"));
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVDroneData& D = Data.Vehicles.Drone;
	int32 Best = INDEX_NONE;
	for (int32 I = 0; I < Inventory.Stacks.Num(); ++I)
	{
		const FSVItemDef* Def = Data.Items.Find(Inventory.Stacks[I].Item);
		if (Def && Def->Tool == TEXT("drone") && (Best == INDEX_NONE || Inventory.Stacks[I].Loaded > Inventory.Stacks[Best].Loaded))
		{
			Best = I;
		}
	}
	if (Best == INDEX_NONE)
	{
		ClientNotice(TEXT("No drone"));
		return;
	}
	if (Inventory.Stacks[Best].Loaded < 5)
	{
		ClientNotice(TEXT("The drone's battery is flat"));
		return;
	}
	// Up above the head, unless something is in the way.
	const FVector Eye = GetPawnViewLocation();
	FVector Start = Eye + GetActorForwardVector() * 60.0 + FVector(0.0, 0.0, D.LaunchHeightM * VCm - 100.0);
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVDroneLaunch), false, this);
	if (GetWorld()->SweepSingleByChannel(Hit, Eye, Start, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(30.0f), Params))
	{
		Start = Hit.Location;
	}
	FActorSpawnParameters Spawn;
	Spawn.Owner = GetController();
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ASVDrone* Drone = GetWorld()->SpawnActor<ASVDrone>(ASVDrone::StaticClass(), Start, FRotator(0.0, GetControlRotation().Yaw, 0.0), Spawn);
	if (!Drone)
	{
		return;
	}
	const FSVItemStack Item = Inventory.Stacks[Best];
	Inventory.Stacks.RemoveAt(Best);
	CancelCraft(TEXT("Crafting stopped"));
	Drone->ServerStart(*this, Item);
	ActiveDrone = Drone;
	PublishInventory();
	ClientNotice(TEXT("Flying the drone: move keys, Space up, Ctrl down, Z land"));
}

void ASVCharacter::ServerLandDrone_Implementation()
{
	if (ConsumeRequest() && ActiveDrone)
	{
		ActiveDrone->ServerLand(TEXT("the pilot landed it"));
	}
}

void ASVCharacter::ServerDroneGone(const FSVItemStack& Item, bool bOnGround, const FVector& Feet, const FString& Why)
{
	const FSVGameData& Data = FSVGameData::Get();
	ActiveDrone = nullptr;
	bool bDropped = bOnGround;
	if (!bOnGround)
	{
		if (Inventory.AddStack(Data, Item, 1, Data.Player.Slots, SolarVoid::PlayerRules::CarryKg(Data, Attributes)) < 1)
		{
			bDropped = true;
		}
	}
	if (bDropped && Services && Services->DropItems)
	{
		const FVector At = bOnGround ? Feet : GetActorLocation() - FVector(0.0, 0.0, GetSimpleCollisionHalfHeight());
		Services->DropItems(At, { Item });
	}
	PublishInventory();
	if (!Why.IsEmpty())
	{
		ClientNotice(bOnGround ? FString::Printf(TEXT("The drone came down: %s. It lies where it landed."), *Why) : FString::Printf(TEXT("The drone is back in your hands (%s)"), *Why));
	}
	ForceNetUpdate();
}

void ASVCharacter::ServerDroneShotDown(const FVector& Feet)
{
	const FSVGameData& Data = FSVGameData::Get();
	ActiveDrone = nullptr;
	if (Services && Services->DropItems && Data.Items.Find(TEXT("military_parts")))
	{
		FSVItemStack Parts;
		Parts.Item = TEXT("military_parts");
		Parts.Count = 1;
		Services->DropItems(Feet, { Parts });
	}
	ClientNotice(TEXT("Your drone was shot down"));
	ForceNetUpdate();
}
