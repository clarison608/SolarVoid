// M6.5 rules (GAME_SPEC 8, owner rulings in docs/DECISIONS.md): cars and motorbikes (arcade driving, fuel, plates,
// damage by Echo stage), gas stations and fuel cans, and the drone's battery.

#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVInventory.h"
#include "SVVehicleRules.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVM65Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	bool LoadM65Data(FAutomationTestBase& Test, FSVGameData& Data)
	{
		TArray<FString> Errors;
		if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
		{
			for (const FString& E : Errors)
			{
				Test.AddError(E);
			}
			return false;
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM65DataTest, "SolarVoid.Core.M6.VehicleData", SVM65Flags)
bool FSVM65DataTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM65Data(*this, Data))
	{
		return false;
	}
	const FSVVehicleData& V = Data.Vehicles;
	const FSVVehicleTypeDef* Car = V.Find(TEXT("car"));
	const FSVVehicleTypeDef* Sturdy = V.Find(TEXT("sturdy_car"));
	const FSVVehicleTypeDef* Bike = V.Find(TEXT("motorbike"));
	if (!TestNotNull(TEXT("car"), Car) || !TestNotNull(TEXT("sturdy car"), Sturdy) || !TestNotNull(TEXT("motorbike"), Bike))
	{
		return false;
	}
	// Owner: car 4 seats, bike 2.
	TestEqual(TEXT("a car seats 4"), Car->Seats.Num(), 4);
	TestEqual(TEXT("a motorbike seats 2"), Bike->Seats.Num(), 2);
	TestTrue(TEXT("cars shield their riders, motorbikes do not"), Car->bShieldsRiders && Sturdy->bShieldsRiders && !Bike->bShieldsRiders);
	TestTrue(TEXT("plates fit cars, not motorbikes"), Car->MaxPlates > 0 && Bike->MaxPlates == 0);
	TestTrue(TEXT("the sturdy car is tougher and slower"), Sturdy->Health > Car->Health && Sturdy->Armour > Car->Armour && Sturdy->MaxSpeedMps < Car->MaxSpeedMps);

	// Owner: stronger cars are rare (except where the military was).
	auto Weight = [&V](FName Zone, FName Type)
	{
		const TArray<TPair<FName, double>>* List = V.TypeWeights.Find(Zone);
		double W = 0.0, Total = 0.0;
		for (const TPair<FName, double>& P : *List)
		{
			Total += P.Value;
			W += P.Key == Type ? P.Value : 0.0;
		}
		return W / Total;
	};
	TestTrue(TEXT("sturdy cars are rare in ordinary places"), Weight(TEXT("default"), TEXT("sturdy_car")) <= 0.1);
	TestTrue(TEXT("plain cars are the most common"), Weight(TEXT("default"), TEXT("car")) > Weight(TEXT("default"), TEXT("motorbike")));
	int32 Sturdies = 0;
	for (int32 I = 0; I < 1000; ++I)
	{
		Sturdies += SolarVoid::Vehicles::PickType(V, TEXT("town"), (I + 0.5) / 1000.0) == TEXT("sturdy_car") ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("a town rolls a sturdy car about 1 in 20 (%d of 1000)"), Sturdies), Sturdies >= 30 && Sturdies <= 70);

	// Fuel cans: common but usually empty at gas stations, now and then full or half full elsewhere.
	int32 EmptyAtStation = 0, FullElsewhere = 0, HalfOrMoreElsewhere = 0;
	for (int32 I = 0; I < 1000; ++I)
	{
		const double Roll = (I + 0.5) / 1000.0;
		EmptyAtStation += SolarVoid::Vehicles::CanFill(V, TEXT("fuel_station"), Roll) == 0.0 ? 1 : 0;
		const double Else = SolarVoid::Vehicles::CanFill(V, TEXT("medium"), Roll);
		FullElsewhere += Else >= 1.0 ? 1 : 0;
		HalfOrMoreElsewhere += Else >= 0.5 ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("cans at gas stations are mostly empty (%d of 1000)"), EmptyAtStation), EmptyAtStation >= 700);
	TestTrue(FString::Printf(TEXT("full cans are rare elsewhere (%d of 1000)"), FullElsewhere), FullElsewhere > 0 && FullElsewhere <= 200);
	TestTrue(TEXT("elsewhere a can is more often filled than at a station"), HalfOrMoreElsewhere > 1000 - EmptyAtStation);
	const FSVLootTable* Station = Data.FindLootTable(TEXT("fuel_station"));
	if (TestNotNull(TEXT("a fuel_station loot table"), Station))
	{
		bool bCan = false, bPump = false;
		for (const FSVLootEntry& E : Station->Entries)
		{
			bCan |= E.Item == V.CanItem;
			bPump |= E.Item == V.PumpItem;
		}
		TestTrue(TEXT("gas stations hold fuel cans and hand pumps"), bCan && bPump);
	}
	const FSVItemDef* Drone = Data.Items.Find(V.Drone.Item);
	TestTrue(TEXT("the drone flies 3 minutes on a charge (GAME_SPEC 8)"), Drone && Drone->Capacity == 180);
	TestEqual(TEXT("the drone's range is 150 m (GAME_SPEC 8)"), V.Drone.RangeM, 150.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM65DrivingTest, "SolarVoid.Core.M6.VehicleRules", SVM65Flags)
