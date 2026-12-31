#pragma once

#include "CoreMinimal.h"
#include "SVGameData.h"

class FSVInventory;

/** M6.5: jobs beside a vehicle or at a gas station (timed like crafting; the values follow the crafting job kinds 1-3). */
enum class ESVVehicleJob : uint8
{
	None = 0,
	/** Pour a fuel can (inventory slot) into the vehicle. */
	PourCan = 4,
	/** Pump fuel from a gas station into the vehicle (needs a hand pump). */
	Pump = 5,
	/** Fill a fuel can (slot) at a gas station (needs a hand pump). */
	FillCan = 6,
	FitPlate = 7,
	RemovePlate = 8,
	Repair = 9,
	/** Take what is in the vehicle's trunk. */
	Search = 10,
};

/** What a job needs to know about the vehicle. */
struct SOLARVOIDCORE_API FSVVehicleView
{
	const FSVVehicleTypeDef* Type = nullptr;
	double Fuel = 0.0;
	double Health = 0.0;
	int32 Plates = 0;
	int32 TrunkCount = 0;
	bool bWrecked = false;
};

/** What the driver asks for in one step (M6.5). */
struct SOLARVOIDCORE_API FSVDriveInput
{
	/** -1 (brake, then reverse) to 1 (accelerate). */
	float Throttle = 0.0f;
	/** -1 (left) to 1 (right). */
	float Steer = 0.0f;
	bool bHandbrake = false;
};

/**
 * M6.5 vehicle and drone rules (GAME_SPEC 8; owner rulings in docs/DECISIONS.md). Pure functions on vehicles.json: the
 * vehicle actor moves and collides in the world, these decide speeds, turning, fuel, damage and fills.
 */
namespace SolarVoid::Vehicles
{
	/** Armour after plates, at most max_armour. */
	SOLARVOIDCORE_API double Armour(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates);
	/** Top speed after plates (each plate takes plate.speed_loss of it). */
	SOLARVOIDCORE_API double MaxSpeed(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates);
	/** Acceleration after plates (heavier: the same share as the speed). */
	SOLARVOIDCORE_API double Accel(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates);
	/**
	 * Forward speed (m/s, negative = reverse) after Dt seconds. Without fuel the engine gives nothing (brakes still work).
	 * SlopeSin: sine of the uphill pitch along the direction of travel (gravity slows the vehicle uphill).
	 */
	SOLARVOIDCORE_API double StepSpeed(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates, double Speed, const FSVDriveInput& Input,
		double Dt, bool bHasFuel, double SlopeSin = 0.0);
	/** Yaw rate in degrees a second: none when standing, full from 5 m/s, a little less at top speed; reversed backwards. */
	SOLARVOIDCORE_API double TurnRate(const FSVVehicleTypeDef& Type, double Speed, double Steer);
	/** Litres used to drive DistanceM and to idle Seconds with the engine on. */
	SOLARVOIDCORE_API double FuelUsed(const FSVVehicleTypeDef& Type, double DistanceM, double Seconds, bool bEngineOn);
	/**
	 * Damage a vehicle takes from a hit: x echo_by_stage for an Echo of EchoStage (1-based), else x the multiplier for
	 * Source (firearm, melee, explosive, other), then x (1 - armour).
	 */
	SOLARVOIDCORE_API double DamageTaken(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates, double Damage, int32 EchoStage, FName Source);
	/** Damage from hitting something solid at ImpactMps (the speed lost into it). */
	SOLARVOIDCORE_API double CrashDamage(const FSVVehicleData& Data, double ImpactMps);
	/** Damage to a body run into at SpeedMps (0 below ram_speed_mps). */
	SOLARVOIDCORE_API double RamDamage(const FSVVehicleData& Data, double SpeedMps);
	/** Farthest a driver may move the vehicle in Seconds at top speed (with tolerance and a small allowance). Metres. */
	SOLARVOIDCORE_API double AllowedMoveM(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates, double Seconds);
	/** The type for a fresh vehicle in a zone of ZoneType (type_weights, else default). Roll in [0, 1). */
	SOLARVOIDCORE_API FName PickType(const FSVVehicleData& Data, FName ZoneType, double Roll);
	/** A found fuel can's fill as a fraction of capacity, by the loot table it came from (can_fill, else default). Roll in [0, 1). */
	SOLARVOIDCORE_API double CanFill(const FSVVehicleData& Data, FName LootTable, double Roll);

	/**
	 * Can this job start (and finish: the server asks again at the end)? Vehicle: the vehicle beside the player, or null.
	 * StationLitres: fuel left at the gas station in reach, negative when none is. MaxSlots and CarryKg: the player's limits.
	 * OutSeconds and OutWhat describe the job; OutWhy says what is missing.
	 */
	SOLARVOIDCORE_API bool CanJob(const FSVGameData& Data, const FSVInventory& Inv, ESVVehicleJob Job, const FSVVehicleView* Vehicle, int32 Slot, double StationLitres,
		int32 MaxSlots, double CarryKg, FString& OutWhy, double& OutSeconds, FString& OutWhat);

	/** A drone's battery after Seconds of charging (carried, not flying). Capacity: the item's battery seconds. */
	SOLARVOIDCORE_API int32 Recharge(const FSVDroneData& Drone, int32 Battery, int32 Capacity, double Seconds, double& InOutCarry);
}
