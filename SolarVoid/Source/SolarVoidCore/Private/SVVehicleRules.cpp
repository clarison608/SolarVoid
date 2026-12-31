#include "SVVehicleRules.h"

#include "SVInventory.h"

namespace SolarVoid::Vehicles
{
	namespace
	{
		double PlateFactor(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates)
		{
			const int32 N = FMath::Clamp(Plates, 0, Type.MaxPlates);
			return FMath::Max(0.2, 1.0 - Data.PlateSpeedLoss * N);
		}
	}

	double Armour(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates)
	{
		const int32 N = FMath::Clamp(Plates, 0, Type.MaxPlates);
		return FMath::Clamp(Type.Armour + Data.PlateArmour * N, 0.0, Data.MaxArmour);
	}

	double MaxSpeed(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates)
	{
		return Type.MaxSpeedMps * PlateFactor(Data, Type, Plates);
	}

	double Accel(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates)
	{
		return Type.AccelMps2 * PlateFactor(Data, Type, Plates);
	}

	double StepSpeed(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates, double Speed, const FSVDriveInput& Input, double Dt,
		bool bHasFuel, double SlopeSin)
	{
		if (Dt <= 0.0)
		{
			return Speed;
		}
		const double Throttle = FMath::Clamp<double>(Input.Throttle, -1.0, 1.0);
		const double Top = MaxSpeed(Data, Type, Plates);
		const double Push = Accel(Data, Type, Plates);
		double V = Speed;
		// Slowing down: towards 0, never through it in one step.
		auto Slow = [&V, Dt](double Rate)
		{
			const double Step = Rate * Dt;
			V = FMath::Abs(V) <= Step ? 0.0 : V - FMath::Sign(V) * Step;
		};
		if (Input.bHandbrake)
		{
			Slow(Type.BrakeMps2 * 1.2);
		}
		else if (Throttle > 0.01)
		{
			if (V < -0.05) { Slow(Type.BrakeMps2 * Throttle); }
			else if (bHasFuel) { V = FMath::Min(Top, V + Push * Throttle * Dt); }
			else { Slow(Type.CoastMps2); }
		}
		else if (Throttle < -0.01)
		{
			if (V > 0.05) { Slow(Type.BrakeMps2 * -Throttle); }
			else if (bHasFuel) { V = FMath::Max(-Type.ReverseMps, V + Push * 0.6 * Throttle * Dt); }
			else { Slow(Type.CoastMps2); }
		}
		else
		{
			Slow(Type.CoastMps2);
		}
		// Gravity along the slope (half strength: tyres and gears hold a little).
		V -= 9.81 * 0.5 * FMath::Clamp(SlopeSin, -1.0, 1.0) * Dt;
		// Above top speed (plates fitted on the move, a long hill): ease back, never jump.
		if (V > Top) { V = FMath::Max(Top, V - Type.BrakeMps2 * Dt); }
		if (V < -Type.ReverseMps) { V = FMath::Min(-Type.ReverseMps, V + Type.BrakeMps2 * Dt); }
		return V;
	}

	double TurnRate(const FSVVehicleTypeDef& Type, double Speed, double Steer)
	{
		const double Abs = FMath::Abs(Speed);
		const double Grip = FMath::Clamp(Abs / 5.0, 0.0, 1.0) * (1.0 - 0.35 * FMath::Clamp(Abs / Type.MaxSpeedMps, 0.0, 1.0));
		return Type.TurnDegS * FMath::Clamp(Steer, -1.0, 1.0) * Grip * (Speed < 0.0 ? -1.0 : 1.0);
	}

	double FuelUsed(const FSVVehicleTypeDef& Type, double DistanceM, double Seconds, bool bEngineOn)
	{
		return Type.FuelPerKm * FMath::Max(0.0, DistanceM) / 1000.0 + (bEngineOn ? Type.IdleFuelPerMin * FMath::Max(0.0, Seconds) / 60.0 : 0.0);
	}

