#include "SVLootSubsystem.h"

#include "SVSaveFile.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "EngineUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SVBuildRules.h"
#include "SVBuildSubsystem.h"
#include "SVGameData.h"
#include "SVLootContainer.h"
#include "SVSeed.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"
#include "TimerManager.h"

namespace
{
	constexpr double CmPerM = 100.0;
	constexpr float SaveEveryS = 30.0f;
	const FName LootBox(TEXT("loot_box"));
	const FName LoosePile(TEXT("loose_items"));
	/** Loose items dropped this close to a pile join it. */
	constexpr double MergePileCm = 100.0;

	TArray<TSharedPtr<FJsonValue>> StacksJson(const TArray<FSVItemStack>& Stacks);

	TArray<FSVItemStack> ParseStacks(const TArray<TSharedPtr<FJsonValue>>& Items)
	{
		TArray<FSVItemStack> Out;
		for (const TSharedPtr<FJsonValue>& ItemValue : Items)
		{
			const TSharedPtr<FJsonObject> I = ItemValue->AsObject();
			if (!I.IsValid())
			{
				continue;
			}
			FSVItemStack Stack;
			Stack.Item = FName(*I->GetStringField(TEXT("item")));
			Stack.Count = I->GetIntegerField(TEXT("count"));
			Stack.Loaded = I->GetIntegerField(TEXT("loaded"));
			int32 Wear = 0;
			I->TryGetNumberField(TEXT("wear"), Wear);
			Stack.Wear = FMath::Max(0, Wear);
			int32 Repairs = 0, Reinforced = 0, Honed = 0;
			I->TryGetNumberField(TEXT("repairs"), Repairs);
			I->TryGetNumberField(TEXT("reinforced"), Reinforced);
			I->TryGetNumberField(TEXT("honed"), Honed);
			Stack.Repairs = FMath::Max(0, Repairs);
			Stack.Reinforced = FMath::Max(0, Reinforced);
			Stack.Honed = FMath::Max(0, Honed);
			// Items removed from the data since the save are dropped.
			if (FSVGameData::Get().Items.Find(Stack.Item) && Stack.Count > 0)
			{
				Out.Add(Stack);
			}
		}
		return Out;
	}

	TSharedRef<FJsonObject> StackJson(const FSVItemStack& S)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("item"), S.Item.ToString());
		O->SetNumberField(TEXT("count"), S.Count);
		O->SetNumberField(TEXT("loaded"), S.Loaded);
		if (S.Wear > 0) { O->SetNumberField(TEXT("wear"), S.Wear); }
		if (S.Repairs > 0) { O->SetNumberField(TEXT("repairs"), S.Repairs); }
		if (S.Reinforced > 0) { O->SetNumberField(TEXT("reinforced"), S.Reinforced); }
		if (S.Honed > 0) { O->SetNumberField(TEXT("honed"), S.Honed); }
		return O;
	}

	TArray<TSharedPtr<FJsonValue>> StacksJson(const TArray<FSVItemStack>& Stacks)
	{
		TArray<TSharedPtr<FJsonValue>> Items;
		for (const FSVItemStack& Stack : Stacks)
		{
			Items.Add(MakeShared<FJsonValueObject>(StackJson(Stack)));
		}
		return Items;
	}
}

TArray<TSharedPtr<FJsonValue>> USVLootSubsystem::StacksToJson(const TArray<FSVItemStack>& Stacks)
{
	return StacksJson(Stacks);
}

TArray<FSVItemStack> USVLootSubsystem::StacksFromJson(const TArray<TSharedPtr<FJsonValue>>& Items)
{
	return ParseStacks(Items);
}

bool USVLootSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

void USVLootSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	bServer = InWorld.GetNetMode() != NM_Client && USVZoneManagerSubsystem::IsZoneWorld(&InWorld) && FSVGameData::IsGlobalValid();
	if (!bServer)
	{
		return;
	}
	if (USVZoneManagerSubsystem* Zones = InWorld.GetSubsystem<USVZoneManagerSubsystem>())
	{
		BuiltHandle = Zones->OnZoneBuilt.AddUObject(this, &USVLootSubsystem::OnZoneBuilt);
		CollapsedHandle = Zones->OnZoneCollapsed.AddUObject(this, &USVLootSubsystem::OnZoneCollapsed);
	}
	InWorld.GetTimerManager().SetTimer(SaveTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { Save(true); }), SaveEveryS, true);
	InWorld.GetTimerManager().SetTimer(SunTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { TickSun(); }),
		float(FMath::Max(0.5, FSVGameData::Get().SunDamage.CheckIntervalS)), true);
}

void USVLootSubsystem::Deinitialize()
{
	if (bServer && bLoaded)
	{
		Save();
	}
	if (UWorld* World = GetWorld())
	{
		if (USVZoneManagerSubsystem* Zones = World->GetSubsystem<USVZoneManagerSubsystem>())
		{
			Zones->OnZoneBuilt.Remove(BuiltHandle);
			Zones->OnZoneCollapsed.Remove(CollapsedHandle);
		}
	}
	Super::Deinitialize();
}

FString USVLootSubsystem::SavePath() const
{
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FString ZonePath = Zones ? Zones->GetSavePath() : FPaths::ProjectSavedDir() / TEXT("SolarVoid/zones.json");
	return FPaths::GetPath(ZonePath) / (FPaths::GetBaseFilename(ZonePath) + TEXT("_loot.json"));
}

