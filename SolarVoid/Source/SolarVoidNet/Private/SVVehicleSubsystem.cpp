#include "SVVehicleSubsystem.h"

#include "SVSaveFile.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLootSubsystem.h"
#include "SVSeed.h"
#include "SVVehicle.h"
#include "SVVehicleRules.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"
#include "TimerManager.h"

namespace
{
	constexpr double CmPerM = 100.0;
	constexpr float SaveEveryS = 30.0f;
	constexpr uint64 VehicleSalt = 0x7E41C1E5ull;
	constexpr uint64 StationSalt = 0xF0E1F0E1ull;

	double Lerp2(const FVector2D& Range, double T) { return Range.X + (Range.Y - Range.X) * T; }
}

bool USVVehicleSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

void USVVehicleSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	bServer = InWorld.GetNetMode() != NM_Client && USVZoneManagerSubsystem::IsZoneWorld(&InWorld) && FSVGameData::IsGlobalValid();
	if (!bServer)
	{
		return;
	}
	if (USVZoneManagerSubsystem* Zones = InWorld.GetSubsystem<USVZoneManagerSubsystem>())
	{
		BuiltHandle = Zones->OnZoneBuilt.AddUObject(this, &USVVehicleSubsystem::OnZoneBuilt);
		CollapsedHandle = Zones->OnZoneCollapsed.AddUObject(this, &USVVehicleSubsystem::OnZoneCollapsed);
	}
	InWorld.GetTimerManager().SetTimer(SaveTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { Save(true); }), SaveEveryS, true);
}

void USVVehicleSubsystem::Deinitialize()
{
	if (bServer && bLoaded)
	{
		Save();
	}
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(SaveTimer);
		if (USVZoneManagerSubsystem* Zones = World->GetSubsystem<USVZoneManagerSubsystem>())
		{
			Zones->OnZoneBuilt.Remove(BuiltHandle);
			Zones->OnZoneCollapsed.Remove(CollapsedHandle);
		}
	}
	Super::Deinitialize();
}

FString USVVehicleSubsystem::SavePath() const
{
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FString ZonePath = Zones ? Zones->GetSavePath() : FPaths::ProjectSavedDir() / TEXT("SolarVoid/zones.json");
	return FPaths::GetPath(ZonePath) / (FPaths::GetBaseFilename(ZonePath) + TEXT("_vehicles.json"));
}

ASVVehicle* USVVehicleSubsystem::SpawnVehicle(FName Type, const FVector& Feet, double YawDeg, double Health, double Fuel, int32 Plates, bool bWrecked, const TArray<FSVItemStack>& Trunk)
{
	const FSVVehicleTypeDef* Def = FSVGameData::Get().Vehicles.Find(Type);
	if (!Def)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	const FVector At = Feet + FVector(0.0, 0.0, Def->SizeM.Z * 0.5 * CmPerM + 2.0);
	ASVVehicle* Vehicle = GetWorld()->SpawnActor<ASVVehicle>(ASVVehicle::StaticClass(), At, FRotator(0.0, YawDeg, 0.0), Params);
	if (Vehicle)
	{
		Vehicle->ServerInit(Type, Health, Fuel, Plates, bWrecked, Trunk);
	}
	return Vehicle;
}

