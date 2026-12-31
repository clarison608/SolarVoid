#include "SVCrafting.h"

#include "SVInventory.h"

namespace
{
	FString NameOf(const FSVGameData& Data, FName Item)
	{
		const FSVItemDef* Def = Data.Items.Find(Item);
		return Def ? Def->Name : Item.ToString();
	}

	FString Missing(const FSVGameData& Data, const FSVInventory& Inv, const TArray<FSVItemCost>& Costs)
	{
		TArray<FString> Parts;
		TMap<FName, int32> Need;
		for (const FSVItemCost& C : Costs)
		{
			Need.FindOrAdd(C.Item) += C.Count;
		}
		for (const TPair<FName, int32>& N : Need)
		{
			const int32 Short = N.Value - Inv.Count(N.Key);
			if (Short > 0)
			{
				Parts.Add(FString::Printf(TEXT("%d %s"), Short, *NameOf(Data, N.Key)));
			}
		}
		return FString::Join(Parts, TEXT(", "));
	}

	/** The level the upgrade adds to: honed (damage) or reinforced (durability). */
	int32& LevelFor(FSVItemStack& Stack, const FSVItemDef& Up)
	{
		return Up.UpgradeEffect == ESVUpgradeEffect::Damage ? Stack.Honed : Stack.Reinforced;
	}
}

namespace SolarVoid::Crafting
{
	FString StationName(ESVStation Station)
	{
		switch (Station)
		{
		case ESVStation::Workbench: return TEXT("a Workbench");
		case ESVStation::Workshop: return TEXT("a Workshop");
		default: return TEXT("your hands");
		}
	}

	bool CanCraft(const FSVGameData& Data, const FSVInventory& Inv, const FSVRecipeDef& Recipe, ESVStation Have, int32 MaxSlots, double MaxKg, FString& OutWhy)
	{
		if (!StationAllows(Have, Recipe.Station))
		{
			OutWhy = FString::Printf(TEXT("Needs %s"), *StationName(Recipe.Station));
			return false;
		}
		if (!Inv.HasAll(Recipe.Inputs))
		{
			OutWhy = FString::Printf(TEXT("Missing %s"), *Missing(Data, Inv, Recipe.Inputs));
			return false;
		}
		FSVInventory Trial = Inv;
		Trial.RemoveAll(Recipe.Inputs);
		if (Trial.SpaceFor(Data, Recipe.Output, MaxSlots, MaxKg) < Recipe.Count)
		{
			OutWhy = TEXT("No room to carry it");
			return false;
		}
		return true;
	}

	bool Craft(const FSVGameData& Data, FSVInventory& Inv, const FSVRecipeDef& Recipe, ESVStation Have, int32 MaxSlots, double MaxKg, FString& OutWhy)
	{
		if (!CanCraft(Data, Inv, Recipe, Have, MaxSlots, MaxKg, OutWhy))
		{
			return false;
		}
		FSVInventory Trial = Inv;
		Trial.RemoveAll(Recipe.Inputs);
		if (Trial.Add(Data, Recipe.Output, Recipe.Count, MaxSlots, MaxKg) != Recipe.Count)
		{
			OutWhy = TEXT("No room to carry it");
			return false;
		}
		Inv = MoveTemp(Trial);
		return true;
	}

	double CraftSeconds(const FSVRecipeDef& Recipe, double TimeFactor)
	{
		return Recipe.TimeS * FMath::Clamp(TimeFactor, 0.05, 1.0);
	}

	const TArray<FSVItemCost>* RepairCost(const FSVGameData& Data, FName Item)
	{
		return Data.Recipes.Repairs.Find(Item);
	}

