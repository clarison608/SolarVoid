#include "SVCharacterRecord.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "SVGameData.h"
#include "SVRules.h"

namespace
{
	using FJsonVals = TArray<TSharedPtr<FJsonValue>>;

	TSharedPtr<FJsonValue> Num(double V) { return MakeShared<FJsonValueNumber>(V); }
	TSharedPtr<FJsonValue> Str(const FString& V) { return MakeShared<FJsonValueString>(V); }

	FJsonVals IntList(const TArray<int32>& Values)
	{
		FJsonVals Out;
		for (const int32 V : Values) { Out.Add(Num(V)); }
		return Out;
	}

	TArray<int32> ReadIntList(const FJsonObject& O, const TCHAR* Key)
	{
		TArray<int32> Out;
		const FJsonVals* Values = nullptr;
		if (O.TryGetArrayField(Key, Values))
		{
			for (const TSharedPtr<FJsonValue>& V : *Values) { Out.Add(V.IsValid() ? int32(V->AsNumber()) : 0); }
		}
		return Out;
	}

	TSharedRef<FJsonObject> InventoryToJson(const FSVInventory& Inv)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		FJsonVals Stacks;
		for (const FSVItemStack& S : Inv.Stacks)
		{
			TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("item"), S.Item.ToString());
			J->SetNumberField(TEXT("count"), S.Count);
			if (S.Loaded > 0) { J->SetNumberField(TEXT("loaded"), S.Loaded); }
			if (S.Wear > 0) { J->SetNumberField(TEXT("wear"), S.Wear); }
			if (S.Repairs > 0) { J->SetNumberField(TEXT("repairs"), S.Repairs); }
			if (S.Reinforced > 0) { J->SetNumberField(TEXT("reinforced"), S.Reinforced); }
			if (S.Honed > 0) { J->SetNumberField(TEXT("honed"), S.Honed); }
			Stacks.Add(MakeShared<FJsonValueObject>(J));
		}
		O->SetArrayField(TEXT("stacks"), Stacks);
		return O;
	}

	void InventoryFromJson(const FJsonObject* O, const FSVGameData& Data, FSVInventory& Out)
	{
		Out.Clear();
		const FJsonVals* Stacks = nullptr;
		if (!O || !O->TryGetArrayField(TEXT("stacks"), Stacks))
		{
			return;
		}
		for (const TSharedPtr<FJsonValue>& V : *Stacks)
		{
			const TSharedPtr<FJsonObject>* J = nullptr;
			if (!V.IsValid() || !V->TryGetObject(J))
			{
				continue;
			}
			FSVItemStack S;
			S.Item = FName(*(*J)->GetStringField(TEXT("item")));
			S.Count = int32((*J)->GetNumberField(TEXT("count")));
			double Loaded = 0.0;
			(*J)->TryGetNumberField(TEXT("loaded"), Loaded);
			S.Loaded = int32(Loaded);
			double Wear = 0.0;
			(*J)->TryGetNumberField(TEXT("wear"), Wear);
			S.Wear = FMath::Max(0, int32(Wear));
			double Repairs = 0.0, Reinforced = 0.0, Honed = 0.0;
			(*J)->TryGetNumberField(TEXT("repairs"), Repairs);
			(*J)->TryGetNumberField(TEXT("reinforced"), Reinforced);
			(*J)->TryGetNumberField(TEXT("honed"), Honed);
			S.Repairs = FMath::Max(0, int32(Repairs));
			S.Reinforced = FMath::Max(0, int32(Reinforced));
			S.Honed = FMath::Max(0, int32(Honed));
			// Items removed from the data since the save are dropped rather than kept as unknown things.
			if (Data.Items.Find(S.Item) && S.Count > 0)
			{
				Out.Stacks.Add(S);
			}
		}
	}

	TSharedRef<FJsonObject> MemorialToJson(const FSVMemorial& M)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("character_id"), M.CharacterId.ToString());
		O->SetStringField(TEXT("name"), M.Name);
		O->SetNumberField(TEXT("final_level"), M.FinalLevel);
		O->SetNumberField(TEXT("seconds_survived"), M.SecondsSurvived);
		O->SetArrayField(TEXT("kills_by_stage"), IntList(M.KillsByStage));
		O->SetStringField(TEXT("cause"), M.Cause);
		O->SetStringField(TEXT("place"), M.Place);
		O->SetStringField(TEXT("died_utc"), M.DiedUtc.ToIso8601());
		return O;
	}

	FSVMemorial MemorialFromJson(const FJsonObject& O)
	{
		FSVMemorial M;
		FGuid::Parse(O.GetStringField(TEXT("character_id")), M.CharacterId);
		M.Name = O.GetStringField(TEXT("name"));
		M.FinalLevel = int32(O.GetNumberField(TEXT("final_level")));
		M.SecondsSurvived = O.GetNumberField(TEXT("seconds_survived"));
		M.KillsByStage = ReadIntList(O, TEXT("kills_by_stage"));
		M.Cause = O.GetStringField(TEXT("cause"));
		M.Place = O.GetStringField(TEXT("place"));
		FDateTime::ParseIso8601(*O.GetStringField(TEXT("died_utc")), M.DiedUtc);
		return M;
	}

	TSharedRef<FJsonObject> CharacterToJson(const FSVCharacterRecord& C)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("id"), C.Id.ToString());
		O->SetStringField(TEXT("name"), C.Name);
		O->SetStringField(TEXT("region"), C.Region.ToString());
		O->SetStringField(TEXT("created_utc"), C.CreatedUtc.ToIso8601());
		O->SetNumberField(TEXT("lives_remaining"), C.LivesRemaining);
		O->SetArrayField(TEXT("attributes"), IntList(C.Attributes.Values));
		{
			FJsonVals Progress;
			for (const double P : C.Attributes.Progress) { Progress.Add(Num(P)); }
			O->SetArrayField(TEXT("attribute_progress"), Progress);
		}
		TSharedRef<FJsonObject> V = MakeShared<FJsonObject>();
		V->SetNumberField(TEXT("health"), C.Vitals.Health);
		V->SetNumberField(TEXT("stamina"), C.Vitals.Stamina);
		V->SetNumberField(TEXT("stability"), C.Vitals.Stability);
		V->SetNumberField(TEXT("hunger"), C.Vitals.Hunger);
		V->SetNumberField(TEXT("thirst"), C.Vitals.Thirst);
		O->SetObjectField(TEXT("vitals"), V);
		O->SetObjectField(TEXT("inventory"), InventoryToJson(C.Inventory));
		O->SetObjectField(TEXT("bank"), InventoryToJson(C.Bank));
		O->SetStringField(TEXT("equipped"), C.Equipped.IsNone() ? FString() : C.Equipped.ToString());
		FJsonVals Abilities;
		for (const FSVAbilitySlot& A : C.Abilities)
		{
			TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("id"), A.Id.ToString());
			J->SetNumberField(TEXT("rank"), A.Rank);
			Abilities.Add(MakeShared<FJsonValueObject>(J));
		}
		O->SetArrayField(TEXT("abilities"), Abilities);
		FJsonVals Choices;
		for (const FName& Choice : C.AbilityChoices) { Choices.Add(Str(Choice.ToString())); }
		O->SetArrayField(TEXT("ability_choices"), Choices);
		TSharedRef<FJsonObject> Skills = MakeShared<FJsonObject>();
		for (int32 I = 0; I < C.Skills.Values.Num() && I < C.Skills.Names.Num(); ++I)
		{
			if (C.Skills.Values[I] > 0.0) { Skills->SetNumberField(C.Skills.Names[I].ToString(), C.Skills.Values[I]); }
		}
		O->SetObjectField(TEXT("skills"), Skills);
		O->SetBoolField(TEXT("placed"), C.bPlaced);
		O->SetArrayField(TEXT("position"), { Num(C.Position.X), Num(C.Position.Y), Num(C.Position.Z) });
		O->SetNumberField(TEXT("yaw"), C.Yaw);
		O->SetArrayField(TEXT("zone"), { Num(C.Zone.X), Num(C.Zone.Y) });
		O->SetNumberField(TEXT("zone_generation"), C.ZoneGeneration);
		O->SetBoolField(TEXT("in_anchor"), C.bInAnchor);
		O->SetNumberField(TEXT("seconds_survived"), C.SecondsSurvived);
		O->SetArrayField(TEXT("kills_by_stage"), IntList(C.KillsByStage));
		O->SetNumberField(TEXT("alignment"), C.Alignment);
		O->SetNumberField(TEXT("citizens_killed"), C.CitizensKilled);
		O->SetNumberField(TEXT("players_killed"), C.PlayersKilled);
		O->SetNumberField(TEXT("deaths"), C.Deaths);
		O->SetStringField(TEXT("last_death_cause"), C.LastDeathCause);
		FJsonVals Transfers;
		for (const FString& T : C.AppliedTransfers) { Transfers.Add(Str(T)); }
		O->SetArrayField(TEXT("applied_transfers"), Transfers);
		return O;
	}

	bool CharacterFromJson(const FJsonObject& O, const FSVGameData& Data, FSVCharacterRecord& C, FString& OutError)
	{
		if (!FGuid::Parse(O.GetStringField(TEXT("id")), C.Id))
		{
			OutError = TEXT("character without a valid id");
			return false;
		}
		C.Name = O.GetStringField(TEXT("name"));
		C.Region = FName(*O.GetStringField(TEXT("region")));
		FDateTime::ParseIso8601(*O.GetStringField(TEXT("created_utc")), C.CreatedUtc);
		C.LivesRemaining = FMath::Clamp(int32(O.GetNumberField(TEXT("lives_remaining"))), 0, Data.Progression.LivesMaxRemaining);
		C.Attributes = FSVAttributeSet::NewCharacter(Data);
		const TArray<int32> Values = ReadIntList(O, TEXT("attributes"));
		const FJsonVals* Progress = nullptr;
		O.TryGetArrayField(TEXT("attribute_progress"), Progress);
		for (int32 I = 0; I < C.Attributes.Values.Num(); ++I)
		{
			if (Values.IsValidIndex(I))
			{
				C.Attributes.Values[I] = FMath::Clamp(Values[I], Data.Progression.AttributeStart, Data.Progression.AttributeCap);
			}
			if (Progress && Progress->IsValidIndex(I) && (*Progress)[I].IsValid())
			{
				C.Attributes.Progress[I] = FMath::Max(0.0, (*Progress)[I]->AsNumber());
			}
		}
		const TSharedPtr<FJsonObject>* V = nullptr;
		if (O.TryGetObjectField(TEXT("vitals"), V))
		{
			C.Vitals.Health = (*V)->GetNumberField(TEXT("health"));
			C.Vitals.Stamina = (*V)->GetNumberField(TEXT("stamina"));
			C.Vitals.Stability = (*V)->GetNumberField(TEXT("stability"));
			C.Vitals.Hunger = (*V)->GetNumberField(TEXT("hunger"));
			C.Vitals.Thirst = (*V)->GetNumberField(TEXT("thirst"));
		}
		const TSharedPtr<FJsonObject>* Inv = nullptr;
		InventoryFromJson(O.TryGetObjectField(TEXT("inventory"), Inv) ? Inv->Get() : nullptr, Data, C.Inventory);
		const TSharedPtr<FJsonObject>* Bank = nullptr;
		InventoryFromJson(O.TryGetObjectField(TEXT("bank"), Bank) ? Bank->Get() : nullptr, Data, C.Bank);
		const FString Equipped = O.GetStringField(TEXT("equipped"));
		C.Equipped = Equipped.IsEmpty() ? NAME_None : FName(*Equipped);
		const FJsonVals* Abilities = nullptr;
		if (O.TryGetArrayField(TEXT("abilities"), Abilities))
		{
			for (const TSharedPtr<FJsonValue>& A : *Abilities)
			{
				const TSharedPtr<FJsonObject>* J = nullptr;
				if (A.IsValid() && A->TryGetObject(J))
				{
					FSVAbilitySlot Slot;
					Slot.Id = FName(*(*J)->GetStringField(TEXT("id")));
					Slot.Rank = FMath::Clamp(int32((*J)->GetNumberField(TEXT("rank"))), 1, FMath::Max(1, Data.Progression.MaxAbilityRank()));
					if (Data.Abilities.Find(Slot.Id))
					{
						C.Abilities.Add(Slot);
					}
				}
			}
		}
		const FJsonVals* Choices = nullptr;
		if (O.TryGetArrayField(TEXT("ability_choices"), Choices))
		{
			for (const TSharedPtr<FJsonValue>& Choice : *Choices)
			{
				const FName Id(*Choice->AsString());
				if (Data.Abilities.Find(Id)) { C.AbilityChoices.Add(Id); }
			}
		}
		// Skills (save version 3); unknown names are dropped, missing ones start at 0.
		C.Skills = FSVSkillSet();
		C.Skills.Ensure(Data);
		const TSharedPtr<FJsonObject>* Skills = nullptr;
		if (O.TryGetObjectField(TEXT("skills"), Skills))
		{
			for (const auto& Pair : (*Skills)->Values)
			{
				double SkillValue = 0.0;
				if (Pair.Value.IsValid() && Pair.Value->TryGetNumber(SkillValue)) { C.Skills.Set(Data, FName(*Pair.Key), SkillValue); }
			}
		}
		C.bPlaced = O.GetBoolField(TEXT("placed"));
		const FJsonVals* Pos = nullptr;
		if (O.TryGetArrayField(TEXT("position"), Pos) && Pos->Num() == 3)
		{
			C.Position = FVector((*Pos)[0]->AsNumber(), (*Pos)[1]->AsNumber(), (*Pos)[2]->AsNumber());
		}
		C.Yaw = O.GetNumberField(TEXT("yaw"));
		const TArray<int32> Zone = ReadIntList(O, TEXT("zone"));
		if (Zone.Num() == 2) { C.Zone = FZoneCoord(Zone[0], Zone[1]); }
		C.ZoneGeneration = int32(O.GetNumberField(TEXT("zone_generation")));
		C.bInAnchor = O.GetBoolField(TEXT("in_anchor"));
		C.SecondsSurvived = O.GetNumberField(TEXT("seconds_survived"));
		C.KillsByStage = ReadIntList(O, TEXT("kills_by_stage"));
		C.KillsByStage.SetNumZeroed(Data.Echoes.Stages.Num());
		C.Deaths = int32(O.GetNumberField(TEXT("deaths")));
		// Version 1 had no alignment: migrate to the starting value.
		double Number = 0.0;
		C.Alignment = Data.Alignment.Clamp(O.TryGetNumberField(TEXT("alignment"), Number) ? Number : Data.Alignment.Start);
		C.CitizensKilled = O.TryGetNumberField(TEXT("citizens_killed"), Number) ? int32(Number) : 0;
		C.PlayersKilled = O.TryGetNumberField(TEXT("players_killed"), Number) ? int32(Number) : 0;
		C.LastDeathCause = O.GetStringField(TEXT("last_death_cause"));
		const FJsonVals* Transfers = nullptr;
		if (O.TryGetArrayField(TEXT("applied_transfers"), Transfers))
		{
			for (const TSharedPtr<FJsonValue>& T : *Transfers) { C.AppliedTransfers.Add(T->AsString()); }
		}
		return true;
	}
}