void USVVehicleSubsystem::OnZoneBuilt(const FZoneCoord& Coord, bool bRestored)
{
	if (!bLoaded)
	{
		Load();
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVVehicleData& V = Data.Vehicles;
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FSVZoneRuntimeState* State = Zones ? Zones->GetZoneState(Coord) : nullptr;
	const ASVZoneActor* Actor = Zones ? Zones->FindZoneActor(Coord) : nullptr;
	const TSharedPtr<const FSVZoneLayout> Layout = Actor ? Actor->GetLayout() : nullptr;
	if (!State || !Layout.IsValid())
	{
		return;
	}
	const FVector Origin = Zones->GetGrid().ZoneOrigin(Coord);
	const FSavedZone* SavedZone = Saved.Find(Coord);
	const bool bUseSave = SavedZone && SavedZone->Generation == State->Generation;
	const uint64 ZoneSeed = SolarVoid::Seed::Combine(Zones->GetSecretSeed(), SolarVoid::Seed::ZoneSeed(Data.Server.WorldSeed, Coord, State->Generation));

	// Gas stations and their fuel.
	Stations.RemoveAll([&Coord](const FStation& S) { return S.Zone == Coord; });
	for (int32 Index = 0; Index < Layout->FuelStations.Num(); ++Index)
	{
		FStation& S = Stations.AddDefaulted_GetRef();
		S.Zone = Coord;
		S.Index = Index;
		S.Location = Origin + Layout->FuelStations[Index].Center * CmPerM;
		const double* Kept = bUseSave ? SavedZone->Stations.Find(Index) : nullptr;
		FSVRandom Rng(SolarVoid::Seed::Combine(ZoneSeed, StationSalt + uint64(Index)));
		S.Litres = Kept ? *Kept : double(Rng.RangeInt(V.StationFuelL.Min, V.StationFuelL.Max));
	}

	// M6.7: vehicles are spawned a few per frame (a 1,000 m town has dozens).
	struct FPendingCar
	{
		FName Type;
		FVector Feet;
		double Yaw = 0.0;
		double Health = 0.0;
		double Fuel = 0.0;
		int32 Plates = 0;
		bool bWrecked = false;
		TArray<FSVItemStack> Trunk;
	};
	TSharedRef<TArray<FPendingCar>> Cars = MakeShared<TArray<FPendingCar>>();
	if (bUseSave)
	{
		for (const FSavedVehicle& S : SavedZone->Vehicles)
		{
			Cars->Add({ S.Type, S.Location, S.Yaw, S.Health, S.Fuel, S.Plates, S.bWrecked, S.Trunk });
		}
	}
	else if (State->DeadZone == EDeadZone::None)
	{
		for (int32 Index = 0; Index < Layout->VehicleSpots.Num(); ++Index)
		{
			const FSVBox& Spot = Layout->VehicleSpots[Index];
			FSVRandom Rng(SolarVoid::Seed::Combine(ZoneSeed, VehicleSalt + uint64(Index)));
			const FName Type = SolarVoid::Vehicles::PickType(V, State->ProfileType, Rng.NextUnit());
			const FSVVehicleTypeDef* Def = V.Find(Type);
			if (!Def)
			{
				continue;
			}
			const double Fuel = Def->TankL * Lerp2(V.SpawnFuel, Rng.NextUnit());
			const double Health = Def->Health * Lerp2(V.SpawnHealth, Rng.NextUnit());
			TArray<FSVItemStack> Trunk;
			if (Rng.NextUnit() < V.TrunkCanChance && Def->bShieldsRiders)
			{
				// Found in a car: rare full or half full (can_fill "default").
				const FSVItemDef* Can = Data.Items.Find(V.CanItem);
				FSVItemStack Stack;
				Stack.Item = V.CanItem;
				Stack.Count = 1;
				Stack.Loaded = Can ? FMath::RoundToInt32(Can->Capacity * SolarVoid::Vehicles::CanFill(V, NAME_None, Rng.NextUnit())) : 0;
				Trunk.Add(Stack);
			}
			const FVector Feet = Origin + (Spot.Center - FVector(0.0, 0.0, Spot.HalfExtent.Z)) * CmPerM;
			Cars->Add({ Type, Feet, Spot.Rotation.Yaw, Health, Fuel, 0, false, MoveTemp(Trunk) });
		}
	}
	Saved.FindOrAdd(Coord).Generation = State->Generation;
	Saved[Coord].Vehicles.Reset(); // the actors hold them now (the queue flushes before any save)
	Saved[Coord].Stations.Reset();
	const int32 Generation = State->Generation;
	const int32 StationCount = Layout->FuelStations.Num();
	TSharedRef<int32> Next = MakeShared<int32>(0);
	TSharedRef<int32> Count = MakeShared<int32>(0);
	TWeakObjectPtr<USVVehicleSubsystem> WeakThis(this);
	Zones->QueueSwapWork(TEXT("vehicles"), [WeakThis, Coord, Generation, Cars, Next, Count, bUseSave, StationCount]() -> bool
	{
		USVVehicleSubsystem* Self = WeakThis.Get();
		const USVZoneManagerSubsystem* Z = Self ? Self->GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
		const FSVZoneRuntimeState* Now = Z ? Z->GetZoneState(Coord) : nullptr;
		if (!Now || Now->Generation != Generation)
		{
			return true;
		}
		for (int32 K = 0; K < 4 && *Next < Cars->Num(); ++K, ++*Next)
		{
			const FPendingCar& C = (*Cars)[*Next];
			if (Self->SpawnVehicle(C.Type, C.Feet, C.Yaw, C.Health, C.Fuel, C.Plates, C.bWrecked, C.Trunk))
			{
				++*Count;
				++(bUseSave ? Self->Restored : Self->Spawned);
			}
		}
		if (*Next < Cars->Num())
		{
			return false;
		}
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVVehicles: zone %s gen %d: %d vehicle(s) %s, %d gas station(s)"), *Coord.ToString(), Generation, *Count,
			bUseSave ? TEXT("restored") : TEXT("placed"), StationCount);
		return true;
	});
}

