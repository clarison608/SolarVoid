#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "SVGameMode.generated.h"

/**
 * Server-only game rules. Exists only on the server (dedicated in normal play).
 * Refuses to run on invalid game data, and enforces max_players from server.json.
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
};