void USVLootSubsystem::Load()
{
	bLoaded = true;
	if (FParse::Param(FCommandLine::Get(), TEXT("SVZoneFresh")))
	{
		return;
	}
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *SavePath()))
	{
		return;
	}
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		UE_LOG(LogSolarVoidNet, Warning, TEXT("Loot save %s is not valid JSON; rolling loot again"), *SavePath());
		return;
	}
	const TArray<TSharedPtr<FJsonValue>>* Zones = nullptr;
	if (!Root->TryGetArrayField(TEXT("zones"), Zones))
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& ZoneValue : *Zones)
	{
		const TSharedPtr<FJsonObject> Z = ZoneValue->AsObject();
		if (!Z.IsValid())
		{
			continue;
		}
		const FZoneCoord Coord(Z->GetIntegerField(TEXT("x")), Z->GetIntegerField(TEXT("y")));
		// M5: built chests and loose piles.
		const TArray<TSharedPtr<FJsonValue>>* Chests = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Piles = nullptr;
		const bool bChests = Z->TryGetArrayField(TEXT("chests"), Chests);
		const bool bPiles = Z->TryGetArrayField(TEXT("piles"), Piles);
		if (bChests || bPiles)
		{
			FSavedChests& Extra = SavedChests.FindOrAdd(Coord);
			Extra.Generation = Z->GetIntegerField(TEXT("generation"));
			for (int32 I = 0; bChests && I < Chests->Num(); ++I)
			{
				const TSharedPtr<FJsonObject> C = (*Chests)[I]->AsObject();
				const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
				if (C.IsValid() && C->TryGetArrayField(TEXT("items"), Items))
				{
					Extra.Chests.Add(C->GetIntegerField(TEXT("piece")), ParseStacks(*Items));
				}
			}
			for (int32 I = 0; bPiles && I < Piles->Num(); ++I)
			{
				const TSharedPtr<FJsonObject> P = (*Piles)[I]->AsObject();
				const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
				if (P.IsValid() && P->TryGetArrayField(TEXT("items"), Items))
				{
					FSavedPile& Pile = Extra.Piles.AddDefaulted_GetRef();
					Pile.Location = FVector(P->GetNumberField(TEXT("x")), P->GetNumberField(TEXT("y")), P->GetNumberField(TEXT("z")));
					Pile.SunExposedS = P->GetNumberField(TEXT("sun_s"));
					Pile.Items = ParseStacks(*Items);
				}
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* Boxes = nullptr;
		if (!Z->TryGetArrayField(TEXT("boxes"), Boxes))
		{
			continue;
		}
		FSavedZone& Zone = Saved.Add(Coord);
		Zone.Generation = Z->GetIntegerField(TEXT("generation"));
		for (const TSharedPtr<FJsonValue>& BoxValue : *Boxes)
		{
			const TSharedPtr<FJsonObject> B = BoxValue->AsObject();
			const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
			if (!B.IsValid() || !B->TryGetArrayField(TEXT("items"), Items))
			{
				continue;
			}
			FSavedBox& Box = Zone.Boxes.AddDefaulted_GetRef();
			Box.Index = B->GetIntegerField(TEXT("index"));
			Box.Items = ParseStacks(*Items);
		}
	}
}

void USVLootSubsystem::Save(bool bPeriodic) const
{
	if (!bServer || !bLoaded)
	{
		return;
	}
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones)
	{
		return;
	}
	// M6.7: boxes still queued to spawn would be missing from the save. The timer's save waits for the queue (the next one
	// comes soon enough); any other save finishes the queue first.
	if (bPeriodic && Zones->HasSwapWork())
	{
		return;
	}
	Zones->FlushSwapWork();
	TMap<FZoneCoord, TArray<const ASVLootContainer*>> ByZone;
	TMap<FZoneCoord, TArray<const ASVLootContainer*>> ChestsByZone;
	TMap<FZoneCoord, TArray<const ASVLootContainer*>> PilesByZone;
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		if (!IsValid(*It))
		{
			continue;
		}
		if (It->SaveIndex != INDEX_NONE)
		{
			ByZone.FindOrAdd(Zones->ZoneAt(It->GetActorLocation())).Add(*It);
		}
		else if (It->ChestPieceId != INDEX_NONE)
		{
			ChestsByZone.FindOrAdd(It->ChestZone).Add(*It);
		}
		else if (It->GetObjectKind() == LoosePile && !It->IsEmpty())
		{
			PilesByZone.FindOrAdd(Zones->ZoneAt(It->GetActorLocation())).Add(*It);
		}
	}
	TSet<FZoneCoord> AllZones;
	for (const auto& P : ByZone) { AllZones.Add(P.Key); }
	for (const auto& P : ChestsByZone) { AllZones.Add(P.Key); }
	for (const auto& P : PilesByZone) { AllZones.Add(P.Key); }
	for (const auto& P : SavedChests) { AllZones.Add(P.Key); }
	TArray<TSharedPtr<FJsonValue>> ZoneValues;
	for (const FZoneCoord& Coord : AllZones)
	{
		const TPair<FZoneCoord, TArray<const ASVLootContainer*>> Pair(Coord, ByZone.FindRef(Coord));
		const FSVZoneRuntimeState* State = Zones->GetZoneState(Pair.Key);
		if (!State)
		{
			continue;
		}
		TSharedRef<FJsonObject> Z = MakeShared<FJsonObject>();
		Z->SetNumberField(TEXT("x"), Pair.Key.X);
		Z->SetNumberField(TEXT("y"), Pair.Key.Y);
		Z->SetNumberField(TEXT("generation"), State->Generation);
		TArray<TSharedPtr<FJsonValue>> Boxes;
		for (const ASVLootContainer* Container : Pair.Value)
		{
			TSharedRef<FJsonObject> B = MakeShared<FJsonObject>();
			B->SetNumberField(TEXT("index"), Container->SaveIndex);
			TArray<TSharedPtr<FJsonValue>> Items;
			for (const FSVItemStack& Stack : const_cast<ASVLootContainer*>(Container)->GetContents().Stacks)
			{
				Items.Add(MakeShared<FJsonValueObject>(StackJson(Stack)));
			}
			B->SetArrayField(TEXT("items"), Items);
			Boxes.Add(MakeShared<FJsonValueObject>(B));
		}
		if (ByZone.Contains(Coord))
		{
			Z->SetArrayField(TEXT("boxes"), Boxes);
		}
		// M5: chests and piles. Saved entries not yet claimed (their zone is not rebuilt yet) are kept.
		TArray<TSharedPtr<FJsonValue>> ChestValues;
		TArray<TSharedPtr<FJsonValue>> PileValues;
		TSet<int32> LiveChests;
		for (const ASVLootContainer* Chest : ChestsByZone.FindRef(Coord))
		{
			LiveChests.Add(Chest->ChestPieceId);
			TSharedRef<FJsonObject> C = MakeShared<FJsonObject>();
			C->SetNumberField(TEXT("piece"), Chest->ChestPieceId);
			C->SetArrayField(TEXT("items"), StacksJson(const_cast<ASVLootContainer*>(Chest)->GetContents().Stacks));
			ChestValues.Add(MakeShared<FJsonValueObject>(C));
		}
		for (const ASVLootContainer* Pile : PilesByZone.FindRef(Coord))
		{
			TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
			const FVector L = Pile->GetActorLocation();
			P->SetNumberField(TEXT("x"), L.X);
			P->SetNumberField(TEXT("y"), L.Y);
			P->SetNumberField(TEXT("z"), L.Z);
			P->SetNumberField(TEXT("sun_s"), Pile->SunExposedS);
			P->SetArrayField(TEXT("items"), StacksJson(const_cast<ASVLootContainer*>(Pile)->GetContents().Stacks));
			PileValues.Add(MakeShared<FJsonValueObject>(P));
		}
		if (const FSavedChests* Pending = SavedChests.Find(Coord); Pending && Pending->Generation == State->Generation)
		{
			for (const TPair<int32, TArray<FSVItemStack>>& C : Pending->Chests)
			{
				if (!LiveChests.Contains(C.Key))
				{
					TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
					J->SetNumberField(TEXT("piece"), C.Key);
					J->SetArrayField(TEXT("items"), StacksJson(C.Value));
					ChestValues.Add(MakeShared<FJsonValueObject>(J));
				}
			}
			for (const FSavedPile& Pile : Pending->Piles)
			{
				TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
				P->SetNumberField(TEXT("x"), Pile.Location.X);
				P->SetNumberField(TEXT("y"), Pile.Location.Y);
				P->SetNumberField(TEXT("z"), Pile.Location.Z);
				P->SetNumberField(TEXT("sun_s"), Pile.SunExposedS);
				P->SetArrayField(TEXT("items"), StacksJson(Pile.Items));
				PileValues.Add(MakeShared<FJsonValueObject>(P));
			}
		}
		Z->SetArrayField(TEXT("chests"), ChestValues);
		Z->SetArrayField(TEXT("piles"), PileValues);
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
		UE_LOG(LogSolarVoidNet, Warning, TEXT("Could not save loot to %s: %s"), *Path, *Error);
	}
}

