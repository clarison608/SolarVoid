#include "SVInventory.h"

#include "SVGameData.h"
#include "SVSeed.h"
#include "SVVehicleRules.h"

namespace
{
	double StackWeight(const FSVGameData& Data, const FSVItemStack& Stack)
	{
		const FSVItemDef* Def = Data.Items.Find(Stack.Item);
		double Kg = Def ? Def->WeightKg * Stack.Count : 0.0;
		if (Stack.Loaded > 0 && Def && Def->Kind == ESVItemKind::Weapon)
		{
			if (const FSVWeaponDef* Weapon = Data.Weapons.Find(Def->Weapon))
			{
				if (const FSVItemDef* Ammo = Data.Items.Find(Weapon->Ammo))
				{
					Kg += Ammo->WeightKg * Stack.Loaded;
				}
			}
		}
		return Kg;
	}
}

double FSVInventory::WeightKg(const FSVGameData& Data) const
{
	double Kg = 0.0;
	for (const FSVItemStack& Stack : Stacks)
	{
		Kg += StackWeight(Data, Stack);
	}
	return Kg;
}

int32 FSVInventory::Count(FName Item) const
{
	int32 Total = 0;
	for (const FSVItemStack& Stack : Stacks)
	{
		Total += Stack.Item == Item ? Stack.Count : 0;
	}
	return Total;
}

int32 FSVInventory::SpaceFor(const FSVGameData& Data, FName Item, int32 MaxSlots, double MaxKg) const
{
	const FSVItemDef* Def = Data.Items.Find(Item);
	if (!Def)
	{
		return 0;
	}
	int64 BySlots = 0;
	if (MaxSlots < 0)
	{
		BySlots = MAX_int32;
	}
	else
	{
		for (const FSVItemStack& Stack : Stacks)
		{
			BySlots += Stack.Item == Item ? FMath::Max(0, Def->Stack - Stack.Count) : 0;
		}
		BySlots += int64(FMath::Max(0, MaxSlots - Stacks.Num())) * Def->Stack;
	}
	int64 ByWeight = MAX_int32;
	if (MaxKg >= 0.0 && Def->WeightKg > 0.0)
	{
		ByWeight = FMath::Max<int64>(0, FMath::FloorToInt64((MaxKg - WeightKg(Data)) / Def->WeightKg + 1e-9));
	}
	return int32(FMath::Min3<int64>(BySlots, ByWeight, MAX_int32));
}

int32 FSVInventory::Add(const FSVGameData& Data, FName Item, int32 Count, int32 MaxSlots, double MaxKg, int32 Loaded, int32 Wear)
{
	FSVItemStack Source;
	Source.Item = Item;
	Source.Loaded = Loaded;
	Source.Wear = Wear;
	return AddStack(Data, Source, Count, MaxSlots, MaxKg);
}

bool FSVInventory::HasAll(const TArray<FSVItemCost>& Costs) const
{
	TMap<FName, int32> Need;
	for (const FSVItemCost& C : Costs)
	{
		Need.FindOrAdd(C.Item) += C.Count;
	}
	for (const TPair<FName, int32>& N : Need)
	{
		if (Count(N.Key) < N.Value)
		{
			return false;
		}
	}
	return true;
}

bool FSVInventory::RemoveAll(const TArray<FSVItemCost>& Costs)
{
	if (!HasAll(Costs))
	{
		return false;
	}
	for (const FSVItemCost& C : Costs)
	{
		Remove(C.Item, C.Count);
	}
	return true;
}

int32 FSVInventory::AddStack(const FSVGameData& Data, const FSVItemStack& Source, int32 Count, int32 MaxSlots, double MaxKg)
{
	const FName Item = Source.Item;
	int32 Loaded = Source.Loaded;
	const FSVItemDef* Def = Data.Items.Find(Item);
	if (!Def || Count <= 0)
	{
		return 0;
	}
	int32 ToAdd = FMath::Min(Count, SpaceFor(Data, Item, MaxSlots, MaxKg));
	if (Loaded > 0 && ToAdd > 0 && MaxKg >= 0.0)
	{
		// A loaded weapon also carries its rounds' weight.
		FSVItemStack Probe{ Item, 1, Loaded };
		if (WeightKg(Data) + StackWeight(Data, Probe) > MaxKg + 1e-9)
		{
			return 0;
		}
	}
	const int32 Added = ToAdd;
	// Top up existing stacks first (never weapons: one per slot keeps their rounds apart).
	if (Def->Stack > 1)
	{
		for (FSVItemStack& Stack : Stacks)
		{
			if (ToAdd <= 0)
			{
				break;
			}
			if (Stack.Item == Item && Stack.Count < Def->Stack)
			{
				const int32 Put = FMath::Min(ToAdd, Def->Stack - Stack.Count);
				Stack.Count += Put;
				ToAdd -= Put;
			}
		}
	}
	bool bFirst = true;
	while (ToAdd > 0)
	{
		const int32 Put = FMath::Min(ToAdd, Def->Stack);
		FSVItemStack& New = Stacks.Add_GetRef({ Item, Put, (Def->Kind == ESVItemKind::Weapon || Def->Capacity > 0) ? Loaded : 0 }); // M6.5: a fuel can's litres, a drone's battery
		if (bFirst && Def->Stack == 1)
		{
			New.CopyCondition(Source); // only one item carries the condition (a single weapon); stackable items have none
		}
		ToAdd -= Put;
		Loaded = 0;
		bFirst = false;
	}
	return Added;
}

