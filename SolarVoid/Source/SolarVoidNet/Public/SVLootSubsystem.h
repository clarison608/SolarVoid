#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVInventory.h"
#include "SVZoneCoord.h"
#include "SVLootSubsystem.generated.h"

class ASVBank;
class ASVLootContainer;

/** Running numbers for logs and tests. */
struct SOLARVOIDNET_API FSVLootStats
{
	int32 BoxesRolled = 0;
	int32 BoxesRestored = 0;
	int32 BoxesCleared = 0;
	/** Loose item piles dropped (chests, overflow) and stacks lost to the sun (M5). */
	int32 PilesDropped = 0;
	int32 StacksSunLost = 0;
	int32 PilesRestored = 0;
	/** Loot boxes found holding Catalyst (owner ruling 2026-12-30: only Echoes drop it). Must stay 0. */
	int32 CatalystInBoxes = 0;
};

/**
 * Server: everything that lies on the ground holding items (GAME_SPEC 8, 9.4).
 * - Loot boxes at each Fresh zone's loot markers, rolled from the zone type's loot table with the secret seed (GAME_SPEC 10).
 *   They disappear when their zone collapses and are saved beside the zone save, so a restart keeps what was taken.
 *   (Owner ruling 2026-12-30: boxes are the debug stand-in for shelves, safes, bodies and stores; Catalyst never appears in them.)
 * - Loose items (M5, GAME_SPEC 9.4): piles on the ground that the sun wears away in 24-48 real hours by tier and durability;
 *   time under a roof does not count. Saved with their sun time.
 * - The contents of built chests, saved by zone and piece id (the chest actors belong to the game mode).
 * (Owner ruling M5: there is no ready-made Bank any more; Banks exist only where players build them.)
 * - Player bodies and Catalyst dropped by Echoes, on request of the game mode (not saved across restarts in M3).
 */
UCLASS()
class SOLARVOIDNET_API USVLootSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	/** Spawns a container standing on the ground at Feet. */
	ASVLootContainer* SpawnContainer(FName Kind, const FVector& Feet, const TArray<FSVItemStack>& Contents, bool bDestroyWhenEmpty);
	const FSVLootStats& GetStats() const { return Stats; }
	int32 CountContainers(FName Kind) const;
	/** Saves the loot boxes now. */
	/** bPeriodic: the timer's save. It waits while zone set-up is queued (instead of forcing it into one frame) and writes in the background. */
	void Save(bool bPeriodic = false) const;
	/** Drops items on the ground at Feet as a loose pile (merges into a pile within a metre). */
	ASVLootContainer* DropLooseItems(const FVector& Feet, const TArray<FSVItemStack>& Items, double SunExposedS = 0.0);
	/** Saved contents of a built chest (zone generation must match); removes them from the save. */
	bool TakeSavedChest(const FZoneCoord& Zone, int32 Generation, int32 PieceId, TArray<FSVItemStack>& OutItems);
	/** Server time of the last sun update, and how many piles exist. */
	int32 CountPiles() const;

	/** Debug: one line of numbers. */
	FString DebugInfo() const;

	/** Item stacks to and from save JSON (shared with the vehicle save, M6.5). */
	static TArray<TSharedPtr<class FJsonValue>> StacksToJson(const TArray<FSVItemStack>& Stacks);
	static TArray<FSVItemStack> StacksFromJson(const TArray<TSharedPtr<class FJsonValue>>& Items);

private:
	struct FSavedBox
	{
		int32 Index = 0;
		TArray<FSVItemStack> Items;
	};
	struct FSavedZone
	{
		int32 Generation = 0;
		TArray<FSavedBox> Boxes;
	};

	void OnZoneBuilt(const FZoneCoord& Coord, bool bRestored);
	void OnZoneCollapsed(const FZoneCoord& Coord);
	void TickSun();
	FString SavePath() const;
	void Load();

	struct FSavedPile
	{
		FVector Location = FVector::ZeroVector;
		double SunExposedS = 0.0;
		TArray<FSVItemStack> Items;
	};
	struct FSavedChests
	{
		int32 Generation = 0;
		TMap<int32, TArray<FSVItemStack>> Chests;
		TArray<FSavedPile> Piles;
	};

	TMap<FZoneCoord, FSavedZone> Saved;
	TMap<FZoneCoord, FSavedChests> SavedChests;
	FTimerHandle SunTimer;
	bool bLoaded = false;
	bool bServer = false;
	FTimerHandle SaveTimer;
	FDelegateHandle BuiltHandle;
	FDelegateHandle CollapsedHandle;
	FSVLootStats Stats;
};