ASVLootContainer* USVLootSubsystem::SpawnContainer(FName Kind, const FVector& Feet, const TArray<FSVItemStack>& Contents, bool bDestroyWhenEmpty)
{
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	const FRotator Facing(0.0, FMath::FRandRange(0.0, 360.0), 0.0);
	ASVLootContainer* Container = GetWorld()->SpawnActor<ASVLootContainer>(ASVLootContainer::StaticClass(), FTransform(Facing, Feet), Params);
	if (Container)
	{
		Container->ServerSetup(Kind, Contents, bDestroyWhenEmpty);
	}
	return Container;
}

int32 USVLootSubsystem::CountContainers(FName Kind) const
{
	int32 Count = 0;
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		Count += (IsValid(*It) && It->GetObjectKind() == Kind) ? 1 : 0;
	}
	return Count;
}

void USVLootSubsystem::OnZoneBuilt(const FZoneCoord& Coord, bool bRestored)
{
	if (!bLoaded)
	{
		Load();
	}
	const double StartedAt = FPlatformTime::Seconds();
	const FSVGameData& Data = FSVGameData::Get();
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FSVZoneRuntimeState* State = Zones ? Zones->GetZoneState(Coord) : nullptr;
	const ASVZoneActor* Actor = Zones ? Zones->FindZoneActor(Coord) : nullptr;
	const TSharedPtr<const FSVZoneLayout> Layout = Actor ? Actor->GetLayout() : nullptr;
	if (!State || !Layout.IsValid())
	{
		return;
	}
	const FSVZoneTypeDef* Type = Data.Zones.FindType(State->ProfileType);
	// M5: loose piles saved in this generation lie where they were, with their sun time.
	if (FSavedChests* Extra = SavedChests.Find(Coord); Extra && Extra->Generation == State->Generation)
	{
		for (const FSavedPile& Pile : Extra->Piles)
		{
			if (!Pile.Items.IsEmpty() && DropLooseItems(Pile.Location, Pile.Items, Pile.SunExposedS))
			{
				++Stats.PilesRestored;
			}
		}
		Extra->Piles.Reset();
	}
	// Dead zones hold no loot (zones.json "none").
	const FSVLootTable* Table = (Type && State->DeadZone == EDeadZone::None) ? Data.FindLootTable(Type->Loot) : nullptr;
	if (!Table)
	{
		return;
	}
	const FSavedZone* SavedZone = Saved.Find(Coord);
	const bool bUseSave = SavedZone && SavedZone->Generation == State->Generation;
	const uint64 ZoneSeed = SolarVoid::Seed::Combine(Zones->GetSecretSeed(), SolarVoid::Seed::ZoneSeed(Data.Server.WorldSeed, Coord, State->Generation));
	const FVector Origin = Zones->GetGrid().ZoneOrigin(Coord);
	// M6.7: the contents are rolled now; the boxes are spawned a few per frame (a 1,000 m zone has ~100 of them).
	struct FPendingBox
	{
		FVector Feet;
		TArray<FSVItemStack> Contents;
		int32 Index = 0;
		FName ExtraTable;
		uint64 ExtraSeed = 0;
	};
	TSharedRef<TArray<FPendingBox>> Boxes = MakeShared<TArray<FPendingBox>>();
	for (int32 Index = 0; Index < Layout->LootContainers.Num(); ++Index)
	{
		TArray<FSVItemStack> Contents;
		// M6.5: the boxes at a gas station roll from their own table.
		const FSVLootTable* BoxTable = Table;
		if (Layout->LootContainers[Index].Kind == TEXT("fuel_station"))
		{
			if (const FSVLootTable* Station = Data.FindLootTable(TEXT("fuel_station"))) { BoxTable = Station; }
		}
		if (bUseSave)
		{
			const FSavedBox* Box = SavedZone->Boxes.FindByPredicate([Index](const FSavedBox& B) { return B.Index == Index; });
			if (!Box)
			{
				continue; // gone before the restart
			}
			Contents = Box->Items;
			++Stats.BoxesRestored;
		}
		else
		{
			Contents = SolarVoid::Loot::Roll(Data, *BoxTable, SolarVoid::Seed::Combine(ZoneSeed, uint64(Index) + 0x10071ull));
			++Stats.BoxesRolled;
		}
		if (Contents.ContainsByPredicate([&Data](const FSVItemStack& S) { return S.Item == Data.Items.CatalystItem; }))
		{
			++Stats.CatalystInBoxes;
			UE_LOG(LogSolarVoidNet, Error, TEXT("SVLootViolation: a loot box in zone %s held Catalyst; removed (only Echoes drop Catalyst)"), *Coord.ToString());
			Contents.RemoveAll([&Data](const FSVItemStack& S) { return S.Item == Data.Items.CatalystItem; });
		}
		FPendingBox& Box = Boxes->AddDefaulted_GetRef();
		Box.Feet = Origin + Layout->LootContainers[Index].Location * CmPerM;
		Box.Contents = MoveTemp(Contents);
		Box.Index = Index;
		if (!bUseSave)
		{
			Box.ExtraTable = BoxTable->Id;
			Box.ExtraSeed = SolarVoid::Seed::Combine(ZoneSeed, uint64(Index) + 0x5ca7ull);
		}
	}
	Saved.Remove(Coord);
	const int32 Generation = State->Generation;
	const FString How = bUseSave ? TEXT("restored") : TEXT("rolled");
	const FName TableId = Table->Id;
	const double RollMs = (FPlatformTime::Seconds() - StartedAt) * 1000.0;
	TSharedRef<int32> Next = MakeShared<int32>(0);
	TSharedRef<int32> Spawned = MakeShared<int32>(0);
	TWeakObjectPtr<USVLootSubsystem> WeakThis(this);
	Zones->QueueSwapWork(TEXT("loot boxes"), [WeakThis, Coord, Generation, Boxes, Next, Spawned, How, TableId, RollMs]() -> bool
	{
		USVLootSubsystem* Self = WeakThis.Get();
		const USVZoneManagerSubsystem* Z = Self ? Self->GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
		const FSVZoneRuntimeState* Now = Z ? Z->GetZoneState(Coord) : nullptr;
		if (!Now || Now->Generation != Generation)
		{
			return true; // the zone moved on: these boxes belong to an old generation
		}
		for (int32 K = 0; K < 8 && *Next < Boxes->Num(); ++K, ++*Next)
		{
			FPendingBox& Box = (*Boxes)[*Next];
			if (ASVLootContainer* Container = Self->SpawnContainer(LootBox, Box.Feet, Box.Contents, false))
			{
				Container->SaveIndex = Box.Index;
				Container->SaveZoneKey = Coord.ToString();
				Container->ExtraRollTable = Box.ExtraTable;
				Container->ExtraRollSeed = Box.ExtraSeed;
				++*Spawned;
			}
		}
		if (*Next < Boxes->Num())
		{
			return false;
		}
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVLoot: zone %s gen %d: %d loot box(es) %s from table %s (rolled in %.1f ms, spawned a few per frame)"),
			*Coord.ToString(), Generation, *Spawned, *How, *TableId.ToString(), RollMs);
		return true;
	});
}

