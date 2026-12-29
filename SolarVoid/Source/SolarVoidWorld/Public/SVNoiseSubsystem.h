#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVNoiseSubsystem.generated.h"

/** A loud event that creatures can hear (GAME_SPEC 4.4: a collapsing building is loud). */
struct SOLARVOIDWORLD_API FSVNoiseEvent
{
	FVector Location = FVector::ZeroVector;
	float RadiusCm = 0.0f;
	FName Source;
	double ServerTime = 0.0;
};

/**
 * Where loud events are reported. M1 stub: records and logs them; creatures (M2) will listen.
 * Server only.
 */
UCLASS()
class SOLARVOIDWORLD_API USVNoiseSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	void ReportNoise(const FVector& Location, float RadiusCm, FName Source);
	const TArray<FSVNoiseEvent>& GetRecent() const { return Recent; }

	DECLARE_MULTICAST_DELEGATE_OneParam(FOnNoise, const FSVNoiseEvent&);
	FOnNoise OnNoise;

private:
	TArray<FSVNoiseEvent> Recent;
};