	bool CanRepair(const FSVGameData& Data, const FSVInventory& Inv, int32 Index, ESVStation Have, FString& OutWhy)
	{
		if (!Inv.Stacks.IsValidIndex(Index))
		{
			OutWhy = TEXT("Nothing to repair");
			return false;
		}
		const FSVItemStack& Stack = Inv.Stacks[Index];
		const TArray<FSVItemCost>* Cost = RepairCost(Data, Stack.Item);
		if (!Cost || Data.MaxUses(Stack.Item) <= 0)
		{
			OutWhy = FString::Printf(TEXT("%s cannot be repaired"), *NameOf(Data, Stack.Item));
			return false;
		}
		if (!StationAllows(Have, ESVStation::Workbench))
		{
			OutWhy = TEXT("Repairs need a Workbench");
			return false;
		}
		if (Stack.Wear <= 0)
		{
			OutWhy = FString::Printf(TEXT("Your %s is not worn"), *NameOf(Data, Stack.Item));
			return false;
		}
		FSVItemStack After = Stack;
		After.Repairs += 1;
		if (Data.MaxUses(After) <= 0)
		{
			OutWhy = FString::Printf(TEXT("Your %s is worn out for good"), *NameOf(Data, Stack.Item));
			return false;
		}
		if (!Inv.HasAll(*Cost))
		{
			OutWhy = FString::Printf(TEXT("Missing %s"), *Missing(Data, Inv, *Cost));
			return false;
		}
		return true;
	}

	bool Repair(const FSVGameData& Data, FSVInventory& Inv, int32 Index, ESVStation Have, FString& OutWhy)
	{
		if (!CanRepair(Data, Inv, Index, Have, OutWhy))
		{
			return false;
		}
		// Take the weapon out while paying (emptied material slots shift the others), then put it back where it was.
		FSVItemStack Weapon = Inv.Stacks[Index];
		Inv.Stacks.RemoveAt(Index);
		Inv.RemoveAll(*RepairCost(Data, Weapon.Item));
		Weapon.Wear = 0;
		Weapon.Repairs += 1;
		Inv.Stacks.Insert(Weapon, FMath::Min(Index, Inv.Stacks.Num()));
		return true;
	}

	bool CanUpgrade(const FSVGameData& Data, const FSVInventory& Inv, FName Upgrade, int32 Index, ESVStation Have, FString& OutWhy)
	{
		const FSVItemDef* Up = Data.Items.Find(Upgrade);
		if (!Up || Up->Kind != ESVItemKind::Upgrade)
		{
			OutWhy = TEXT("That is not an upgrade");
			return false;
		}
		if (Inv.Count(Upgrade) < 1)
		{
			OutWhy = FString::Printf(TEXT("You have no %s"), *Up->Name);
			return false;
		}
		if (!Inv.Stacks.IsValidIndex(Index) || Data.MaxUses(Inv.Stacks[Index].Item) <= 0)
		{
			OutWhy = TEXT("Upgrades go on weapons");
			return false;
		}
		if (!StationAllows(Have, ESVStation::Workbench))
		{
			OutWhy = TEXT("Upgrades need a Workbench");
			return false;
		}
		FSVItemStack Copy = Inv.Stacks[Index];
		if (LevelFor(Copy, *Up) >= Up->UpgradeMax)
		{
			OutWhy = FString::Printf(TEXT("Your %s cannot take more %s"), *NameOf(Data, Copy.Item), *Up->Name);
			return false;
		}
		return true;
	}

	bool UpgradeItem(const FSVGameData& Data, FSVInventory& Inv, FName Upgrade, int32 Index, ESVStation Have, FString& OutWhy)
	{
		if (!CanUpgrade(Data, Inv, Upgrade, Index, Have, OutWhy))
		{
			return false;
		}
		const FSVItemDef* Up = Data.Items.Find(Upgrade);
		FSVItemStack Weapon = Inv.Stacks[Index];
		Inv.Stacks.RemoveAt(Index);
		Inv.Remove(Upgrade, 1);
		LevelFor(Weapon, *Up) += 1;
		Inv.Stacks.Insert(Weapon, FMath::Min(Index, Inv.Stacks.Num()));
		return true;
	}
}
