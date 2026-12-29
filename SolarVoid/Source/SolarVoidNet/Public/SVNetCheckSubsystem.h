#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVNetCheckSubsystem.generated.h"

/**
 * Automated multiplayer check, active only on a client started with -SVNetCheck (see Scripts/RunNetTest.ps1).
 * The local character walks in a circle through normal input; the subsystem watches the OTHER players'
 * characters and logs "SVNetCheck RESULT: PASS" once it has seen each expected remote player move.
 * Options: -SVNetCheckRemotes=1 -SVNetCheckSeconds=40 -SVNetCheckMinMoveCm=300 -SVNetCheckShot
 */
UCLASS()
class SOLARVOIDNET_API USVNetCheckSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	void Finish(bool bPassed, const FString& Reason);

	int32 ExpectedRemotes = 1;
	double DurationSeconds = 40.0;
	double TimeoutSeconds = 180.0;
	double MinMoveCm = 300.0;
	bool bScreenshot = false;

	double WallSeconds = 0.0;
	double ActiveSeconds = 0.0;
	double NextReport = 0.0;
	bool bPassed = false;
	bool bScreenshotTaken = false;
	bool bFinished = false;

	TMap<TWeakObjectPtr<APawn>, FVector> RemoteStart;
	TMap<TWeakObjectPtr<APawn>, double> RemoteMaxMoved;
	FVector LocalStart = FVector::ZeroVector;
	double LocalMaxMoved = 0.0;
};