void USVLootSubsystem::OnZoneCollapsed(const FZoneCoord& Coord)
{
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones)
	{
		return;
	}
	// Everything lying in the zone goes with it: boxes, bodies, dropped Catalyst (GAME_SPEC 3.3, 6.3).
	int32 Cleared = 0;
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		if (IsValid(*It) && Zones->ZoneAt(It->GetActorLocation()) == Coord)
		{
			It->Destroy();
			++Cleared;
		}
	}
	Stats.BoxesCleared += Cleared;
	Saved.Remove(Coord);
	SavedChests.Remove(Coord);
	if (Cleared > 0)
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVLoot: zone %s collapsed; %d container(s) removed"), *Coord.ToString(), Cleared);
	}
}

ASVLootContainer* USVLootSubsystem::DropLooseItems(const FVector& Feet, const TArray<FSVItemStack>& Items, double SunExposedS)
{
	if (Items.IsEmpty())
	{
		return nullptr;
	}
	const FSVGameData& Data = FSVGameData::Get();
	// Join a pile lying right here, so a broken chest leaves one heap and not many.
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		if (IsValid(*It) && It->GetObjectKind() == LoosePile && FVector::Dist(It->GetActorLocation(), Feet) <= MergePileCm)
		{
			for (const FSVItemStack& S : Items)
			{
				It->GetContents().AddStack(Data, S, S.Count, -1, -1.0);
			}
			It->SunExposedS = FMath::Min(It->SunExposedS, SunExposedS);
			It->ServerContentsChanged();
			return *It;
		}
	}
	ASVLootContainer* Pile = SpawnContainer(LoosePile, Feet, Items, true);
	if (Pile)
	{
		Pile->SunExposedS = SunExposedS;
		++Stats.PilesDropped;
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVLoose: %d stack(s) dropped at %s"), Items.Num(), *Feet.ToCompactString());
	}
	return Pile;
}

