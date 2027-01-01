// M6.5 vehicle check (Scripts/RunVehicleTest.ps1, GAME_SPEC 8 and the owner's M6.5 rulings). One client, ordinary
// requests and held keys:
//   0    in the Anchor, a car is put 5 m in front of the client with 10 L of fuel;
//   1    E on it: the client drives it;
//   2    W held: the car moves more than 20 m and uses fuel; A/D held: it turns;
//   3    braked to a stop; with an empty tank W does nothing;
//   4    E: out; a fuel can (20 L) poured in takes its time and fills the tank;
//   5    a plate fitted: the top speed drops;
//   6    the car repaired with its materials;
//   7    out in zone (1, 2), a fresh car; a Faint is made 30 m ahead and the car runs it over until it dies;
//   8    an Echo of stage 2 strikes the driver: the car takes it, the driver does not; a big hit wrecks it and throws the
//        driver out;
//   9    the server reloads its vehicles from the save: the wreck is still there, still wrecked;
//   10   back in the Anchor, a drone launched (Z), flown forward (moves) and landed (Z) out there: walked to and picked up;
//   11   flown out of range: it comes down out there (not in the hands);
//   12   shot down: gone, with nothing back;
//   13   at a gas station an empty can is filled with a hand pump, then fuel pumped into an empty motorbike.
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVDrone.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerController.h"
#include "SVVehicle.h"
#include "SVVehicleRules.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	void VehicleAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	int32 VehicleCount(const ASVCharacter& Body, FName Item)
	{
		int32 N = 0;
		for (const FSVNetItem& S : Body.GetInventory())
		{
			N += S.Item == Item ? S.Count : 0;
		}
		return N;
	}

	int32 VehicleSlot(const ASVCharacter& Body, FName Item)
	{
		return Body.GetInventory().IndexOfByPredicate([Item](const FSVNetItem& S) { return S.Item == Item; });
	}

	ASVVehicle* NearestVehicle(UWorld* World, const FVector& At, double MaxCm)
	{
		ASVVehicle* Best = nullptr;
		double BestD = MaxCm;
		for (TActorIterator<ASVVehicle> It(World); It; ++It)
		{
			const double D = FVector::Dist(It->GetActorLocation(), At);
			if (It->GetType() && D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}

	/** Metres from the body to the vehicle's hull. */
	double HullDistance(const ASVVehicle& Vehicle, const FVector& At)
	{
		const FVector Local = Vehicle.GetActorTransform().InverseTransformPositionNoScale(At);
		const FVector Half = Vehicle.GetHalfExtent();
		return FVector::Dist(Local, FVector(FMath::Clamp(Local.X, -Half.X, Half.X), FMath::Clamp(Local.Y, -Half.Y, Half.Y), FMath::Clamp(Local.Z, -Half.Z, Half.Z))) / 100.0;
	}

	const FZoneCoord VehicleAnchor(2, 2);
	/** Where the Faint is run into (Echoes do not stay in the Anchor). */
	const FZoneCoord VehicleField(1, 2);
	bool bVNewCar = false;
	TWeakObjectPtr<ASVLifeCharacter> VFaint;
	FVector VFaintAt = FVector::ZeroVector;
	// Numbers carried between steps.
	double VStartFuel = 0.0;
	double VStartYaw = 0.0;
	double VBest = 0.0;
	FVector VStart = FVector::ZeroVector;
}

void USVNetCheckSubsystem::TickVehicle(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	ASVPlayerController* SVPC = Cast<ASVPlayerController>(PC);
	auto Fail = [&](const FString& Why)
	{
		if (SVPC) { SVPC->SetTestInput(false); }
		Finish(false, FString::Printf(TEXT("vehicle step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	if (Body->IsDead())
	{
		Fail(TEXT("the client died"));
		return;
	}
	if (!SVPC || Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVVehicleData& V = Data.Vehicles;
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	auto Next = [&](const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: vehicle step %d done: %s"), Step, *Note);
		Step += 1;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		ArsenalValue = 0.0;
		ArsenalSkill = 0.0;
		ArsenalMark = FVector::ZeroVector;
		SVPC->SetTestInput(false);
	};
	auto Notice = [&]()
	{
		float At = 0.0f;
		return Body->GetHitText(At);
	};
	// A job asked for and then finished (as in the craft check).
	auto JobDone = [&]() -> bool
	{
		if (Body->GetCraft().Kind != 0)
		{
			ArsenalSkill = 1.0;
			return false;
		}
		if (ArsenalSkill == 1.0)
		{
			ArsenalSkill = 2.0;
			ActionCooldown = 1.0;
			return false;
		}
		return ArsenalSkill == 2.0 && ActionCooldown <= 0.0;
	};
	if (StepSeconds > 60.0)
	{
		Fail(FString::Printf(TEXT("took longer than 60 s (last notice '%s')"), *Notice()));
		return;
	}
	ASVVehicle* Car = Cast<ASVVehicle>(Target.Get());

	switch (Step)
	{
	case 0: // In the Anchor, where no Echo wanders in to stop a job.
		if (Grid.WorldToZone(Body->GetActorLocation()) != VehicleAnchor)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; VehicleAdmin(PC, TEXT("sv.Admin.Teleport me 2 2")); }
			StepSeconds = 0.0;
			break;
		}
		if (StepSeconds < 3.0)
		{
			break;
		}
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			VehicleAdmin(PC, TEXT("sv.Admin.SetAttribute me endurance 100"));
			VehicleAdmin(PC, TEXT("sv.Admin.SpawnVehicle me car 10 1"));
		}
		if (ASVVehicle* Found = NearestVehicle(World, Body->GetActorLocation(), 900.0); Found && Found->GetTypeId() == TEXT("car") && FMath::IsNearlyEqual(Found->GetFuel(), 10.0, 0.5))
		{
			Target = Found;
			Next(FString::Printf(TEXT("a car in front (%s, %.1f m to its side)"), *Found->GetName(), HullDistance(*Found, Body->GetActorLocation())));
		}
		break;

	case 1: // Walk up to it and press E while looking at it.
		if (!Car)
		{
			Fail(TEXT("the car is gone"));
			return;
		}
		if (Body->GetVehicle() == Car)
		{
			if (!Body->IsDriving())
			{
				Fail(TEXT("in the car but not in the driver's seat"));
				return;
			}
			Next(TEXT("E: driving the car"));
			break;
		}
		{
			const FVector ToCar = Car->GetActorLocation() - Body->GetPawnViewLocation();
			PC->SetControlRotation(ToCar.Rotation());
			if (HullDistance(*Car, Body->GetActorLocation()) > V.EnterReachM - 0.8)
			{
				SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			}
			else
			{
				SVPC->SetTestInput(false);
				if (ActionCooldown <= 0.0)
				{
					ActionCooldown = 1.5;
					Body->RequestInteract();
				}
			}
		}
		break;

	case 2: // W held: more than 20 m, fuel used; then A held: it turns.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			VStart = Car->GetActorLocation();
			VStartFuel = Car->GetFuel();
		}
		if (ArsenalValue == 1.0)
		{
			SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			const double Moved = FVector::Dist2D(Car->GetActorLocation(), VStart) / 100.0;
			if (Moved > 20.0)
			{
				ArsenalValue = 2.0;
				VBest = Moved;
				VStartYaw = Car->GetActorRotation().Yaw;
				ArsenalMark = FVector(StepSeconds, Car->GetSpeed(), 0.0);
			}
			else if (StepSeconds > 20.0)
			{
				Fail(FString::Printf(TEXT("W held 20 s moved the car only %.1f m (speed %.1f, fuel %.2f)"), Moved, Car->GetSpeed(), Car->GetFuel()));
				return;
			}
			break;
		}
		SVPC->SetTestInput(true, FVector2D(-1.0, 1.0));
		{
			const double Turned = FMath::Abs(FRotator::NormalizeAxis(Car->GetActorRotation().Yaw - VStartYaw));
			if (Turned > 30.0)
			{
				if (Car->GetFuel() >= VStartFuel)
				{
					Fail(FString::Printf(TEXT("driving used no fuel (%.3f -> %.3f L)"), VStartFuel, Car->GetFuel()));
					return;
				}
				Next(FString::Printf(TEXT("drove %.1f m in %.1f s (%.0f km/h), turned %.0f deg; fuel %.3f -> %.3f L"), VBest, ArsenalMark.X, ArsenalMark.Y * 3.6, Turned, VStartFuel, Car->GetFuel()));
			}
			else if (StepSeconds > ArsenalMark.X + 10.0)
			{
				Fail(FString::Printf(TEXT("steering for 10 s turned the car only %.0f deg"), Turned));
				return;
			}
		}
		break;

	case 3: // Brake to a stop; an empty tank goes nowhere.
		if (ArsenalValue == 0.0)
		{
			SVPC->SetTestInput(true, FVector2D::ZeroVector, true);
			if (FMath::Abs(Car->GetSpeed()) < 0.2 && StepSeconds > 1.0)
			{
				ArsenalValue = 1.0;
				ArsenalSkill = StepSeconds;
				VehicleAdmin(PC, TEXT("sv.Admin.Vehicle me fuel 0"));
			}
			break;
		}
		if (ArsenalValue == 1.0 && Car->GetFuel() <= 0.0 && StepSeconds > ArsenalSkill + 1.0)
		{
			ArsenalValue = 2.0;
			ArsenalSkill = StepSeconds;
			VStart = Car->GetActorLocation();
		}
		if (ArsenalValue == 2.0)
		{
			SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			if (StepSeconds > ArsenalSkill + 3.0)
			{
				const double Moved = FVector::Dist2D(Car->GetActorLocation(), VStart) / 100.0;
				if (Moved > 1.0)
				{
					Fail(FString::Printf(TEXT("with an empty tank W moved the car %.1f m"), Moved));
					return;
				}
				Next(FString::Printf(TEXT("braked to a stop; empty tank: W for 3 s moved it %.2f m"), Moved));
			}
		}
		break;

	case 4: // Out, then a 20 L fuel can poured in.
		if (Body->GetVehicle())
		{
			if (ActionCooldown <= 0.0)
			{
				ActionCooldown = 1.5;
				Body->RequestInteract();
			}
			break;
		}
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 1.5;
			VehicleAdmin(PC, TEXT("sv.Admin.Give me fuel_can 1"));
			VehicleAdmin(PC, TEXT("sv.Admin.SetLoaded me fuel_can 20"));
			break;
		}
		if (ArsenalValue == 1.0 && ActionCooldown <= 0.0)
		{
			const int32 Slot = VehicleSlot(*Body, V.CanItem);
			if (Slot == INDEX_NONE || Body->GetInventory()[Slot].Loaded != 20)
			{
				if (StepSeconds > 6.0) { Fail(TEXT("the full fuel can never arrived")); }
				break;
			}
			ArsenalValue = 2.0;
			ArsenalMark.Z = StepSeconds;
			Body->RequestVehicleJob(uint8(ESVVehicleJob::PourCan), Car, Slot);
		}
		if (ArsenalValue == 2.0)
		{
			if (ArsenalSkill == 0.0 && StepSeconds > ArsenalMark.Z + 3.0 && Body->GetCraft().Kind == 0)
			{
				Fail(FString::Printf(TEXT("pouring never started: '%s'"), *Notice()));
				return;
			}
			if (JobDone())
			{
				const int32 Slot = VehicleSlot(*Body, V.CanItem);
				if (!FMath::IsNearlyEqual(Car->GetFuel(), 20.0, 0.5) || Slot == INDEX_NONE || Body->GetInventory()[Slot].Loaded != 0)
				{
					Fail(FString::Printf(TEXT("after pouring: tank %.1f L, can %d L"), Car->GetFuel(), Slot == INDEX_NONE ? -1 : Body->GetInventory()[Slot].Loaded));
					return;
				}
				Next(FString::Printf(TEXT("out; poured a 20 L can in (tank %.1f L, can empty, %.1f s)"), Car->GetFuel(), StepSeconds - ArsenalMark.Z - 1.0));
			}
		}
		break;

	case 5: // A plate.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 1.5;
			VehicleAdmin(PC, TEXT("sv.Admin.Give me vehicle_plate 1"));
			break;
		}
		if (ArsenalValue == 1.0 && ActionCooldown <= 0.0 && VehicleCount(*Body, V.PlateItem) == 1)
		{
			ArsenalValue = 2.0;
			Body->RequestVehicleJob(uint8(ESVVehicleJob::FitPlate), Car, INDEX_NONE);
		}
		if (ArsenalValue == 2.0 && JobDone())
		{
			const FSVVehicleTypeDef& Type = *Car->GetType();
			if (Car->GetPlates() != 1 || VehicleCount(*Body, V.PlateItem) != 0)
			{
				Fail(FString::Printf(TEXT("after fitting: plates %d, carried %d ('%s')"), Car->GetPlates(), VehicleCount(*Body, V.PlateItem), *Notice()));
				return;
			}
			Next(FString::Printf(TEXT("fitted a plate: top speed %.1f -> %.1f m/s, armour %.2f"), SolarVoid::Vehicles::MaxSpeed(V, Type, 0), SolarVoid::Vehicles::MaxSpeed(V, Type, 1),
				SolarVoid::Vehicles::Armour(V, Type, 1)));
		}
		break;

	case 6: // Repair.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 1.5;
			VehicleAdmin(PC, TEXT("sv.Admin.Vehicle me health 100"));
			for (const FSVItemCost& Cost : V.RepairCost)
			{
				VehicleAdmin(PC, FString::Printf(TEXT("sv.Admin.Give me %s %d"), *Cost.Item.ToString(), Cost.Count));
			}
			break;
		}
		if (ArsenalValue == 1.0 && ActionCooldown <= 0.0 && FMath::IsNearlyEqual(Car->GetHealth(), 100.0, 0.5))
		{
			ArsenalValue = 2.0;
			Body->RequestVehicleJob(uint8(ESVVehicleJob::Repair), Car, INDEX_NONE);
		}
		if (ArsenalValue == 2.0 && JobDone())
		{
			const double Want = 100.0 + Car->GetType()->Health * V.RepairFraction;
			if (!FMath::IsNearlyEqual(Car->GetHealth(), Want, 1.0))
			{
				Fail(FString::Printf(TEXT("after the repair the car has %.0f, not %.0f ('%s')"), Car->GetHealth(), Want, *Notice()));
				return;
			}
			Next(FString::Printf(TEXT("repaired: 100 -> %.0f"), Car->GetHealth()));
		}
		break;

	case 7: // Out in zone (1, 2) a fresh car; a Faint ahead; run into it.
	{
		if (!bVNewCar)
		{
			if (Grid.WorldToZone(Body->GetActorLocation()) != VehicleField)
			{
				if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; VehicleAdmin(PC, TEXT("sv.Admin.Teleport me 1 2")); }
				ArsenalMark.X = StepSeconds;
				break;
			}
			if (StepSeconds < ArsenalMark.X + 2.0)
			{
				break;
			}
			if (ArsenalMark.Y == 0.0)
			{
				ArsenalMark.Y = 1.0;
				VehicleAdmin(PC, TEXT("sv.Admin.SpawnVehicle me car 20 1"));
			}
			ASVVehicle* Fresh = NearestVehicle(World, Body->GetActorLocation(), 900.0);
			if (Fresh && Fresh != Car && FMath::IsNearlyEqual(Fresh->GetFuel(), 20.0, 0.5))
			{
				Target = Fresh;
				bVNewCar = true;
				ActionCooldown = 0.0;
			}
			break;
		}
		if (Body->GetVehicle() != Car)
		{
			PC->SetControlRotation((Car->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
			if (HullDistance(*Car, Body->GetActorLocation()) > V.EnterReachM - 0.8)
			{
				SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			}
			else if (ActionCooldown <= 0.0)
			{
				SVPC->SetTestInput(false);
				ActionCooldown = 1.5;
				Body->RequestInteract();
			}
			break;
		}
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			VBest = 0.0;
			ArsenalMark.Z = StepSeconds;
			const FVector At = (Car->GetActorLocation() + Car->GetActorForwardVector().GetSafeNormal2D() * 3000.0) / 100.0;
			VFaintAt = At * 100.0;
			VFaint = nullptr;
			VehicleAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 1"), At.X, At.Y));
			break;
		}
		// The Faint just made: the nearest Echo to where it was asked for, then that one only.
		ASVLifeCharacter* Echo = VFaint.Get();
		if (!Echo && VBest == 0.0)
		{
			double Closest = 2500.0;
			for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
			{
				const double D = FVector::Dist2D(It->GetActorLocation(), VFaintAt);
				if (It->SVIsEcho() && D < Closest) // (SVIsAlive asks the server's sim: not on a client)
				{
					Closest = D;
					Echo = *It;
				}
			}
			VFaint = Echo;
		}
		const double BestD = Echo ? FVector::Dist(Echo->GetActorLocation(), Car->GetActorLocation()) : 0.0;		if (ArsenalValue == 1.0 && !Echo && VBest == 0.0)
		{
			if (StepSeconds > ArsenalMark.Z + 12.0)
			{
				Fail(TEXT("no Faint appeared ahead of the car"));
				return;
			}
			break;
		}
		VBest = 1.0; // a Faint was seen
		if (ArsenalValue == 1.0 && Echo)
		{
			const FVector Local = Car->GetActorTransform().InverseTransformPositionNoScale(Echo->GetActorLocation());
			const double Angle = FMath::RadiansToDegrees(FMath::Atan2(Local.Y, Local.X));
			// Charge it; when it is behind, turn round going forward (full lock) first. Pinned against something (a crash
			// into a parked car or a wall), back off for 1.5 s with the wheel the other way, then try again.
			VStuckS = FMath::Abs(Car->GetSpeed()) < 0.5 && VReverseS <= 0.0 ? VStuckS + DeltaTime : 0.0;
			if (VStuckS > 2.0)
			{
				VStuckS = 0.0;
				VReverseS = 1.5;
			}
			if (VReverseS > 0.0)
			{
				VReverseS -= DeltaTime;
				SVPC->SetTestInput(true, FVector2D(-FMath::Sign(Angle), -1.0));
			}
			else
			{
				SVPC->SetTestInput(true, FVector2D(FMath::Abs(Angle) > 35.0 ? FMath::Sign(Angle) : FMath::Clamp(Angle / 20.0, -1.0, 1.0), 1.0));
			}
			if (FMath::FloorToInt32(StepSeconds) != FMath::FloorToInt32(StepSeconds - DeltaTime))
			{
				UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: ram: car %s speed %.1f, Faint %.1f m at %.0f deg (%s)"), *(Car->GetActorLocation() / 100.0).ToCompactString(), Car->GetSpeed(),
					BestD / 100.0, Angle, *(Echo->GetActorLocation() / 100.0).ToCompactString());
			}
			ArsenalSkill = FMath::Max(ArsenalSkill, FMath::Abs(Car->GetSpeed()));
		}
		// Done when the Faint is gone (run over and killed).
		if (ArsenalValue == 1.0 && !Echo)
		{
			ArsenalValue = 2.0;
			ArsenalMark.Y = StepSeconds;
		}
		if (ArsenalValue == 2.0)
		{
			SVPC->SetTestInput(true, FVector2D::ZeroVector, true);
			if (FMath::Abs(Car->GetSpeed()) < 0.3 && StepSeconds > ArsenalMark.Y + 1.0)
			{
				Next(FString::Printf(TEXT("a fresh car in zone (1, 2); ran a Faint over and killed it (top %.1f m/s)"), ArsenalSkill));
			}
		}
		else if (StepSeconds > ArsenalMark.Z + 40.0)
		{
			Fail(FString::Printf(TEXT("never reached the Faint (%s)"), Echo ? *FString::Printf(TEXT("%.1f m away"), BestD / 100.0) : TEXT("none seen")));
			return;
		}
		break;
	}

	case 8: // An Echo of stage 2 strikes the driver: the car takes it. Then a big hit wrecks it and throws the driver out.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ArsenalMark = FVector(Car->GetHealth(), Body->GetVitals().Health, StepSeconds);
			VehicleAdmin(PC, TEXT("sv.Admin.HitVehicle me 20 2"));
			break;
		}
		if (ArsenalValue == 1.0 && StepSeconds > ArsenalMark.Z + 1.5)
		{
			const double Took = ArsenalMark.X - Car->GetHealth();
			const double Want = SolarVoid::Vehicles::DamageTaken(V, *Car->GetType(), Car->GetPlates(), 20.0, 2, TEXT("echo"));
			if (!FMath::IsNearlyEqual(Took, Want, 1.0) || Body->GetVitals().Health < ArsenalMark.Y - 0.5)
			{
				Fail(FString::Printf(TEXT("a stage 2 hit: car took %.1f (want %.1f), driver %.1f -> %.1f"), Took, Want, ArsenalMark.Y, Body->GetVitals().Health));
				return;
			}
			LoopNotes.Add(FString::Printf(TEXT("a stage 2 Echo's 20 hit the car for %.1f, the driver for nothing"), Took));
			ArsenalValue = 2.0;
			ArsenalMark = FVector(Car->GetHealth(), Body->GetVitals().Health, StepSeconds);
			VehicleAdmin(PC, TEXT("sv.Admin.HitVehicle me 500 3"));
			break;
		}
		if (ArsenalValue == 2.0 && Car->IsWrecked() && !Body->GetVehicle() && StepSeconds > ArsenalMark.Z + 1.0)
		{
			const double Lost = ArsenalMark.Y - Body->GetVitals().Health;
			if (Lost < V.DestroyedEjectDamage * 0.5)
			{
				Fail(FString::Printf(TEXT("thrown from the wreck but hurt only %.1f"), Lost));
				return;
			}
			Next(FString::Printf(TEXT("a big hit wrecked the car; the driver was thrown out and hurt %.1f"), Lost));
		}
		break;

	case 10: // Back in the Anchor, a drone: launch, fly, land out there, fetch it.
		if (Grid.WorldToZone(Body->GetActorLocation()) != VehicleAnchor)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; VehicleAdmin(PC, TEXT("sv.Admin.Teleport me 2 2")); }
			StepSeconds = 0.0;
			break;
		}
		if (ArsenalValue == 0.0 && StepSeconds > 2.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 1.5;
			VehicleAdmin(PC, TEXT("sv.Admin.SetStat me health 100"));
			VehicleAdmin(PC, TEXT("sv.Admin.Give me drone 1"));
			VehicleAdmin(PC, TEXT("sv.Admin.SetLoaded me drone 180"));
			break;
		}
		if (ArsenalValue == 1.0 && ActionCooldown <= 0.0)
		{
			const int32 Slot = VehicleSlot(*Body, V.Drone.Item);
			if (Slot != INDEX_NONE && Body->GetInventory()[Slot].Loaded == 180)
			{
				ArsenalValue = 2.0;
				ActionCooldown = 2.0;
				Body->RequestDrone();
			}
			break;
		}
		if (ArsenalValue == 2.0)
		{
			if (ASVDrone* Drone = Body->GetDrone())
			{
				ArsenalValue = 3.0;
				VStart = Drone->GetActorLocation();
				ArsenalMark.Z = StepSeconds;
			}
			else if (ActionCooldown <= 0.0)
			{
				Fail(FString::Printf(TEXT("the drone never flew: '%s'"), *Notice()));
				return;
			}
			break;
		}
		if (ArsenalValue == 3.0)
		{
			SVPC->SetTestInput(true, FVector2D(0.0, 1.0), true);
			ASVDrone* Drone = Body->GetDrone();
			if (!Drone)
			{
				Fail(TEXT("the drone came down by itself"));
				return;
			}
			if (StepSeconds > ArsenalMark.Z + 3.0)
			{
				VBest = FVector::Dist(Drone->GetActorLocation(), VStart) / 100.0;
				if (VBest < 10.0)
				{
					Fail(FString::Printf(TEXT("3 s of flying moved the drone %.1f m"), VBest));
					return;
				}
				ArsenalValue = 4.0;
				VStart = Drone->GetActorLocation();
				SVPC->SetTestInput(false);
				Body->RequestDrone();
			}
			break;
		}
		if (ArsenalValue == 4.0 && !Body->GetDrone())
		{
			if (VehicleCount(*Body, V.Drone.Item) == 1)
			{
				Next(FString::Printf(TEXT("drone launched, flew %.1f m in 3 s, landed and picked up"), VBest));
				break;
			}
			// Landed out there: walk to it and pick it up.
			ASVLootContainer* Pile = nullptr;
			double BestD = 2000.0;
			for (TActorIterator<ASVLootContainer> It(World); It; ++It)
			{
				const double D = FVector::Dist2D(It->GetActorLocation(), VStart);
				if (It->GetObjectKind() == TEXT("loose_items") && D < BestD)
				{
					BestD = D;
					Pile = *It;
				}
			}
			if (!Pile)
			{
				// Picked up: the pile goes before the inventory that holds the drone arrives.
				if (ArsenalSkill > 0.0 ? StepSeconds > ArsenalSkill + 6.0 : StepSeconds > ArsenalMark.Z + 10.0)
				{
					Fail(ArsenalSkill > 0.0 ? FString(TEXT("the pile went but the drone never reached the hands")) : FString(TEXT("the landed drone lies nowhere to be seen")));
					return;
				}
				break;
			}
			ArsenalSkill = StepSeconds; // last seen
			PC->SetControlRotation((Pile->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
			if (FVector::Dist2D(Pile->GetActorLocation(), Body->GetActorLocation()) > 130.0)
			{
				SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			}
			else
			{
				SVPC->SetTestInput(false);
				if (ActionCooldown <= 0.0)
				{
					ActionCooldown = 1.5;
					Body->RequestInteract();
				}
			}
		}
		break;

	case 11: // Out of range: it comes down out there.
		if (ArsenalValue == 0.0 && StepSeconds > 1.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 2.0;
			VehicleAdmin(PC, TEXT("sv.Admin.SetLoaded me drone 180"));
			Body->RequestDrone();
			break;
		}
		if (ArsenalValue == 1.0)
		{
			if (Body->GetDrone())
			{
				ArsenalValue = 2.0;
			}
			else if (ActionCooldown <= 0.0 && StepSeconds > 6.0)
			{
				Fail(FString::Printf(TEXT("the drone never flew again: '%s'"), *Notice()));
				return;
			}
			break;
		}
		if (ArsenalValue == 2.0)
		{
			SVPC->SetTestInput(true, FVector2D(0.0, 1.0), StepSeconds < 6.0);
			if (ASVDrone* Drone = Body->GetDrone())
			{
				VBest = FMath::Max(VBest, Drone->GetRangeM());
				break;
			}
			SVPC->SetTestInput(false);
			if (VehicleCount(*Body, V.Drone.Item) != 0)
			{
				Fail(FString::Printf(TEXT("out of range the drone came back to the hands (%.0f m)"), VBest));
				return;
			}
			Next(FString::Printf(TEXT("flown to %.0f m: out of range it came down out there ('%s')"), VBest, *Notice()));
		}
		break;

	case 12: // Shot down.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 1.5;
			VehicleAdmin(PC, TEXT("sv.Admin.Give me drone 1"));
			VehicleAdmin(PC, TEXT("sv.Admin.SetLoaded me drone 180"));
			break;
		}
		if (ArsenalValue == 1.0 && ActionCooldown <= 0.0 && VehicleCount(*Body, V.Drone.Item) == 1)
		{
			ArsenalValue = 2.0;
			ActionCooldown = 2.0;
			Body->RequestDrone();
			break;
		}
		if (ArsenalValue == 2.0 && Body->GetDrone() && ActionCooldown <= 0.0)
		{
			ArsenalValue = 3.0;
			ActionCooldown = 1.5;
			VehicleAdmin(PC, TEXT("sv.Admin.HitDrone me 100"));
			break;
		}
		if (ArsenalValue == 3.0 && ActionCooldown <= 0.0 && !Body->GetDrone())
		{
			if (VehicleCount(*Body, V.Drone.Item) != 0)
			{
				Fail(TEXT("a drone shot down came back to the hands"));
				return;
			}
			Next(FString::Printf(TEXT("drone shot down ('%s')"), *Notice()));
		}
		break;

	case 13: // A gas station: fill an empty can with a hand pump, then pump fuel into an empty motorbike.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 3.0;
			VehicleAdmin(PC, TEXT("sv.Admin.GoToFuelStation me"));
			VehicleAdmin(PC, TEXT("sv.Admin.Give me hand_pump 1"));
			VehicleAdmin(PC, TEXT("sv.Admin.Give me fuel_can 1"));
			VehicleAdmin(PC, TEXT("sv.Admin.SetLoaded me fuel_can 0"));
			break;
		}
		if (ArsenalValue == 1.0 && ActionCooldown <= 0.0)
		{
			const int32 Slot = VehicleSlot(*Body, V.CanItem);
			if (Body->GetFuelStationLitres() < 0 || Slot == INDEX_NONE || VehicleCount(*Body, V.PumpItem) != 1)
			{
				if (StepSeconds > 10.0) { Fail(FString::Printf(TEXT("not at a gas station with a pump and a can (station %d L)"), Body->GetFuelStationLitres())); }
				break;
			}
			ArsenalValue = 2.0;
			VStartFuel = Body->GetFuelStationLitres();
			Body->RequestVehicleJob(uint8(ESVVehicleJob::FillCan), nullptr, Slot);
			break;
		}
		if (ArsenalValue == 2.0 && JobDone())
		{
			const int32 Slot = VehicleSlot(*Body, V.CanItem);
			const int32 Cap = Data.Items.Find(V.CanItem)->Capacity;
			if (Slot == INDEX_NONE || Body->GetInventory()[Slot].Loaded != Cap || Body->GetFuelStationLitres() > VStartFuel - Cap + 1)
			{
				Fail(FString::Printf(TEXT("filling the can: can %d L, station %.0f -> %d L ('%s')"), Slot == INDEX_NONE ? -1 : Body->GetInventory()[Slot].Loaded, VStartFuel, Body->GetFuelStationLitres(), *Notice()));
				return;
			}
			LoopNotes.Add(FString::Printf(TEXT("at a gas station filled an empty can with the hand pump (%d L; station %.0f -> %d L)"), Cap, VStartFuel, Body->GetFuelStationLitres()));
			ArsenalValue = 3.0;
			ArsenalSkill = 0.0;
			VehicleAdmin(PC, TEXT("sv.Admin.SpawnVehicle me motorbike 0 1"));
			break;
		}
		if (ArsenalValue == 3.0)
		{
			ASVVehicle* Bike = ArsenalMark.X > 0.0 && Car ? Car : NearestVehicle(World, Body->GetActorLocation(), 900.0);
			if (!Bike || Bike->GetTypeId() != TEXT("motorbike") || (ArsenalMark.X == 0.0 && Bike->GetFuel() > 0.0))
			{
				break;
			}
			Target = Bike;
			PC->SetControlRotation((Bike->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
			if (HullDistance(*Bike, Body->GetActorLocation()) > V.ActionReachM - 1.5)
			{
				SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
				break;
			}
			SVPC->SetTestInput(false);
			ArsenalValue = 4.0;
			VStartFuel = Body->GetFuelStationLitres();
			Body->RequestVehicleJob(uint8(ESVVehicleJob::Pump), Bike, INDEX_NONE);
			break;
		}
		if (ArsenalValue == 4.0 && Car && JobDone())
		{
			const double Tank = Car->GetType()->TankL;
			if (!FMath::IsNearlyEqual(Car->GetFuel(), Tank, 0.5) && Notice().Contains(TEXT("hurt")) && ArsenalMark.X < 3.0)
			{
				// An Echo wandered in and the hit stopped the job (as it should): pump again, up to three times.
				ArsenalMark.X += 1.0;
				LoopNotes.Add(FString::Printf(TEXT("pumping stopped by a hit ('%s'); again"), *Notice()));
				ArsenalValue = 3.0;
				ArsenalSkill = 0.0;
				break;
			}
			if (!FMath::IsNearlyEqual(Car->GetFuel(), Tank, 0.5))
			{
				Fail(FString::Printf(TEXT("pumping: the motorbike has %.1f of %.0f L ('%s')"), Car->GetFuel(), Tank, *Notice()));
				return;
			}
			Next(FString::Printf(TEXT("pumped %.0f L into an empty motorbike (station %.0f -> %d L)"), Tank, VStartFuel, Body->GetFuelStationLitres()));
			Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		}
		break;

	case 9: // The server reloads its vehicles: the wreck is still there.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ArsenalMark = Car ? Car->GetActorLocation() : Body->GetActorLocation();
			ActionCooldown = 3.0;
			VehicleAdmin(PC, TEXT("sv.Vehicle.ReloadFromSave"));
			break;
		}
		if (ActionCooldown <= 0.0)
		{
			ASVVehicle* Back = NearestVehicle(World, ArsenalMark, 300.0);
			if (Back && Back != Car && Back->IsWrecked())
			{
				Next(FString::Printf(TEXT("reloaded from the save: the wreck is back as %s, %.1f m from where it was"), *Back->GetName(), FVector::Dist(Back->GetActorLocation(), ArsenalMark) / 100.0));
			}
			else if (StepSeconds > 10.0)
			{
				Fail(Back ? FString::Printf(TEXT("the vehicle back from the save is %s"), Back == Car ? TEXT("the old actor") : TEXT("not wrecked")) : FString(TEXT("no vehicle back where the wreck was")));
				return;
			}
		}
		break;

	default:
		break;
	}
}
