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

private:
	int32 TimeDiscrepancies = 0;
	double LastLoggedAt = -1000.0;
};