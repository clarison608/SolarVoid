#include "SVMovementComponent.h"

#include "SVCharacter.h"
#include "SolarVoidPlayerLog.h"

void USVMovementComponent::OnTimeDiscrepancyDetected(float CurrentTimeDiscrepancy, float LifetimeRawTimeDiscrepancy, float Lifetime, float CurrentMoveError)
{
	Super::OnTimeDiscrepancyDetected(CurrentTimeDiscrepancy, LifetimeRawTimeDiscrepancy, Lifetime, CurrentMoveError);
	TimeDiscrepancies += 1;
	// At most once a second: the engine calls this for every move while the client is ahead.
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	if (Now - LastLoggedAt >= 1.0)
	{
		LastLoggedAt = Now;
		const ASVCharacter* Body = Cast<ASVCharacter>(CharacterOwner);
		UE_LOG(LogSolarVoidPlayer, Warning, TEXT("SVMoveRefused: %s moved on a clock %.2f s ahead of the server (%.2f s over %.0f s); the extra time is paid back"),
			Body ? *Body->GetPlayerKey() : TEXT("?"), CurrentTimeDiscrepancy, LifetimeRawTimeDiscrepancy, Lifetime);
	}
}