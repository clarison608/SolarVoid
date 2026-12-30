#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVNoiseSubsystem.generated.h"

/** A loud event that creatures can hear (GAME_SPEC 4.4: a collapsing building is loud). */
struct SOLARVOIDWORLD_API FSVNoiseEvent
{
	FVector Location = FVector::ZeroVector;
	float RadiusCm = 0.0f;
	/** Kind of noise (walk, sprint, gunshot, building_collapse...). */
	FName Source;
	TWeakObjectPtr<AActor> Instigator;
	double ServerTime = 0.0;
};

/**
 * The one place every noise goes (GAME_SPEC 5.4: ReportNoise(Location, Radius, Instigator, Type)).
 * Echoes and people near turning listen through OnNoise. Server only.
 */
UCLASS()
class SOLARVOIDWORLD_API USVNoiseSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	void ReportNoise(const FVector& Location, float RadiusCm, AActor* Instigator, FName Type);
	const TArray<FSVNoiseEvent>& GetRecent() const { return Recent; }

	DECLARE_MULTICAST_DELEGATE_OneParam(FOnNoise, const FSVNoiseEvent&);
	FOnNoise OnNoise;

private:
	TArray<FSVNoiseEvent> Recent;
};
