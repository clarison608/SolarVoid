#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SVInventory.h"
#include "SVZoneCoord.h"
#include "SVLootContainer.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;

/**
 * Something on the ground that holds items: a loot box, a dead player's body or the Catalyst an Echo dropped.
 * Its contents live only on the server; clients see the box and whether it is empty, never what is inside (GAME_SPEC 10).
 * Size and look come from items.json world_objects and visuals.json.
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVLootContainer : public AActor
{
	GENERATED_BODY()

public:
	ASVLootContainer();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Server: what it is (loot_box, player_body, catalyst_drop) and what it holds. Call before or right after spawning. */
	void ServerSetup(FName InObjectKind, const TArray<FSVItemStack>& InContents, bool bInDestroyWhenEmpty);
	/** Server: contents (never replicated). */
	FSVInventory& GetContents() { return Contents; }
	/** Server: call after changing the contents. */
	void ServerContentsChanged();

	FName GetObjectKind() const { return ObjectKind; }
	/** Object kind of a player-built chest (M5): opened like the Bank, never emptied by one click. */
	static const FName ChestKind;
	bool IsEmpty() const { return bEmpty; }
	/** Half size of the box, for reach checks. */
	FVector GetHalfExtent() const;

	/** Server bookkeeping for saved loot boxes: which box of which zone generation this is (INDEX_NONE for others). */
	int32 SaveIndex = INDEX_NONE;
	FString SaveZoneKey;
	/** Server (M6.3 Scavenging): the table a freshly rolled box came from and the seed for one more roll; None once used
	 *  or for a box restored from a save (so a restart never gives a second extra roll). */
	FName ExtraRollTable;
	uint64 ExtraRollSeed = 0;
	/** Server: players who have searched this box (Scavenging gains once per player and box). */
	TSet<FString> SearchedBy;
	/** Server: the body Echoes can eat, if this is a player body. */
	uint64 BodyFoodId = 0;
	/** Server (M5): the built chest piece this is (zone and piece id), or INDEX_NONE. */
	FZoneCoord ChestZone;
	int32 ChestPieceId = INDEX_NONE;
	/** Server (M5, loose items): seconds spent in the sun, not under a roof (GAME_SPEC 9.4). */
	double SunExposedS = 0.0;
	/** Server: 0 fresh, 1 fading, 2 cracking (replicated for the look). */
	void ServerSetSunLook(uint8 Look);
	uint8 GetSunLook() const { return SunLook; }

private:
	UFUNCTION()
	void OnRep_Look();
	void ApplyLook();

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UStaticMeshComponent> Box;

	UPROPERTY(ReplicatedUsing = OnRep_Look)
	FName ObjectKind;

	UPROPERTY(ReplicatedUsing = OnRep_Look)
	bool bEmpty = false;

	UPROPERTY(ReplicatedUsing = OnRep_Look)
	uint8 SunLook = 0;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Material;

	FSVInventory Contents;
	bool bDestroyWhenEmpty = false;
};

/**
 * The ready-made Bank in the prototype Anchor (GAME_SPEC M3, 9.4). Players deposit and withdraw Catalyst and items here;
 * the bank's contents belong to each character and are kept with it.
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVBank : public AActor
{
	GENERATED_BODY()

public:
	ASVBank();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	FVector GetHalfExtent() const;

private:
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UStaticMeshComponent> Box;

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<class UTextRenderComponent> Label;
};