bool FSVM65DrivingTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM65Data(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::Vehicles;
	const FSVVehicleData& V = Data.Vehicles;
	const FSVVehicleTypeDef& Car = *V.Find(TEXT("car"));
	const FSVVehicleTypeDef& Sturdy = *V.Find(TEXT("sturdy_car"));

	// Speed: accelerates to the top speed and no further; no fuel, no speed; braking stops it; reverse is slow.
	FSVDriveInput Go;
	Go.Throttle = 1.0f;
	double Speed = 0.0;
	for (int32 I = 0; I < 600; ++I)
	{
		Speed = StepSpeed(V, Car, 0, Speed, Go, 1.0 / 30.0, true);
	}
	TestTrue(FString::Printf(TEXT("a car reaches its top speed (%.1f)"), Speed), FMath::IsNearlyEqual(Speed, Car.MaxSpeedMps, 0.01));
	TestEqual(TEXT("no fuel: no speed from standing"), StepSpeed(V, Car, 0, 0.0, Go, 1.0, false), 0.0);
	TestTrue(TEXT("no fuel: a moving car coasts down"), StepSpeed(V, Car, 0, 10.0, Go, 1.0, false) < 10.0);
	FSVDriveInput Brake;
	Brake.bHandbrake = true;
	TestEqual(TEXT("the brake stops it"), StepSpeed(V, Car, 0, 5.0, Brake, 1.0, true), 0.0);
	FSVDriveInput Back;
	Back.Throttle = -1.0f;
	Speed = 0.0;
	for (int32 I = 0; I < 300; ++I)
	{
		Speed = StepSpeed(V, Car, 0, Speed, Back, 1.0 / 30.0, true);
	}
	TestTrue(TEXT("reverse is slow"), Speed < 0.0 && FMath::IsNearlyEqual(-Speed, Car.ReverseMps, 0.01));
	TestEqual(TEXT("no turning while standing"), TurnRate(Car, 0.0, 1.0), 0.0);
	TestTrue(TEXT("steering turns when moving"), TurnRate(Car, 10.0, 1.0) > 0.0 && TurnRate(Car, 10.0, -1.0) < 0.0);

	// Plates: armour up, speed down (owner ruling), armour capped.
	TestTrue(TEXT("a plate adds armour"), Armour(V, Car, 1) > Armour(V, Car, 0));
	TestTrue(TEXT("a plate slows the car"), MaxSpeed(V, Car, 1) < MaxSpeed(V, Car, 0));
	TestTrue(TEXT("armour never passes max_armour"), Armour(V, Sturdy, 100) <= V.MaxArmour + 1e-9);

	// Damage: plain cars are paper against Echoes of stage 2 and up (owner ruling); stage 1 barely scratches.
	const double Stage1 = DamageTaken(V, Car, 0, 20.0, 1, TEXT("echo"));
	const double Stage2 = DamageTaken(V, Car, 0, 20.0, 2, TEXT("echo"));
	TestTrue(FString::Printf(TEXT("a Faint barely scratches a car (%.0f)"), Stage1), Stage1 < 20.0);
	TestTrue(FString::Printf(TEXT("a stage 2 Echo tears a car apart in a few hits (%.0f of %.0f)"), Stage2, Car.Health), Stage2 * 4.0 >= Car.Health);
	TestTrue(TEXT("a sturdy car takes far less"), DamageTaken(V, Sturdy, 0, 20.0, 2, TEXT("echo")) < Stage2 * 0.7);
	TestTrue(TEXT("plates cut the damage"), DamageTaken(V, Car, 4, 20.0, 2, TEXT("echo")) < Stage2);
	TestTrue(TEXT("bullets hurt a car less than they would a person"), DamageTaken(V, Car, 0, 20.0, 0, TEXT("firearm")) < 20.0);
	TestEqual(TEXT("no crash damage at walking speed"), CrashDamage(V, 3.0), 0.0);
	TestTrue(TEXT("crashing fast hurts"), CrashDamage(V, 20.0) > CrashDamage(V, 10.0) && CrashDamage(V, 10.0) > 0.0);
	TestEqual(TEXT("rolling into someone slowly does nothing"), RamDamage(V, 1.0), 0.0);
	TestTrue(TEXT("running someone over hurts"), RamDamage(V, 15.0) > 50.0);

	// Fuel and the server's move check.
	TestTrue(TEXT("driving uses fuel"), FuelUsed(Car, 1000.0, 0.0, true) > 0.0);
	TestTrue(TEXT("idling uses a little"), FuelUsed(Car, 0.0, 60.0, true) > 0.0 && FuelUsed(Car, 0.0, 60.0, false) == 0.0);
	TestTrue(TEXT("a full tank drives a long way (more than 10 km)"), Car.TankL / FuelUsed(Car, 1000.0, 0.0, true) > 10.0);
	const double Allowed = AllowedMoveM(V, Car, 0, 1.0);
	TestTrue(FString::Printf(TEXT("the server allows a second at top speed (%.1f m)"), Allowed), Allowed >= Car.MaxSpeedMps && Allowed < Car.MaxSpeedMps * 2.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM65JobsTest, "SolarVoid.Core.M6.VehicleJobs", SVM65Flags)
bool FSVM65JobsTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM65Data(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::Vehicles;
	const FSVVehicleData& V = Data.Vehicles;
	const FSVVehicleTypeDef& Car = *V.Find(TEXT("car"));
	const FSVVehicleTypeDef& Bike = *V.Find(TEXT("motorbike"));
	FSVVehicleView View;
	View.Type = &Car;
	View.Fuel = 5.0;
	View.Health = 100.0;
	FString Why, What;
	double Seconds = 0.0;
	auto Can = [&](const FSVInventory& Inv, ESVVehicleJob Job, const FSVVehicleView* Vehicle, int32 Slot, double Litres)
	{
		Why.Reset();
		return CanJob(Data, Inv, Job, Vehicle, Slot, Litres, 16, 100.0, Why, Seconds, What);
	};

	FSVInventory Inv;
	FSVItemStack Empty;
	Empty.Item = V.CanItem;
	Empty.Count = 1;
	Inv.AddStack(Data, Empty, 1, 16, 100.0);
	FSVItemStack Full = Empty;
	Full.Loaded = 20;
	Inv.AddStack(Data, Full, 1, 16, 100.0);
	TestEqual(TEXT("fuel cans stay separate stacks (each holds its own fuel)"), Inv.Stacks.Num(), 2);
	TestFalse(TEXT("an empty can pours nothing"), Can(Inv, ESVVehicleJob::PourCan, &View, 0, -1.0));
	TestTrue(TEXT("a full can pours"), Can(Inv, ESVVehicleJob::PourCan, &View, 1, -1.0));
	TestFalse(TEXT("not without a vehicle beside you"), Can(Inv, ESVVehicleJob::PourCan, nullptr, 1, -1.0));
	FSVVehicleView FullTank = View;
	FullTank.Fuel = Car.TankL;
	TestFalse(TEXT("not into a full tank"), Can(Inv, ESVVehicleJob::PourCan, &FullTank, 1, -1.0));

	// Gas stations need a hand pump (owner ruling) and fuel left.
	TestFalse(TEXT("pumping needs a hand pump"), Can(Inv, ESVVehicleJob::Pump, &View, INDEX_NONE, 300.0));
	Inv.Add(Data, V.PumpItem, 1, 16, 100.0);
	TestTrue(TEXT("with a pump at a station it pumps"), Can(Inv, ESVVehicleJob::Pump, &View, INDEX_NONE, 300.0));
	TestFalse(TEXT("not away from a station"), Can(Inv, ESVVehicleJob::Pump, &View, INDEX_NONE, -1.0));
	TestFalse(TEXT("not from a dry station"), Can(Inv, ESVVehicleJob::Pump, &View, INDEX_NONE, 0.0));
	TestTrue(TEXT("an empty can fills at a station"), Can(Inv, ESVVehicleJob::FillCan, nullptr, 0, 300.0));
	TestFalse(TEXT("a full can does not"), Can(Inv, ESVVehicleJob::FillCan, nullptr, 1, 300.0));

	// Plates: need one carried and room on the car; never on a motorbike.
	TestFalse(TEXT("fitting a plate needs a plate"), Can(Inv, ESVVehicleJob::FitPlate, &View, INDEX_NONE, -1.0));
	Inv.Add(Data, V.PlateItem, 1, 16, 100.0);
	TestTrue(TEXT("with a plate it fits"), Can(Inv, ESVVehicleJob::FitPlate, &View, INDEX_NONE, -1.0));
	FSVVehicleView Plated = View;
	Plated.Plates = Car.MaxPlates;
	TestFalse(TEXT("not past max_plates"), Can(Inv, ESVVehicleJob::FitPlate, &Plated, INDEX_NONE, -1.0));
	TestTrue(TEXT("a plate comes off"), Can(Inv, ESVVehicleJob::RemovePlate, &Plated, INDEX_NONE, -1.0));
	FSVVehicleView BikeView;
	BikeView.Type = &Bike;
	BikeView.Health = Bike.Health;
	TestFalse(TEXT("no plates on a motorbike"), Can(Inv, ESVVehicleJob::FitPlate, &BikeView, INDEX_NONE, -1.0));

	// Repairs cost materials; not on a wreck or a whole vehicle.
	TestFalse(TEXT("repair needs its materials"), Can(Inv, ESVVehicleJob::Repair, &View, INDEX_NONE, -1.0));
	for (const FSVItemCost& Cost : V.RepairCost)
	{
		Inv.Add(Data, Cost.Item, Cost.Count, 16, 100.0);
	}
	TestTrue(TEXT("with materials it repairs"), Can(Inv, ESVVehicleJob::Repair, &View, INDEX_NONE, -1.0));
	FSVVehicleView Whole = View;
	Whole.Health = Car.Health;
	TestFalse(TEXT("not when whole"), Can(Inv, ESVVehicleJob::Repair, &Whole, INDEX_NONE, -1.0));
	FSVVehicleView Wreck = View;
	Wreck.bWrecked = true;
	Wreck.TrunkCount = 1;
	TestFalse(TEXT("a wreck cannot be repaired"), Can(Inv, ESVVehicleJob::Repair, &Wreck, INDEX_NONE, -1.0));
	TestTrue(TEXT("a wreck's trunk can still be searched"), Can(Inv, ESVVehicleJob::Search, &Wreck, INDEX_NONE, -1.0));
	TestFalse(TEXT("an empty trunk has nothing to search"), Can(Inv, ESVVehicleJob::Search, &View, INDEX_NONE, -1.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM65DroneTest, "SolarVoid.Core.M6.DroneBattery", SVM65Flags)
bool FSVM65DroneTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM65Data(*this, Data))
	{
		return false;
	}
	const FSVDroneData& D = Data.Vehicles.Drone;
	double Carry = 0.0;
	int32 Battery = 0;
	for (int32 I = 0; I < int32(D.RechargeS) / 2; ++I)
	{
		Battery = SolarVoid::Vehicles::Recharge(D, Battery, 180, 1.0, Carry);
	}
	TestTrue(FString::Printf(TEXT("half the recharge time, about half a battery (%d)"), Battery), Battery >= 88 && Battery <= 92);
	for (int32 I = 0; I < int32(D.RechargeS); ++I)
	{
		Battery = SolarVoid::Vehicles::Recharge(D, Battery, 180, 1.0, Carry);
	}
	TestEqual(TEXT("a battery never charges past full"), Battery, 180);
	return true;
}

#endif
