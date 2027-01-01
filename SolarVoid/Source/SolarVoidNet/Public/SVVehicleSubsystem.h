#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVInventory.h"
#include "SVZoneCoord.h"
#include "SVVehicleSubsystem.generated.h"

class ASVVehicle;

/**
 * Server, M6.5: the cars and motorbikes in the world, and the fuel in gas stations (GAME_SPEC 8; owner rulings in
 * docs/DECISIONS.md).
 * - A Fresh zone gets a vehicle on each of its layout's vehicle spots: the type by vehicles.json type_weights for the zone
 *   type, low on fuel, often damaged, now and then with a fuel can in the trunk; rolled from the secret seed.
 * - Gas stations hold a rolled amount of fuel that pumping draws down.
 * - Everything is saved beside the zone save by the zone each vehicle stands in now, so vehicles keep where they were
 *   left (and their fuel, health, plates and trunk) across restarts. A zone that collapses takes its vehicles with it.
 */
UCLASS()
class SOLARVOIDNET_API USVVehicleSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	/** Spawns a vehicle standing on the ground at Feet, facing YawDeg. */
	ASVVehicle* SpawnVehicle(FName Type, const FVector& Feet, double YawDeg, double Health, double Fuel, int32 Plates, bool bWrecked, const TArray<FSVItemStack>& Trunk);
	/** Litres left at the gas station within vehicles.json station_reach_m of At; negative when there is none. */
	double StationLitres(const FVector& At) const;
	/** Takes up to Litres from that gas station; returns what it gave. */
	double DrawStationFuel(const FVector& At, double Litres);
	/** The nearest gas station anywhere (world cm), or false. */
	bool NearestStation(const FVector& At, FVector& OutLocation, double& OutLitres) const;
	/** Saves vehicles and station fuel now. */
	/** bPeriodic: the timer's save. It waits while zone set-up is queued (instead of forcing it into one frame) and writes in the background. */
	void Save(bool bPeriodic = false) const;
	/** Test: saves, removes every vehicle, then puts them all back from the save (what a restart does). Returns how many came back. */
	int32 ReloadFromSave();
	int32 CountVehicles() const;
	FString DebugInfo() const;

private:
	struct FStation
	{
		FZoneCoord Zone;
		int32 Index = 0;
		FVector Location = FVector::ZeroVector;
		double Litres = 0.0;
	};
	struct FSavedVehicle
	{
		FName Type;
		FVector Location = FVector::ZeroVector;
		double Yaw = 0.0;
		double Health = 0.0;
		double Fuel = 0.0;
		int32 Plates = 0;
		bool bWrecked = false;
		TArray<FSVItemStack> Trunk;
	};
	struct FSavedZone
	{
		int32 Generation = 0;
		TArray<FSavedVehicle> Vehicles;
		TMap<int32, double> Stations;
	};

	void OnZoneBuilt(const FZoneCoord& Coord, bool bRestored);
	void OnZoneCollapsed(const FZoneCoord& Coord);
	/** Reads the save (a fresh start, -SVZoneFresh, ignores it unless bEvenWhenFresh). */
	void Load(bool bEvenWhenFresh = false);
	FString SavePath() const;
	const FStation* StationNear(const FVector& At) const;
	TMap<FZoneCoord, FSavedZone> Gather() const;

	TMap<FZoneCoord, FSavedZone> Saved;
	TArray<FStation> Stations;
	bool bServer = false;
	bool bLoaded = false;
	FTimerHandle SaveTimer;
	FDelegateHandle BuiltHandle;
	FDelegateHandle CollapsedHandle;
	int32 Spawned = 0;
	int32 Restored = 0;
};
