#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerState.h"
#include "SVPlayerTypes.h"
#include "SVPlayerState.generated.h"

/**
 * Per-player state that outlives the body: account and character, lives remaining (GAME_SPEC 6.3), the last death report and
 * the respawn wait. Written only by the server (the game mode).
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVPlayerState : public APlayerState
{
	GENERATED_BODY()

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Always lives REMAINING (0-99). */
	UPROPERTY(Replicated) int32 LivesRemaining = 0;
	UPROPERTY(Replicated) int32 Level = 1;
	UPROPERTY(Replicated) FString CharacterName;
	UPROPERTY(Replicated) FString AccountName;
	/** Set when the account has no living character to play (after a final death, until an admin grants one). */
	UPROPERTY(Replicated) bool bNoCharacter = false;
	/** Seconds until a Fresh zone is expected (GAME_SPEC 6.4: show the wait); negative when not waiting. */
	UPROPERTY(Replicated) float RespawnWaitSeconds = -1.0f;
	UPROPERTY(Replicated) FSVDeathReport LastDeath;
	/** Server time of the last death (the HUD shows the report for a while). */
	UPROPERTY(Replicated) float LastDeathAt = -1000.0f;
	/** Server-only stable id of the character (kill credit, saves). */
	FString CharacterKey;
};