bool USVLootSubsystem::TakeSavedChest(const FZoneCoord& Zone, int32 Generation, int32 PieceId, TArray<FSVItemStack>& OutItems)
{
	if (!bLoaded)
	{
		Load();
	}
	FSavedChests* Extra = SavedChests.Find(Zone);
	if (!Extra || Extra->Generation != Generation)
	{
		return false;
	}
	return Extra->Chests.RemoveAndCopyValue(PieceId, OutItems);
}

int32 USVLootSubsystem::CountPiles() const
{
	return CountContainers(LoosePile);
}

void USVLootSubsystem::TickSun()
{
	const FSVGameData& Data = FSVGameData::Get();
	const USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	const double Step = FMath::Max(0.5, Data.SunDamage.CheckIntervalS);
	TArray<ASVLootContainer*> Gone;
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		ASVLootContainer* Pile = *It;
		if (!IsValid(Pile) || Pile->GetObjectKind() != LoosePile)
		{
			continue;
		}
		// GAME_SPEC 9.4: time under a roof does not count; damage already taken stays.
		const bool bRoof = Build && Build->IsRunning() && Build->HasRoof(Pile->GetActorLocation() + FVector(0.0, 0.0, 60.0), Pile);
		if (!bRoof)
		{
			Pile->SunExposedS += Step;
		}
		double Worst = 0.0;
		TArray<FSVItemStack>& Stacks = Pile->GetContents().Stacks;
		for (int32 I = Stacks.Num() - 1; I >= 0; --I)
		{
			const FSVItemDef* Def = Data.Items.Find(Stacks[I].Item);
			// Items have no durability yet, so they count as full (sun_damage.json).
			const double Life = SolarVoid::BuildRules::SunSurvivalSeconds(Data, Def ? Def->Tier : NAME_None, 1.0);
			const double Fraction = Life > 0.0 ? Pile->SunExposedS / Life : 1.0;
			if (Fraction >= 1.0)
			{
				UE_LOG(LogSolarVoidNet, Log, TEXT("SVLoose: %d %s at %s crumbled in the sun after %.0f s"), Stacks[I].Count, *Stacks[I].Item.ToString(),
					*Pile->GetActorLocation().ToCompactString(), Pile->SunExposedS);
				Stacks.RemoveAt(I);
				++Stats.StacksSunLost;
				continue;
			}
			Worst = FMath::Max(Worst, Fraction);
		}
		if (Stacks.IsEmpty())
		{
			Gone.Add(Pile);
			continue;
		}
		Pile->ServerSetSunLook(uint8(SolarVoid::BuildRules::SunLook(Data.SunDamage, Worst)));
	}
	for (ASVLootContainer* Pile : Gone)
	{
		Pile->ServerContentsChanged(); // empty: it destroys itself
	}
}

FString USVLootSubsystem::DebugInfo() const
{
	return FString::Printf(TEXT("loot boxes=%d (rolled %d, restored %d, cleared %d) bodies=%d catalyst_drops=%d loose_piles=%d catalyst_in_boxes=%d"),
		CountContainers(LootBox), Stats.BoxesRolled, Stats.BoxesRestored, Stats.BoxesCleared, CountContainers(TEXT("player_body")),
		CountContainers(TEXT("catalyst_drop")), CountPiles(), Stats.CatalystInBoxes);
}
