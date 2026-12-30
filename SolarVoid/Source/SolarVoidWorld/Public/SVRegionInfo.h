#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SVRegionInfo.generated.h"

class ADirectionalLight;

/**
 * Replicated region-wide facts: the one global day/night clock (GAME_SPEC 3.5).
 * Every machine turns the level's directional light from it, so all players share the same sun.
 */
UCLASS()
class SOLARVOIDWORLD_API ASVRegionInfo : public AActor
{
	GENERATED_BODY()

public:
	ASVRegionInfo();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void Tick(float DeltaSeconds) override;

	/** Server: anchor the clock (phase now, cycle length in real seconds after the time scale, day share). */
	void ServerSetClock(double PhaseNow, double CycleSeconds, double DayFraction);

	/** Day/night phase 0-1 at this moment on this machine. */
	double GetPhase() const;
	/** Phase at any server world time (past or future), for simulations that step through time. */
	double GetPhaseAt(double ServerTime) const;
	bool IsDayAt(double ServerTime) const;
	bool IsDay() const;

	static ASVRegionInfo* Find(const UWorld* World);

private:
	double ServerTimeNow() const;
	void ApplySun();

	UPROPERTY(Replicated) double PhaseAtRef = 0.0;
	UPROPERTY(Replicated) double RefServerTime = 0.0;
	UPROPERTY(Replicated) double CycleSeconds = 0.0;
	UPROPERTY(Replicated) double DayFraction = 0.0;

	UPROPERTY(Transient)
	TWeakObjectPtr<ADirectionalLight> Sun;
};
