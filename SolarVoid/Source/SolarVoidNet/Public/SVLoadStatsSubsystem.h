#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVLoadStatsSubsystem.generated.h"

/**
 * M7 server load (GAME_SPEC 11.5: a 30 Hz tick with 40 players, under 256 kbps per player). On a server, logs an
 * "SVLoad" line every -SVLoadStatsSeconds (default 60) and at shutdown: players, real tick rate, game-thread time per
 * frame (average, 99th percentile, worst), bytes sent to each player, replicated actors and memory. The numbers for
 * 8 players are projected to 40 from runs with fewer (docs/DECISIONS.md, M7).
 */
UCLASS()
class SOLARVOIDNET_API USVLoadStatsSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override { return bServer; }

private:
	void Sample();
	void Log(const TCHAR* Why);

	bool bServer = false;
	double WindowS = 60.0;
	double WindowStart = 0.0;
	double NextSample = 0.0;
	TArray<float> GameMs;
	double FrameSeconds = 0.0;
	int32 Frames = 0;
	double OutKbpsSum = 0.0;
	double OutKbpsMax = 0.0;
	double InKbpsSum = 0.0;
	int32 ConnSamples = 0;
	int32 MaxPlayers = 0;
	int32 NetActorsMax = 0;
};