void USVVehicleSubsystem::OnZoneCollapsed(const FZoneCoord& Coord)
{
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones)
	{
		return;
	}
	int32 Removed = 0;
	for (TActorIterator<ASVVehicle> It(GetWorld()); It; ++It)
	{
		if (Zones->GetGrid().WorldToZone(It->GetActorLocation()) == Coord)
		{
			for (int32 Seat = 0; Seat < It->NumSeats(); ++Seat)
			{
				if (ASVCharacter* Who = It->GetOccupant(Seat))
				{
					It->ServerUnseat(*Who);
				}
			}
			It->Destroy();
			++Removed;
		}
	}
	Stations.RemoveAll([&Coord](const FStation& S) { return S.Zone == Coord; });
	Saved.Remove(Coord);
	if (Removed > 0)
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVVehicles: zone %s collapsed with %d vehicle(s)"), *Coord.ToString(), Removed);
	}
}

const USVVehicleSubsystem::FStation* USVVehicleSubsystem::StationNear(const FVector& At) const
{
	const double Reach = FSVGameData::Get().Vehicles.StationReachM * CmPerM;
	const FStation* Best = nullptr;
	double BestD = Reach;
	for (const FStation& S : Stations)
	{
		const double D = FVector::Dist2D(S.Location, At);
		if (D <= BestD && FMath::Abs(S.Location.Z - At.Z) < 600.0)
		{
			BestD = D;
			Best = &S;
		}
	}
	return Best;
}

double USVVehicleSubsystem::StationLitres(const FVector& At) const
{
	const FStation* S = StationNear(At);
	return S ? S->Litres : -1.0;
}

double USVVehicleSubsystem::DrawStationFuel(const FVector& At, double Litres)
{
	FStation* S = const_cast<FStation*>(StationNear(At));
	if (!S || Litres <= 0.0)
	{
		return 0.0;
	}
	const double Got = FMath::Min(S->Litres, Litres);
	S->Litres -= Got;
	return Got;
}

bool USVVehicleSubsystem::NearestStation(const FVector& At, FVector& OutLocation, double& OutLitres) const
{
	const FStation* Best = nullptr;
	for (const FStation& S : Stations)
	{
		if (!Best || FVector::DistSquared(S.Location, At) < FVector::DistSquared(Best->Location, At))
		{
			Best = &S;
		}
	}
	if (Best)
	{
		OutLocation = Best->Location;
		OutLitres = Best->Litres;
	}
	return Best != nullptr;
}

TMap<FZoneCoord, USVVehicleSubsystem::FSavedZone> USVVehicleSubsystem::Gather() const
{
	TMap<FZoneCoord, FSavedZone> Out = Saved; // zones not built this session keep what they had
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones)
	{
		return Out;
	}
	for (TActorIterator<ASVVehicle> It(GetWorld()); It; ++It)
	{
		if (!It->GetType() || It->IsActorBeingDestroyed())
		{
			continue;
		}
		const FZoneCoord Coord = Zones->GetGrid().WorldToZone(It->GetActorLocation());
		const FSVZoneRuntimeState* State = Zones->GetZoneState(Coord);
		if (!State)
		{
			continue;
		}
		FSavedZone& Zone = Out.FindOrAdd(Coord);
		if (Zone.Generation != State->Generation)
		{
			Zone = FSavedZone();
			Zone.Generation = State->Generation;
		}
		FSavedVehicle& S = Zone.Vehicles.AddDefaulted_GetRef();
		S.Type = It->GetTypeId();
		S.Location = It->GetActorLocation() - FVector(0.0, 0.0, It->GetHalfExtent().Z);
		S.Yaw = It->GetActorRotation().Yaw;
		S.Health = It->GetHealth();
		S.Fuel = It->GetFuel();
		S.Plates = It->GetPlates();
		S.bWrecked = It->IsWrecked();
		S.Trunk = const_cast<ASVVehicle*>(*It)->GetTrunk();
	}
	for (const FStation& S : Stations)
	{
		if (const FSVZoneRuntimeState* State = Zones->GetZoneState(S.Zone))
		{
			FSavedZone& Zone = Out.FindOrAdd(S.Zone);
			if (Zone.Generation != State->Generation)
			{
				Zone = FSavedZone();
				Zone.Generation = State->Generation;
			}
			Zone.Stations.Add(S.Index, S.Litres);
		}
	}
	return Out;
}

