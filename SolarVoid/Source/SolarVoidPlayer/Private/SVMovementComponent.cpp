#include "SVMovementComponent.h"

#include "SVCharacter.h"
#include "SolarVoidPlayerLog.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "Engine/ReplicatedState.h"
#include "SVGameData.h"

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

bool USVMovementComponent::ResolvePenetrationImpl(const FVector& Adjustment, const FHitResult& Hit, const FQuat& NewRotation)
{
	if (CharacterOwner && CharacterOwner->GetLocalRole() == ROLE_SimulatedProxy && Cast<APawn>(Hit.GetActor()))
	{
		UE_LOG(LogSolarVoidPlayer, Verbose, TEXT("SVProxyPush: %s kept in place against %s (%.0f cm asked)"), *CharacterOwner->GetName(), *Hit.GetActor()->GetName(), Adjustment.Size());
		return false;
	}
	return Super::ResolvePenetrationImpl(Adjustment, Hit, NewRotation);
}

void USVMovementComponent::SimulatedTick(float DeltaSeconds)
{
	Super::SimulatedTick(DeltaSeconds);
	if (!CharacterOwner || !UpdatedComponent || CharacterOwner->GetLocalRole() != ROLE_SimulatedProxy || !GetWorld())
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	const FSVGameData& Data = FSVGameData::Get();
	if (Now < NextProxyCheckAt)
	{
		return;
	}
	NextProxyCheckAt = Now + Data.Player.ProxyCheckS;
	const FRepMovement& Rep = CharacterOwner->GetReplicatedMovement();
	if (CharacterOwner->GetReplicatedBasedMovement().HasRelativeLocation() || !Rep.LinearVelocity.IsNearlyZero(1.0) || Rep.Location.IsZero())
	{
		return;
	}
	const FVector Old = UpdatedComponent->GetComponentLocation();
	const FVector Server = FRepMovement::RebaseOntoLocalOrigin(Rep.Location, CharacterOwner);
	if (FVector::Dist(Old, Server) <= Data.Player.ProxyDriftCm)
	{
		return;
	}
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVProxySnap: %s was %.0f cm from where the server has it standing (%s -> %s)"),
		*CharacterOwner->GetName(), FVector::Dist(Old, Server), *Old.ToCompactString(), *Server.ToCompactString());
	const FQuat OldRotation = UpdatedComponent->GetComponentQuat();
	bNetworkSmoothingComplete = false;
	bJustTeleported = true;
	SmoothCorrection(Old, OldRotation, Server, Rep.Rotation.Quaternion());
	CharacterOwner->OnUpdateSimulatedPosition(Old, OldRotation);
}