TArray<FName> FSVCharacterRecord::AbilityIds() const
{
	TArray<FName> Ids;
	for (const FSVAbilitySlot& Slot : Abilities)
	{
		Ids.Add(Slot.Id);
	}
	return Ids;
}

TSharedRef<FJsonObject> FSVAccount::ToJson() const
{
	TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
	O->SetNumberField(TEXT("version"), SaveVersion);
	O->SetStringField(TEXT("name"), Name);
	O->SetNumberField(TEXT("character_slots"), CharacterSlots);
	O->SetStringField(TEXT("created_utc"), CreatedUtc.ToIso8601());
	FJsonVals Chars;
	for (const FSVCharacterRecord& C : Characters) { Chars.Add(MakeShared<FJsonValueObject>(CharacterToJson(C))); }
	O->SetArrayField(TEXT("characters"), Chars);
	FJsonVals Mems;
	for (const FSVMemorial& M : Memorials) { Mems.Add(MakeShared<FJsonValueObject>(MemorialToJson(M))); }
	O->SetArrayField(TEXT("memorials"), Mems);
	return O;
}

bool FSVAccount::FromJson(const FJsonObject& Json, const FSVGameData& Data, FString& OutError)
{
	*this = FSVAccount();
	double Version = 0.0;
	if (!Json.TryGetNumberField(TEXT("version"), Version) || int32(Version) < 1 || int32(Version) > SaveVersion)
	{
		OutError = FString::Printf(TEXT("unsupported account save version %g"), Version);
		return false;
	}
	Name = Json.GetStringField(TEXT("name"));
	CharacterSlots = FMath::Max(1, int32(Json.GetNumberField(TEXT("character_slots"))));
	FDateTime::ParseIso8601(*Json.GetStringField(TEXT("created_utc")), CreatedUtc);
	const FJsonVals* Chars = nullptr;
	if (Json.TryGetArrayField(TEXT("characters"), Chars))
	{
		for (const TSharedPtr<FJsonValue>& V : *Chars)
		{
			const TSharedPtr<FJsonObject>* J = nullptr;
			FSVCharacterRecord C;
			if (!V.IsValid() || !V->TryGetObject(J) || !CharacterFromJson(**J, Data, C, OutError))
			{
				return false;
			}
			Characters.Add(MoveTemp(C));
		}
	}
	const FJsonVals* Mems = nullptr;
	if (Json.TryGetArrayField(TEXT("memorials"), Mems))
	{
		for (const TSharedPtr<FJsonValue>& V : *Mems)
		{
			const TSharedPtr<FJsonObject>* J = nullptr;
			if (V.IsValid() && V->TryGetObject(J))
			{
				Memorials.Add(MemorialFromJson(**J));
			}
		}
	}
	return true;
}

