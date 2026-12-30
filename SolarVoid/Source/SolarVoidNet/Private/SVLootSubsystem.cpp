#include "SVLootSubsystem.h"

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

	TSharedRef<FJsonObject> StackJson(const FSVItemStack& S)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("item"), S.Item.ToString());
		O->SetNumberField(TEXT("count"), S.Count);
		O->SetNumberField(TEXT("loaded"), S.Loaded);
		return O;
	}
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
	InWorld.GetTimerManager().SetTimer(SaveTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { Save(); }), SaveEveryS, true);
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
		const TArray<TSharedPtr<FJsonValue>>* Boxes = nullptr;
		if (!Z.IsValid() || !Z->TryGetArrayField(TEXT("boxes"), Boxes))
		{
			continue;
		}
		FSavedZone& Zone = Saved.Add(FZoneCoord(Z->GetIntegerField(TEXT("x")), Z->GetIntegerField(TEXT("y"))));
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
			for (const TSharedPtr<FJsonValue>& ItemValue : *Items)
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
				// Items removed from the data since the save are dropped.
				if (FSVGameData::Get().Items.Find(Stack.Item) && Stack.Count > 0)
				{
					Box.Items.Add(Stack);
				}
			}
		}
	}
}

void USVLootSubsystem::Save() const
{
	if (!bServer || !bLoaded)
	{
		return;
	}
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones)
	{
		return;
	}
	TMap<FZoneCoord, TArray<const ASVLootContainer*>> ByZone;
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		if (It->SaveIndex != INDEX_NONE && IsValid(*It))
		{
			ByZone.FindOrAdd(Zones->ZoneAt(It->GetActorLocation())).Add(*It);
		}
	}
	TArray<TSharedPtr<FJsonValue>> ZoneValues;
	for (const TPair<FZoneCoord, TArray<const ASVLootContainer*>>& Pair : ByZone)
	{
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
		Z->SetArrayField(TEXT("boxes"), Boxes);
		ZoneValues.Add(MakeShared<FJsonValueObject>(Z));
	}
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);
	Root->SetArrayField(TEXT("zones"), ZoneValues);
	FString Text;
	FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Text));
	const FString Path = SavePath();
	const FString Temp = Path + TEXT(".tmp");
	if (!FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) || !IFileManager::Get().Move(*Path, *Temp, true, true))
	{
		UE_LOG(LogSolarVoidNet, Warning, TEXT("Could not save loot to %s"), *Path);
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
	if (Type && Type->bPermanent)
	{
		SpawnBank(Coord);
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
	int32 Spawned = 0;
	for (int32 Index = 0; Index < Layout->LootContainers.Num(); ++Index)
	{
		TArray<FSVItemStack> Contents;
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
			Contents = SolarVoid::Loot::Roll(Data, *Table, SolarVoid::Seed::Combine(ZoneSeed, uint64(Index) + 0x10071ull));
			++Stats.BoxesRolled;
		}
		if (Contents.ContainsByPredicate([&Data](const FSVItemStack& S) { return S.Item == Data.Items.CatalystItem; }))
		{
			++Stats.CatalystInBoxes;
			UE_LOG(LogSolarVoidNet, Error, TEXT("SVLootViolation: a loot box in zone %s held Catalyst; removed (only Echoes drop Catalyst)"), *Coord.ToString());
			Contents.RemoveAll([&Data](const FSVItemStack& S) { return S.Item == Data.Items.CatalystItem; });
		}
		if (ASVLootContainer* Container = SpawnContainer(LootBox, Origin + Layout->LootContainers[Index].Location * CmPerM, Contents, false))
		{
			Container->SaveIndex = Index;
			Container->SaveZoneKey = Coord.ToString();
			++Spawned;
		}
	}
	Saved.Remove(Coord);
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVLoot: zone %s gen %d: %d loot box(es) %s from table %s"), *Coord.ToString(), State->Generation, Spawned,
		bUseSave ? TEXT("restored") : TEXT("rolled"), *Table->Id.ToString());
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
	if (Cleared > 0)
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVLoot: zone %s collapsed; %d container(s) removed"), *Coord.ToString(), Cleared);
	}
}

void USVLootSubsystem::SpawnBank(const FZoneCoord& Coord)
{
	if (const TWeakObjectPtr<ASVBank>* Existing = Banks.Find(Coord); Existing && Existing->IsValid())
	{
		return;
	}
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FSVGameData& Data = FSVGameData::Get();
	// A little south of the centre, on reachable ground, so it is the first thing a player sees in the Anchor.
	const double SizeM = Data.Server.ZoneSizeMeters;
	FVector Feet;
	if (!Zones || !Zones->FindGroundNear(Coord, FVector2D(SizeM * 0.5, SizeM * 0.5 - 8.0), Feet, false))
	{
		UE_LOG(LogSolarVoidNet, Error, TEXT("SVBank: no reachable ground for the Bank in zone %s"), *Coord.ToString());
		return;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ASVBank* Bank = GetWorld()->SpawnActor<ASVBank>(ASVBank::StaticClass(), FTransform(FRotator::ZeroRotator, Feet), Params);
	Banks.Add(Coord, Bank);
	++Stats.Banks;
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVBank: Bank placed in zone %s at %s"), *Coord.ToString(), *Feet.ToCompactString());
}

FString USVLootSubsystem::DebugInfo() const
{
	return FString::Printf(TEXT("loot boxes=%d (rolled %d, restored %d, cleared %d) bodies=%d catalyst_drops=%d banks=%d catalyst_in_boxes=%d"),
		CountContainers(LootBox), Stats.BoxesRolled, Stats.BoxesRestored, Stats.BoxesCleared, CountContainers(TEXT("player_body")),
		CountContainers(TEXT("catalyst_drop")), Stats.Banks, Stats.CatalystInBoxes);
}
