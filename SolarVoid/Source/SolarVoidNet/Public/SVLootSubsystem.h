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
	int32 Banks = 0;
	/** Loot boxes found holding Catalyst (owner ruling 2026-12-30: only Echoes drop it). Must stay 0. */
	int32 CatalystInBoxes = 0;
};

/**
 * Server: everything that lies on the ground holding items (GAME_SPEC 8, 9.4).
 * - Loot boxes at each Fresh zone's loot markers, rolled from the zone type's loot table with the secret seed (GAME_SPEC 10).
 *   They disappear when their zone collapses and are saved beside the zone save, so a restart keeps what was taken.
 *   (Owner ruling 2026-12-30: boxes are the debug stand-in for shelves, safes, bodies and stores; Catalyst never appears in them.)
 * - The ready-made Bank in each permanent (Anchor) zone.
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
	void Save() const;

	/** Debug: one line of numbers. */
	FString DebugInfo() const;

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
	void SpawnBank(const FZoneCoord& Coord);
	FString SavePath() const;
	void Load();

	TMap<FZoneCoord, FSavedZone> Saved;
	TMap<FZoneCoord, TWeakObjectPtr<ASVBank>> Banks;
	bool bLoaded = false;
	bool bServer = false;
	FTimerHandle SaveTimer;
	FDelegateHandle BuiltHandle;
	FDelegateHandle CollapsedHandle;
	FSVLootStats Stats;
};