void USVVehicleSubsystem::Save(bool bPeriodic) const
{
	if (!bServer || !bLoaded)
	{
		return;
	}
	// M6.7: vehicles still queued to spawn would be missing from the save (the timer's save waits for the queue instead).
	if (USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>())
	{
		if (bPeriodic && Zones->HasSwapWork())
		{
			return;
		}
		Zones->FlushSwapWork();
	}
	const TMap<FZoneCoord, FSavedZone> All = Gather();
	int32 VehicleCount = 0;
	for (const TPair<FZoneCoord, FSavedZone>& Pair : All)
	{
		VehicleCount += Pair.Value.Vehicles.Num();
	}
	UE_LOG(LogSolarVoidNet, Verbose, TEXT("SVVehicles: saving %d zone(s), %d vehicle(s) (kept %d zone(s), %d in the world) to %s"), All.Num(), VehicleCount, Saved.Num(), CountVehicles(), *SavePath());
	TArray<TSharedPtr<FJsonValue>> ZoneValues;
	for (const TPair<FZoneCoord, FSavedZone>& Pair : All)
	{
		TSharedRef<FJsonObject> Z = MakeShared<FJsonObject>();
		Z->SetNumberField(TEXT("x"), Pair.Key.X);
		Z->SetNumberField(TEXT("y"), Pair.Key.Y);
		Z->SetNumberField(TEXT("generation"), Pair.Value.Generation);
		TArray<TSharedPtr<FJsonValue>> Vehicles;
		for (const FSavedVehicle& S : Pair.Value.Vehicles)
		{
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetStringField(TEXT("type"), S.Type.ToString());
			O->SetArrayField(TEXT("at"), { MakeShared<FJsonValueNumber>(S.Location.X), MakeShared<FJsonValueNumber>(S.Location.Y), MakeShared<FJsonValueNumber>(S.Location.Z) });
			O->SetNumberField(TEXT("yaw"), S.Yaw);
			O->SetNumberField(TEXT("health"), S.Health);
			O->SetNumberField(TEXT("fuel"), S.Fuel);
			O->SetNumberField(TEXT("plates"), S.Plates);
			O->SetBoolField(TEXT("wrecked"), S.bWrecked);
			O->SetArrayField(TEXT("trunk"), USVLootSubsystem::StacksToJson(S.Trunk));
			Vehicles.Add(MakeShared<FJsonValueObject>(O));
		}
		Z->SetArrayField(TEXT("vehicles"), Vehicles);
		TArray<TSharedPtr<FJsonValue>> StationValues;
		for (const TPair<int32, double>& S : Pair.Value.Stations)
		{
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetNumberField(TEXT("index"), S.Key);
			O->SetNumberField(TEXT("litres"), S.Value);
			StationValues.Add(MakeShared<FJsonValueObject>(O));
		}
		Z->SetArrayField(TEXT("stations"), StationValues);
		ZoneValues.Add(MakeShared<FJsonValueObject>(Z));
	}
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);
	Root->SetArrayField(TEXT("zones"), ZoneValues);
	const FString Path = SavePath();
	if (bPeriodic)
	{
		SolarVoid::SaveFile::WriteAsync(Path, Root);
		return;
	}
	SolarVoid::SaveFile::WaitForWrites();
	FString Error;
	if (!SolarVoid::SaveFile::Write(Path, Root, Error))
	{
		UE_LOG(LogSolarVoidNet, Warning, TEXT("Could not save vehicles to %s: %s"), *Path, *Error);
	}
}

