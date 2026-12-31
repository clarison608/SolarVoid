#pragma once

#include "CoreMinimal.h"

class FSVGameData;
struct FSVLootTable;

/**
 * Some of one item. A firearm carries the rounds in its magazine in Loaded (M6.5: a fuel can its litres, a drone its battery seconds). Wear counts the uses an item with durability
 * (weapons, GAME_SPEC 8) has had; it is broken at FSVGameData::MaxUses. Only single-item stacks ever wear.
 */
struct SOLARVOIDCORE_API FSVItemStack
{
	FName Item;
	int32 Count = 0;
	int32 Loaded = 0;
	int32 Wear = 0;
	/** M6.4: times repaired (each lowers its maximum uses), and levels of durability and damage upgrades. */
	int32 Repairs = 0;
	int32 Reinforced = 0;
	int32 Honed = 0;

	bool operator==(const FSVItemStack& O) const
	{
		return Item == O.Item && Count == O.Count && Loaded == O.Loaded && Wear == O.Wear && Repairs == O.Repairs && Reinforced == O.Reinforced && Honed == O.Honed;
	}
	/** Copies the condition (wear, repairs, upgrades) of another stack of the same single item. */
	void CopyCondition(const FSVItemStack& O) { Wear = O.Wear; Repairs = O.Repairs; Reinforced = O.Reinforced; Honed = O.Honed; }
};

/**
 * Items held by a player, a bank or a container (GAME_SPEC 8: weight and slots). Pure data: the server owns every change.
 * MaxSlots < 0 or MaxKg < 0 means no limit (banks).
 */
class SOLARVOIDCORE_API FSVInventory
{
public:
	TArray<FSVItemStack> Stacks;

	double WeightKg(const FSVGameData& Data) const;
	int32 Count(FName Item) const;
	bool IsEmpty() const { return Stacks.IsEmpty(); }
	/** How many of Item would fit. */
	int32 SpaceFor(const FSVGameData& Data, FName Item, int32 MaxSlots, double MaxKg) const;
	/** Adds as many as fit (up to Count). Loaded and Wear apply to a single weapon. Returns how many were added. */
	int32 Add(const FSVGameData& Data, FName Item, int32 Count, int32 MaxSlots, double MaxKg, int32 Loaded = 0, int32 Wear = 0);
	/** Adds up to Count of Source's item, keeping a single item's loaded rounds and condition (wear, repairs, upgrades). */
	int32 AddStack(const FSVGameData& Data, const FSVItemStack& Source, int32 Count, int32 MaxSlots, double MaxKg);
	/** Whether all of these are carried. */
	bool HasAll(const TArray<struct FSVItemCost>& Costs) const;
	/** Removes all of these if every one is carried; otherwise nothing. */
	bool RemoveAll(const TArray<struct FSVItemCost>& Costs);
	/** The stack of Item to use: the first one that is not broken, else the first one, else INDEX_NONE. */
	int32 FindUsable(const FSVGameData& Data, FName Item) const;
	/** Removes up to Count, last stacks first. Returns how many were removed. */
	int32 Remove(FName Item, int32 Count);
	/** Index of the first stack holding Item, or INDEX_NONE. */
	int32 Find(FName Item) const { return Stacks.IndexOfByPredicate([Item](const FSVItemStack& S) { return S.Item == Item; }); }
	void Clear() { Stacks.Reset(); }

	/**
	 * Moves up to Count of Item from one inventory to another as one step: only what the receiver accepts leaves the sender,
	 * so nothing is created or lost (GAME_SPEC 11.4). Weapons keep their loaded rounds. Returns how many moved.
	 */
	static int32 Move(const FSVGameData& Data, FSVInventory& From, FSVInventory& To, FName Item, int32 Count, int32 ToSlots, double ToKg);
	/** Moves every stack that fits (used for bodies, loot and banks). Returns the number of items moved. */
	static int32 MoveAll(const FSVGameData& Data, FSVInventory& From, FSVInventory& To, int32 ToSlots, double ToKg);
};

namespace SolarVoid::Loot
{
	/** The contents of one loot box, rolled from a table with a seed (server only, GAME_SPEC 10). Items with durability come
	 *  part worn (items.json loot_wear: a fraction of their uses, picked by the seed). */
	SOLARVOIDCORE_API TArray<FSVItemStack> Roll(const FSVGameData& Data, const FSVLootTable& Table, uint64 Seed);
}