int32 FSVInventory::FindUsable(const FSVGameData& Data, FName Item) const
{
	int32 First = INDEX_NONE;
	for (int32 I = 0; I < Stacks.Num(); ++I)
	{
		if (Stacks[I].Item != Item)
		{
			continue;
		}
		if (!Data.IsBroken(Stacks[I]))
		{
			return I;
		}
		First = First == INDEX_NONE ? I : First;
	}
	return First;
}

int32 FSVInventory::Remove(FName Item, int32 Count)
{
	int32 Removed = 0;
	for (int32 I = Stacks.Num() - 1; I >= 0 && Removed < Count; --I)
	{
		if (Stacks[I].Item != Item)
		{
			continue;
		}
		const int32 Take = FMath::Min(Count - Removed, Stacks[I].Count);
		Stacks[I].Count -= Take;
		Removed += Take;
		if (Stacks[I].Count <= 0)
		{
			Stacks.RemoveAt(I);
		}
	}
	return Removed;
}

int32 FSVInventory::Move(const FSVGameData& Data, FSVInventory& From, FSVInventory& To, FName Item, int32 Count, int32 ToSlots, double ToKg)
{
	int32 Moved = 0;
	// Weapons move one stack at a time so their loaded rounds go with them.
	for (int32 I = From.Stacks.Num() - 1; I >= 0 && Moved < Count; --I)
	{
		if (From.Stacks[I].Item != Item)
		{
			continue;
		}
		FSVItemStack& Stack = From.Stacks[I];
		const int32 Want = FMath::Min(Count - Moved, Stack.Count);
		const int32 Put = To.AddStack(Data, Stack, Want, ToSlots, ToKg);
		if (Put <= 0)
		{
			break;
		}
		Stack.Count -= Put;
		Moved += Put;
		if (Stack.Count <= 0)
		{
			From.Stacks.RemoveAt(I);
		}
	}
	return Moved;
}

int32 FSVInventory::MoveAll(const FSVGameData& Data, FSVInventory& From, FSVInventory& To, int32 ToSlots, double ToKg)
{
	int32 Moved = 0;
	TArray<FName> Items;
	for (const FSVItemStack& Stack : From.Stacks)
	{
		Items.AddUnique(Stack.Item);
	}
	for (const FName Item : Items)
	{
		Moved += Move(Data, From, To, Item, From.Count(Item), ToSlots, ToKg);
	}
	return Moved;
}

namespace SolarVoid::Loot
{
	TArray<FSVItemStack> Roll(const FSVGameData& Data, const FSVLootTable& Table, uint64 Seed)
	{
		TArray<FSVItemStack> Result;
		double Total = 0.0;
		for (const FSVLootEntry& Entry : Table.Entries)
		{
			Total += FMath::Max(Entry.Weight, 0.0);
		}
		if (Total <= 0.0)
		{
			return Result;
		}
		FSVRandom Rng(Seed);
		const int32 Rolls = Rng.RangeInt(Table.Rolls.Min, Table.Rolls.Max);
		for (int32 R = 0; R < Rolls; ++R)
		{
			double Pick = Rng.NextUnit() * Total;
			for (const FSVLootEntry& Entry : Table.Entries)
			{
				Pick -= FMath::Max(Entry.Weight, 0.0);
				if (Pick < 0.0)
				{
					const int32 Count = Rng.RangeInt(Entry.Count.Min, Entry.Count.Max);
					const FSVItemDef* Def = Data.Items.Find(Entry.Item);
					// A weapon comes unloaded. M6.5: a fuel can or drone keeps its own fill, so each is a stack of its own.
					if (Def && Def->Capacity > 0)
					{
						for (int32 N = 0; N < Count; ++N)
						{
							FSVItemStack& One = Result.Add_GetRef({ Entry.Item, 1, 0 });
							const double Fill = Def->Tool == TEXT("fuel_can") ? SolarVoid::Vehicles::CanFill(Data.Vehicles, Table.Id, Rng.NextUnit()) : Rng.NextUnit();
							One.Loaded = FMath::Clamp(FMath::RoundToInt32(Def->Capacity * Fill), 0, Def->Capacity);
						}
						break;
					}
					FSVItemStack* Existing = (Def && Def->Kind != ESVItemKind::Weapon) ? Result.FindByPredicate([&Entry](const FSVItemStack& S) { return S.Item == Entry.Item; }) : nullptr;
					if (Existing)
					{
						Existing->Count += Count;
					}
					else
					{
						FSVItemStack& Added = Result.Add_GetRef({ Entry.Item, Count, 0 });
						const int32 Uses = Data.MaxUses(Entry.Item);
						if (Uses > 0 && Count == 1)
						{
							const double Fraction = FMath::Lerp(Data.Items.LootWear.X, Data.Items.LootWear.Y, Rng.NextUnit());
							Added.Wear = FMath::Clamp(FMath::FloorToInt32(Uses * Fraction), 0, Uses - 1);
						}
					}
					break;
				}
			}
		}
		return Result;
	}
}
