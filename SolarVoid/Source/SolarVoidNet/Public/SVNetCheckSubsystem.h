#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVNetCheckSubsystem.generated.h"

/**
 * Automated multiplayer check, active only on a client started with -SVNetCheck (see Scripts/RunNetTest.ps1).
 * The local character walks in a circle through normal input; the subsystem watches the OTHER players'
 * characters and logs "SVNetCheck RESULT: PASS" once it has seen each expected remote player move.
 * Options: -SVNetCheckRemotes=1 -SVNetCheckSeconds=40 -SVNetCheckMinMoveCm=300 -SVNetCheckShot
 * -SVNetCheckZones=25 also requires that many zones rebuilt on this client with the server's layout hash (also at the end).
 * -SVNetCheckCollapseAt=10 asks the server (admin command) to collapse this player's zone after 10 s, through a full Fade.
 * -SVNetCheckExpectRespawn requires that this player is killed by a collapse and respawned with a new character.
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
	void CountZones();
	void WatchLife();

	int32 ExpectedRemotes = 1;
	double DurationSeconds = 40.0;
	double TimeoutSeconds = 180.0;
	double MinMoveCm = 300.0;
	bool bScreenshot = false;
	int32 ExpectedZones = 0;
	int32 ZonesVerified = 0;
	int32 ZonesMismatched = 0;
	double CollapseAt = -1.0;
	bool bExpectRespawn = false;
	bool bCollapseSent = false;
	bool bRespawned = false;
	TWeakObjectPtr<APawn> FirstPawn;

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

	/** People, animals and Echoes replicated to this client (M2): at least this many must be seen. */
	int32 ExpectedLife = 0;
	TMap<int64, FVector> LifeStart;
	TMap<int64, double> LifeMoved;
	int32 LifeEchoesSeen = 0;
	TSet<int64> LifeEchoIds;
	int32 LifeNow = 0;
	int32 LifeMovingCount() const;
};
