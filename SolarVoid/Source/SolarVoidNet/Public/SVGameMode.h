#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "SVZoneCoord.h"
#include "SVGameMode.generated.h"

/**
 * Server-only game rules. Exists only on the server (dedicated in normal play).
 * Refuses to run on invalid game data, and enforces max_players from server.json.
 * In the zone world, players spawn on open ground in a Fresh zone (GAME_SPEC 6.4).
 */
UCLASS()
class SOLARVOIDNET_API ASVGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ASVGameMode();

	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;
	virtual void BeginPlay() override;
	virtual void RestartPlayer(AController* NewPlayer) override;

	/** Number of players killed by zone collapses since start (for tests and logs). */
	int32 GetCollapseDeaths() const { return CollapseDeaths; }

private:
	/** Owner ruling 2026-12-29: players inside a collapsing zone die and respawn at a random ground point in a Fresh zone. */
	void HandleZoneCollapsed(const FZoneCoord& Coord);
	void RetryWaitingPlayers();

	UPROPERTY(Transient)
	TArray<TObjectPtr<AController>> WaitingForZone;

	FTimerHandle RetryTimer;
	int32 CollapseDeaths = 0;
};