	double DamageTaken(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates, double Damage, int32 EchoStage, FName Source)
	{
		double Multiplier = Data.OtherDamage;
		if (EchoStage >= 1 && Data.EchoDamageByStage.IsValidIndex(EchoStage - 1))
		{
			Multiplier = Data.EchoDamageByStage[EchoStage - 1];
		}
		else if (Source == TEXT("firearm")) { Multiplier = Data.FirearmDamage; }
		else if (Source == TEXT("melee")) { Multiplier = Data.MeleeDamage; }
		else if (Source == TEXT("explosive")) { Multiplier = Data.ExplosiveDamage; }
		return FMath::Max(0.0, Damage) * Multiplier * (1.0 - Armour(Data, Type, Plates));
	}

	double CrashDamage(const FSVVehicleData& Data, double ImpactMps)
	{
		return FMath::Max(0.0, ImpactMps - Data.CrashSpeedMps) * Data.CrashDamagePerMps;
	}

	double RamDamage(const FSVVehicleData& Data, double SpeedMps)
	{
		const double Abs = FMath::Abs(SpeedMps);
		return Abs < Data.RamSpeedMps ? 0.0 : Abs * Data.RamDamagePerMps;
	}

	double AllowedMoveM(const FSVVehicleData& Data, const FSVVehicleTypeDef& Type, int32 Plates, double Seconds)
	{
		return MaxSpeed(Data, Type, Plates) * Data.SpeedTolerance * FMath::Max(0.0, Seconds) + 0.5;
	}

	FName PickType(const FSVVehicleData& Data, FName ZoneType, double Roll)
	{
		const TArray<TPair<FName, double>>* Weights = Data.TypeWeights.Find(ZoneType);
		if (!Weights) { Weights = Data.TypeWeights.Find(TEXT("default")); }
		if (!Weights || Weights->IsEmpty())
		{
			return Data.Types.IsEmpty() ? NAME_None : Data.Types[0].Id;
		}
		double Sum = 0.0;
		for (const TPair<FName, double>& W : *Weights) { Sum += W.Value; }
		double Pick = FMath::Clamp(Roll, 0.0, 0.999999) * Sum;
		for (const TPair<FName, double>& W : *Weights)
		{
			if (Pick < W.Value) { return W.Key; }
			Pick -= W.Value;
		}
		return Weights->Last().Key;
	}

	double CanFill(const FSVVehicleData& Data, FName LootTable, double Roll)
	{
		const TArray<FVector2D>* Fills = Data.CanFill.Find(LootTable);
		if (!Fills) { Fills = Data.CanFill.Find(TEXT("default")); }
		if (!Fills || Fills->IsEmpty())
		{
			return 0.0;
		}
		double Sum = 0.0;
		for (const FVector2D& F : *Fills) { Sum += F.Y; }
		double Pick = FMath::Clamp(Roll, 0.0, 0.999999) * Sum;
		for (const FVector2D& F : *Fills)
		{
			if (Pick < F.Y) { return F.X; }
			Pick -= F.Y;
		}
		return Fills->Last().X;
	}

