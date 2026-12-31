// M6.5 admin and test commands for vehicles, gas stations and the drone (registered in SVAdminCommands.cpp).

#include "Engine/World.h"
#include "EngineUtils.h"
#include "SVCharacter.h"
#include "SVDrone.h"
#include "SVGameData.h"
#include "SVGameMode.h"
#include "SVVehicle.h"
#include "SVVehicleSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	/** The vehicle the player sits in, else the nearest within 15 m. */
	ASVVehicle* VehicleOf(UWorld* World, const ASVCharacter& Body)
	{
		if (ASVVehicle* Seat = Body.GetVehicle())
		{
			return Seat;
		}
		ASVVehicle* Best = nullptr;
		double BestD = 1500.0;
		for (TActorIterator<ASVVehicle> It(World); It; ++It)
		{
			const double D = FVector::Dist(It->GetActorLocation(), Body.GetActorLocation());
			if (D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}

	FString Describe(const ASVVehicle& V)
	{
		const FSVVehicleTypeDef* Type = V.GetType();
		return FString::Printf(TEXT("%s %s fuel %.1f/%.0f health %.0f/%.0f plates %d%s at %s"), *V.GetName(), *V.GetTypeId().ToString(), V.GetFuel(), Type ? Type->TankL : 0.0,
			V.GetHealth(), Type ? Type->Health : 0.0, V.GetPlates(), V.IsWrecked() ? TEXT(" WRECKED") : TEXT(""), *(V.GetActorLocation() / 100.0).ToCompactString());
	}
}

FString ASVGameMode::AdminSpawnVehicle(const FString& Target, FName Type, double Fuel, double HealthFraction)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVVehicleSubsystem* Vehicles = GetWorld()->GetSubsystem<USVVehicleSubsystem>();
	const FSVVehicleTypeDef* Def = FSVGameData::Get().Vehicles.Find(Type);
	if (!Body || !Vehicles)
	{
		return Body ? FString(TEXT("No vehicle subsystem")) : Error;
	}
	if (!Def)
	{
		return FString::Printf(TEXT("No vehicle type %s"), *Type.ToString());
	}
	const FRotator Facing(0.0, Body->GetActorRotation().Yaw, 0.0);
	const FVector Ahead = Body->GetActorLocation() + Facing.Vector() * 500.0;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVAdminVehicle), false, Body);
	FVector Feet = Ahead - FVector(0.0, 0.0, Body->GetSimpleCollisionHalfHeight());
	if (GetWorld()->LineTraceSingleByChannel(Hit, Ahead + FVector(0.0, 0.0, 300.0), Ahead - FVector(0.0, 0.0, 1000.0), ECC_Visibility, Params))
	{
		Feet = Hit.ImpactPoint;
	}
	// Side-on to the player, so walking forward reaches its door.
	ASVVehicle* Vehicle = Vehicles->SpawnVehicle(Type, Feet, Facing.Yaw + 90.0, Def->Health * FMath::Clamp(HealthFraction, 0.01, 1.0), Fuel, 0, false, {});
	if (!Vehicle)
	{
		return TEXT("Could not spawn");
	}
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVAdminVehicle: spawned %s"), *Describe(*Vehicle));
	return FString::Printf(TEXT("Spawned %s"), *Describe(*Vehicle));
}

FString ASVGameMode::AdminVehicle(const FString& Target, const FString& What, double Value)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	ASVVehicle* Vehicle = Body ? VehicleOf(GetWorld(), *Body) : nullptr;
	if (!Vehicle)
	{
		return Body ? FString(TEXT("No vehicle near")) : Error;
	}
	if (What == TEXT("fuel"))
	{
		Vehicle->ServerSetFuel(Value);
	}
	else if (What == TEXT("health"))
	{
		Vehicle->ServerSetHealth(Value);
	}
	else if (What == TEXT("plates"))
	{
		Vehicle->ServerSetPlates(FMath::RoundToInt32(Value));
	}
	else
	{
		return TEXT("fuel, health or plates");
	}
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVAdminVehicle: set %s: %s"), *What, *Describe(*Vehicle));
	return Describe(*Vehicle);
}

