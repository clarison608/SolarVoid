#pragma once

#include "CoreMinimal.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "SVMovementComponent.generated.h"

/**
 * Character movement with the engine's speed-hack check reported (M4, GAME_SPEC 11.4: the server validates everything).
 * Detection and "pay back" are switched on in Config/DefaultGame.ini (GameNetworkManager bMovementTimeDiscrepancy*).
 * Moves too far for the server's own speed are corrected by the engine's normal server checks.
 */
UCLASS()
class SOLARVOIDPLAYER_API USVMovementComponent : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	/** Server: how many times this client's clock ran ahead of the server's (a speed hack, or a very bad connection). */
	int32 GetTimeDiscrepancies() const { return TimeDiscrepancies; }

protected:
	virtual void OnTimeDiscrepancyDetected(float CurrentTimeDiscrepancy, float LifetimeRawTimeDiscrepancy, float Lifetime, float CurrentMoveError) override;
	/**
	 * Another player's body on this client (a simulated proxy) is never pushed out of a character it overlaps. Its place is
	 * the server's alone. On a moving base the engine's proxy floor check resolves an overlap by moving the proxy, and the
	 * server never corrects a body standing still. The zone ground is Static now (ASVZoneActor), so this is a second guard
	 * for player structures and other movable floors (it fired hundreds of times in the PvP test on the old Movable ground).
	 */
	virtual bool ResolvePenetrationImpl(const FVector& Adjustment, const FHitResult& Hit, const FQuat& NewRotation) override;
	/**
	 * Another player's body on this client that stands still on the server, but sits away from the place the server last
	 * sent, goes back to that place. The server sends nothing new while a body stands still, so a copy that ended up
	 * elsewhere on this client stayed wrong for good. Seen in every net test: copies off by whole metres (2-23 m) along one
	 * axis, cause not found yet (SVProxySnap logs each correction).
	 */
	virtual void SimulatedTick(float DeltaSeconds) override;

private:
	int32 TimeDiscrepancies = 0;
	double NextProxyCheckAt = 0.0;
	double LastLoggedAt = -1000.0;
};