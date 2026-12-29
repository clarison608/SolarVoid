#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "SVPlayerController.generated.h"

class UInputAction;
class UInputMappingContext;
struct FInputActionValue;

/**
 * Player controller. Builds its Enhanced Input actions and key mappings in code, so no input assets are needed.
 * Keys: WASD move, mouse look, Space jump. (Remappable controls come later, GAME_SPEC 13.)
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	ASVPlayerController();

	/** Console: "SVAdmin sv.Zone.Collapse 1 2" runs a debug command on the server. Development builds only (GAME_SPEC 11.4). */
	UFUNCTION(Exec)
	void SVAdmin(const FString& Command);

protected:
	UFUNCTION(Server, Reliable)
	void ServerAdmin(const FString& Command);

	UFUNCTION(Client, Reliable)
	void ClientAdminReply(const FString& Reply);

	virtual void BeginPlay() override;
	virtual void SetupInputComponent() override;

private:
	void CreateInputObjects();
	void Move(const FInputActionValue& Value);
	void Look(const FInputActionValue& Value);
	void JumpStarted(const FInputActionValue& Value);
	void JumpCompleted(const FInputActionValue& Value);

	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> MappingContext;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> MoveAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> LookAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> JumpAction;
};