	bool CanJob(const FSVGameData& Data, const FSVInventory& Inv, ESVVehicleJob Job, const FSVVehicleView* Vehicle, int32 Slot, double StationLitres,
		int32 MaxSlots, double CarryKg, FString& OutWhy, double& OutSeconds, FString& OutWhat)
	{
		const FSVVehicleData& V = Data.Vehicles;
		OutWhy.Reset();
		OutSeconds = 0.0;
		const FString VehicleName = (Vehicle && Vehicle->Type) ? Vehicle->Type->Name.ToLower() : FString(TEXT("vehicle"));
		const bool bNeedsVehicle = Job != ESVVehicleJob::FillCan;
		if (bNeedsVehicle && (!Vehicle || !Vehicle->Type))
		{
			OutWhy = TEXT("Stand beside a vehicle");
			return false;
		}
		if (bNeedsVehicle && Job != ESVVehicleJob::Search && Vehicle->bWrecked)
		{
			OutWhy = FString::Printf(TEXT("The %s is a wreck"), *VehicleName);
			return false;
		}
		const FSVItemStack* Can = Inv.Stacks.IsValidIndex(Slot) ? &Inv.Stacks[Slot] : nullptr;
		const FSVItemDef* CanDef = Can ? Data.Items.Find(Can->Item) : nullptr;
		const bool bTankFull = Vehicle && Vehicle->Type && Vehicle->Fuel >= Vehicle->Type->TankL - 0.5;
		switch (Job)
		{
		case ESVVehicleJob::PourCan:
			OutSeconds = V.RefuelS;
			OutWhat = FString::Printf(TEXT("Pouring fuel into the %s"), *VehicleName);
			if (!CanDef || CanDef->Tool != TEXT("fuel_can")) { OutWhy = TEXT("No fuel can there"); return false; }
			if (Can->Loaded <= 0) { OutWhy = TEXT("The can is empty"); return false; }
			if (bTankFull) { OutWhy = TEXT("The tank is full"); return false; }
			return true;
		case ESVVehicleJob::Pump:
			OutSeconds = V.PumpS;
			OutWhat = FString::Printf(TEXT("Pumping fuel into the %s"), *VehicleName);
			if (Inv.Count(V.PumpItem) <= 0) { OutWhy = TEXT("Needs a hand pump"); return false; }
			if (StationLitres < 0.0) { OutWhy = TEXT("Not at a gas station"); return false; }
			if (StationLitres < 0.5) { OutWhy = TEXT("The gas station is dry"); return false; }
			if (bTankFull) { OutWhy = TEXT("The tank is full"); return false; }
			return true;
		case ESVVehicleJob::FillCan:
			OutSeconds = V.FillCanS;
			OutWhat = TEXT("Filling a fuel can");
			if (!CanDef || CanDef->Tool != TEXT("fuel_can")) { OutWhy = TEXT("No fuel can there"); return false; }
			if (Inv.Count(V.PumpItem) <= 0) { OutWhy = TEXT("Needs a hand pump"); return false; }
			if (StationLitres < 0.0) { OutWhy = TEXT("Not at a gas station"); return false; }
			if (StationLitres < 0.5) { OutWhy = TEXT("The gas station is dry"); return false; }
			if (Can->Loaded >= CanDef->Capacity) { OutWhy = TEXT("The can is full"); return false; }
			return true;
		case ESVVehicleJob::FitPlate:
			OutSeconds = V.PlateFitS;
			OutWhat = FString::Printf(TEXT("Fitting a plate to the %s"), *VehicleName);
			if (Vehicle->Type->MaxPlates <= 0) { OutWhy = FString::Printf(TEXT("Plates do not fit a %s"), *VehicleName); return false; }
			if (Vehicle->Plates >= Vehicle->Type->MaxPlates) { OutWhy = TEXT("No room for another plate"); return false; }
			if (Inv.Count(V.PlateItem) <= 0) { OutWhy = TEXT("Needs a vehicle plate"); return false; }
			return true;
		case ESVVehicleJob::RemovePlate:
			OutSeconds = V.PlateRemoveS;
			OutWhat = FString::Printf(TEXT("Taking a plate off the %s"), *VehicleName);
			if (Vehicle->Plates <= 0) { OutWhy = TEXT("No plates fitted"); return false; }
			if (Inv.SpaceFor(Data, V.PlateItem, MaxSlots, CarryKg) < 1) { OutWhy = TEXT("No room to carry the plate"); return false; }
			return true;
		case ESVVehicleJob::Repair:
			OutSeconds = V.RepairS;
			OutWhat = FString::Printf(TEXT("Repairing the %s"), *VehicleName);
			if (Vehicle->Health >= Vehicle->Type->Health - 0.5) { OutWhy = TEXT("Not damaged"); return false; }
			if (!Inv.HasAll(V.RepairCost)) { OutWhy = TEXT("Missing materials"); return false; }
			return true;
		case ESVVehicleJob::Search:
			OutSeconds = 2.0;
			OutWhat = FString::Printf(TEXT("Searching the %s"), *VehicleName);
			if (Vehicle->TrunkCount <= 0) { OutWhy = TEXT("Nothing inside"); return false; }
			return true;
		default:
			OutWhy = TEXT("Unknown job");
			return false;
		}
	}

	int32 Recharge(const FSVDroneData& Drone, int32 Battery, int32 Capacity, double Seconds, double& InOutCarry)
	{
		if (Battery >= Capacity || Drone.RechargeS <= 0.0)
		{
			InOutCarry = 0.0;
			return FMath::Min(Battery, Capacity);
		}
		InOutCarry += Capacity * FMath::Max(0.0, Seconds) / Drone.RechargeS;
		const int32 Whole = FMath::FloorToInt32(InOutCarry);
		InOutCarry -= Whole;
		return FMath::Min(Capacity, Battery + Whole);
	}
}
