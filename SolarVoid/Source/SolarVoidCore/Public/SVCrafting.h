#pragma once

#include "CoreMinimal.h"
#include "SVGameData.h"

class FSVInventory;
struct FSVItemStack;

/**
 * M6.4 crafting, repair and weapon upgrades (GAME_SPEC 8, owner rulings in docs/DECISIONS.md). Pure rules: the server
 * checks with Can* when a job starts and again, through Do*, when it ends; nothing changes unless every check passes.
 */
namespace SolarVoid::Crafting
{
	/** A higher station also does the work of the lower ones. */
	inline bool StationAllows(ESVStation Have, ESVStation Need) { return uint8(Have) >= uint8(Need); }
	SOLARVOIDCORE_API FString StationName(ESVStation Station);

	/** Whether Recipe can be made now: the station, every input carried, and the output fits once the inputs are gone. */
	SOLARVOIDCORE_API bool CanCraft(const FSVGameData& Data, const FSVInventory& Inv, const FSVRecipeDef& Recipe, ESVStation Have, int32 MaxSlots, double MaxKg, FString& OutWhy);
	/** Takes the inputs and adds the output as one step, or changes nothing. */
	SOLARVOIDCORE_API bool Craft(const FSVGameData& Data, FSVInventory& Inv, const FSVRecipeDef& Recipe, ESVStation Have, int32 MaxSlots, double MaxKg, FString& OutWhy);
	/** Seconds a craft takes; TimeFactor is 1 minus the Crafting skill's crafting_time effect. */
	SOLARVOIDCORE_API double CraftSeconds(const FSVRecipeDef& Recipe, double TimeFactor);

	/** What a full repair of this item costs (empty if it cannot be repaired). */
	SOLARVOIDCORE_API const TArray<FSVItemCost>* RepairCost(const FSVGameData& Data, FName Item);
	/** Whether the stack at Index can be repaired now: a Workbench, worn, its uses after one more repair above 0, the cost carried. */
	SOLARVOIDCORE_API bool CanRepair(const FSVGameData& Data, const FSVInventory& Inv, int32 Index, ESVStation Have, FString& OutWhy);
	/** Pays and restores the stack fully; its maximum uses drop by repair_max_loss of its base. */
	SOLARVOIDCORE_API bool Repair(const FSVGameData& Data, FSVInventory& Inv, int32 Index, ESVStation Have, FString& OutWhy);

	/** Whether one Upgrade item can go on the stack at Index now: a Workbench, an item with durability, below the upgrade's max. */
	SOLARVOIDCORE_API bool CanUpgrade(const FSVGameData& Data, const FSVInventory& Inv, FName Upgrade, int32 Index, ESVStation Have, FString& OutWhy);
	/** Uses one Upgrade item on the stack: a damage or durability level. */
	SOLARVOIDCORE_API bool UpgradeItem(const FSVGameData& Data, FSVInventory& Inv, FName Upgrade, int32 Index, ESVStation Have, FString& OutWhy);
}