namespace SolarVoid::Characters
{
	bool Create(const FSVGameData& Data, FSVAccount& Account, const FString& Name, FName Region, const FGuid& Id, const FDateTime& NowUtc, FSVCharacterRecord*& OutCharacter)
	{
		OutCharacter = nullptr;
		if (Account.FreeSlots() <= 0)
		{
			return false;
		}
		FSVCharacterRecord C;
		C.Id = Id;
		C.Name = Name;
		C.Region = Region;
		C.CreatedUtc = NowUtc;
		C.LivesRemaining = FSVLives::NewCharacter(Data.Progression).LivesRemaining;
		C.Attributes = FSVAttributeSet::NewCharacter(Data);
		C.KillsByStage.SetNumZeroed(Data.Echoes.Stages.Num());
		C.Alignment = Data.Alignment.Start;
		C.Skills.Ensure(Data);
		PrepareRespawn(Data, C);
		OutCharacter = &Account.Characters.Add_GetRef(MoveTemp(C));
		return true;
	}

	FSVDeathOutcome RecordDeath(const FSVGameData& Data, FSVAccount& Account, int32 Index, ESVDeathKind Kind,
		const FString& Cause, const FString& Place, const FDateTime& NowUtc)
	{
		FSVDeathOutcome Out;
		if (!Account.Characters.IsValidIndex(Index))
		{
			return Out;
		}
		FSVCharacterRecord& C = Account.Characters[Index];
		FSVLives Lives = FSVLives::NewCharacter(Data.Progression);
		Lives.LivesRemaining = C.LivesRemaining;
		Out.LivesBefore = C.LivesRemaining;
		Out.bFinal = Lives.RecordDeath() == FSVLives::EDeathResult::FinalDeath;
		Out.LivesAfter = Lives.LivesRemaining;
		C.LivesRemaining = Lives.LivesRemaining;
		C.Deaths += 1;
		C.LastDeathCause = Cause;
		if (Kind == ESVDeathKind::Normal)
		{
			Out.Dropped = C.Inventory.Stacks;
		}
		C.Inventory.Clear();
		C.Equipped = NAME_None;
		C.bPlaced = false;
		if (Out.bFinal)
		{
			// GAME_SPEC 6.5: gone. Attributes, skills, abilities, inventory and bank are deleted; the slot keeps a memorial.
			FSVMemorial& M = Out.Memorial;
			M.CharacterId = C.Id;
			M.Name = C.Name;
			M.FinalLevel = C.Level(Data);
			M.SecondsSurvived = C.SecondsSurvived;
			M.KillsByStage = C.KillsByStage;
			M.Cause = Cause;
			M.Place = Place;
			M.DiedUtc = NowUtc;
			Account.Memorials.Add(M);
			Account.Characters.RemoveAt(Index);
		}
		return Out;
	}

	ESVLoginResult ResolveLogin(const FSVCharacterRecord& Character, int32 CurrentZoneGeneration, bool bZoneAlive)
	{
		if (!Character.bPlaced)
		{
			return ESVLoginResult::Spawn;
		}
		// Logging out in an Anchor is the only way to be safe from collapse (GAME_SPEC 3.4).
		if (Character.bInAnchor)
		{
			return ESVLoginResult::Wake;
		}
		return (bZoneAlive && CurrentZoneGeneration == Character.ZoneGeneration) ? ESVLoginResult::Wake : ESVLoginResult::CollapseDeath;
	}

	void PrepareRespawn(const FSVGameData& Data, FSVCharacterRecord& Character)
	{
		Character.Vitals = FSVVitals::Full(Data, Character.Attributes);
		Character.Inventory.Clear();
		for (const TPair<FName, int32>& Item : Data.Player.RespawnItems)
		{
			Character.Inventory.Add(Data, Item.Key, Item.Value, -1, -1.0);
		}
		Character.Equipped = NAME_None;
		Character.bPlaced = false;
	}
}
