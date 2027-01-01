#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "SVPlayerRules.h"
#include "SVCombat.generated.h"

class UPrimitiveComponent;

/**
 * One hit, from a player on an Echo or from an Echo on a player. Lives in Core so the Player and Creatures modules
 * can hurt each other without depending on each other (GAME_SPEC 11.1). The server builds and applies every hit.
 */
struct SOLARVOIDCORE_API FSVHit
{
	/** Damage before armour and weak points. */
	double Damage = 0.0;
	ESVHitMethod Method = ESVHitMethod::Other;
	/** The hit landed on the weak point: x weak_point_multiplier, ignores armour (GAME_SPEC 5.1). */
	bool bWeakPoint = false;
	/** Seconds the target stops (heavy melee). */
	double StaggerS = 0.0;
	FVector Location = FVector::ZeroVector;
	/** The controller (player) or actor (Echo) that hit. */
	TWeakObjectPtr<UObject> Instigator;
	/** Stable id of the attacking player (account/character), for kill credit. Empty for Echoes. */
	FString InstigatorKey;
	/** For a death report: "Echo, stage 2". */
	FString Cause;
	/** What exactly was struck (structures: the instanced shape and its instance), when known. */
	TWeakObjectPtr<const UPrimitiveComponent> Component;
	int32 Item = INDEX_NONE;
	/** Structures (M5): melee, firearm, explosive or echo; picks building.json damage_multipliers. */
	FName StructureSource;
	/** M6.5: the stage (1-6) of the Echo that struck, 0 if not an Echo (vehicles take damage by stage). */
	int32 EchoStage = 0;
};

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class USVHittable : public UInterface
{
	GENERATED_BODY()
};

/** Anything a hit can land on: player bodies and Echoes. Server only. */
class SOLARVOIDCORE_API ISVHittable
{
	GENERATED_BODY()

public:
	/** Applies a hit (server). */
	virtual void SVApplyHit(const FSVHit& Hit) = 0;
	/** Whether this target is hunting (aware of) the instigator: stealth hits need it unaware. */
	virtual bool SVIsHunting(const UObject* Attacker) const { return true; }
	/** World height above which a hit counts as the weak point (very large = no weak point). */
	virtual double SVWeakPointZ() const { return TNumericLimits<double>::Max(); }
	/** False once dead. */
	virtual bool SVIsAlive() const { return true; }
	/** An Echo (skills grow only from use on Echoes, M6.3). */
	virtual bool SVIsEcho() const { return false; }
	/** Multiplies this body's movement noise (Agility lowers it, Hush silences it). */
	virtual double SVNoiseMultiplier() const { return 1.0; }
	/** Structures (M5): whether this part (component and instance) can take a hit; terrain and props cannot. */
	virtual bool SVIsHittablePart(const UPrimitiveComponent* Component, int32 Item) const { return true; }
	/** M6.6: the name to show when this can be talked to (a person); empty: it cannot. */
	virtual FString SVTalkName() const { return FString(); }
};