FString ASVGameMode::AdminHitVehicle(const FString& Target, double Damage, int32 Stage)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	ASVVehicle* Vehicle = Body ? VehicleOf(GetWorld(), *Body) : nullptr;
	if (!Body || !Vehicle)
	{
		return Body ? FString(TEXT("No vehicle near")) : Error;
	}
	FSVHit Hit;
	Hit.Damage = Damage;
	Hit.StructureSource = TEXT("echo");
	Hit.EchoStage = Stage;
	Hit.Cause = FString::Printf(TEXT("Echo, stage %d"), Stage);
	Hit.Location = Vehicle->GetActorLocation();
	const double RiderBefore = Body->GetVitals().Health;
	const double Before = Vehicle->GetHealth();
	if (Body->GetVehicle() == Vehicle && !Body->IsDead())
	{
		Body->SVApplyHit(Hit); // the way an Echo's hit on a rider arrives
	}
	else
	{
		Vehicle->SVApplyHit(Hit);
	}
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVAdminHitVehicle: %.0f at stage %d: vehicle %.0f -> %.0f, rider %.1f -> %.1f"), Damage, Stage, Before, Vehicle->GetHealth(), RiderBefore,
		Body->GetVitals().Health);
	return FString::Printf(TEXT("Vehicle %.0f -> %.0f, rider %.1f -> %.1f"), Before, Vehicle->GetHealth(), RiderBefore, Body->GetVitals().Health);
}

FString ASVGameMode::AdminSetLoaded(const FString& Target, FName Item, int32 Value)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	return Body->ServerSetLoaded(Item, Value) ? FString::Printf(TEXT("%s holds %d"), *Item.ToString(), Value) : FString::Printf(TEXT("No %s carried"), *Item.ToString());
}

FString ASVGameMode::AdminHitDrone(const FString& Target, double Damage)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	ASVDrone* Drone = Body ? Body->GetDrone() : nullptr;
	if (!Drone)
	{
		return Body ? FString(TEXT("No drone flying")) : Error;
	}
	FSVHit Hit;
	Hit.Damage = Damage;
	Hit.Method = ESVHitMethod::FirearmStanding;
	Hit.StructureSource = TEXT("firearm");
	Hit.Cause = TEXT("Shot by an admin");
	Drone->SVApplyHit(Hit);
	return FString::Printf(TEXT("Drone hit for %.0f"), Damage);
}

FString ASVGameMode::AdminGoToFuelStation(const FString& Target)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	const USVVehicleSubsystem* Vehicles = GetWorld()->GetSubsystem<USVVehicleSubsystem>();
	if (!Body || Body->IsDead() || !Vehicles)
	{
		return Body ? FString(TEXT("Not now")) : Error;
	}
	FVector At;
	double Litres = 0.0;
	if (!Vehicles->NearestStation(Body->GetActorLocation(), At, Litres))
	{
		return TEXT("No gas station in the built zones");
	}
	const FVector Spot = At + FVector(0.0, 0.0, Body->GetSimpleCollisionHalfHeight() + 30.0);
	for (const FVector& Offset : { FVector::ZeroVector, FVector(150.0, 0.0, 0.0), FVector(-150.0, 0.0, 0.0), FVector(0.0, 150.0, 0.0), FVector(0.0, -150.0, 0.0) })
	{
		if (Body->TeleportTo(Spot + Offset, Body->GetActorRotation(), false, false))
		{
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVAdminGoToFuelStation: %s at %s (%.0f L there)"), *Body->GetPlayerKey(), *(At / 100.0).ToCompactString(), Litres);
			return FString::Printf(TEXT("At a gas station with %.0f L"), Litres);
		}
	}
	return TEXT("No room at the gas station");
}

FString ASVGameMode::VehicleInfo() const
{
	const USVVehicleSubsystem* Vehicles = GetWorld()->GetSubsystem<USVVehicleSubsystem>();
	return Vehicles ? Vehicles->DebugInfo() : FString(TEXT("No vehicle subsystem"));
}

FString ASVGameMode::VehicleReload()
{
	USVVehicleSubsystem* Vehicles = GetWorld()->GetSubsystem<USVVehicleSubsystem>();
	return Vehicles ? FString::Printf(TEXT("%d vehicle(s) back from the save"), Vehicles->ReloadFromSave()) : FString(TEXT("No vehicle subsystem"));
}