void USVVehicleSubsystem::Load(bool bEvenWhenFresh)
{
	bLoaded = true;
	Saved.Reset();
	if (!bEvenWhenFresh && FParse::Param(FCommandLine::Get(), TEXT("SVZoneFresh")))
	{
		return;
	}
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *SavePath()))
	{
		return;
	}
	TSharedPtr<FJsonObject> Root;
	const TArray<TSharedPtr<FJsonValue>>* Zones = nullptr;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("zones"), Zones))
	{
		UE_LOG(LogSolarVoidNet, Warning, TEXT("Vehicle save %s is not valid; placing vehicles again"), *SavePath());
		return;
	}
	const FSVVehicleData& V = FSVGameData::Get().Vehicles;
	for (const TSharedPtr<FJsonValue>& ZoneValue : *Zones)
	{
		const TSharedPtr<FJsonObject> Z = ZoneValue->AsObject();
		if (!Z.IsValid())
		{
			continue;
		}
		const FZoneCoord Coord(Z->GetIntegerField(TEXT("x")), Z->GetIntegerField(TEXT("y")));
		FSavedZone& Zone = Saved.FindOrAdd(Coord);
		Zone.Generation = Z->GetIntegerField(TEXT("generation"));
		const TArray<TSharedPtr<FJsonValue>>* Vehicles = nullptr;
		if (Z->TryGetArrayField(TEXT("vehicles"), Vehicles))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Vehicles)
			{
				const TSharedPtr<FJsonObject> O = Value->AsObject();
				const TArray<TSharedPtr<FJsonValue>>* At = nullptr;
				if (!O.IsValid() || !O->TryGetArrayField(TEXT("at"), At) || At->Num() != 3)
				{
					continue;
				}
				FSavedVehicle S;
				S.Type = FName(*O->GetStringField(TEXT("type")));
				if (!V.Find(S.Type))
				{
					continue; // a type removed from the data since the save
				}
				S.Location = FVector((*At)[0]->AsNumber(), (*At)[1]->AsNumber(), (*At)[2]->AsNumber());
				S.Yaw = O->GetNumberField(TEXT("yaw"));
				S.Health = O->GetNumberField(TEXT("health"));
				S.Fuel = O->GetNumberField(TEXT("fuel"));
				S.Plates = O->GetIntegerField(TEXT("plates"));
				S.bWrecked = O->GetBoolField(TEXT("wrecked"));
				const TArray<TSharedPtr<FJsonValue>>* Trunk = nullptr;
				if (O->TryGetArrayField(TEXT("trunk"), Trunk))
				{
					S.Trunk = USVLootSubsystem::StacksFromJson(*Trunk);
				}
				Zone.Vehicles.Add(S);
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* StationValues = nullptr;
		if (Z->TryGetArrayField(TEXT("stations"), StationValues))
		{
			for (const TSharedPtr<FJsonValue>& Value : *StationValues)
			{
				if (const TSharedPtr<FJsonObject> O = Value->AsObject())
				{
					Zone.Stations.Add(O->GetIntegerField(TEXT("index")), O->GetNumberField(TEXT("litres")));
				}
			}
		}
	}
}

int32 USVVehicleSubsystem::ReloadFromSave()
{
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVVehicles: reload asked: server %d, loaded %d, %d zone(s) kept, %d vehicle(s) in the world"), bServer ? 1 : 0, bLoaded ? 1 : 0, Saved.Num(), CountVehicles());
	Save();
	TArray<ASVVehicle*> All;
	for (TActorIterator<ASVVehicle> It(GetWorld()); It; ++It)
	{
		All.Add(*It);
	}
	for (ASVVehicle* Vehicle : All)
	{
		for (int32 Seat = 0; Seat < Vehicle->NumSeats(); ++Seat)
		{
			if (ASVCharacter* Who = Vehicle->GetOccupant(Seat))
			{
				Vehicle->ServerUnseat(*Who);
			}
		}
		Vehicle->Destroy();
	}
	Stations.Reset();
	Load(true); // what this server just saved, even on a fresh start
	int32 Back = 0;
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	TArray<FZoneCoord> Built;
	for (const TPair<FZoneCoord, FSavedZone>& Pair : Saved)
	{
		if (Zones && Zones->FindZoneActor(Pair.Key))
		{
			Built.Add(Pair.Key);
			Back += Pair.Value.Vehicles.Num();
		}
	}
	for (const FZoneCoord& Coord : Built)
	{
		OnZoneBuilt(Coord, true);
	}
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVVehicles: reloaded from the save: %d vehicle(s) back"), Back);
	return Back;
}

int32 USVVehicleSubsystem::CountVehicles() const
{
	int32 N = 0;
	for (TActorIterator<ASVVehicle> It(GetWorld()); It; ++It)
	{
		++N;
	}
	return N;
}

FString USVVehicleSubsystem::DebugInfo() const
{
	double Litres = 0.0;
	for (const FStation& S : Stations)
	{
		Litres += S.Litres;
	}
	return FString::Printf(TEXT("vehicles %d (placed %d, restored %d), gas stations %d (%.0f L)"), CountVehicles(), Spawned, Restored, Stations.Num(), Litres);
}
