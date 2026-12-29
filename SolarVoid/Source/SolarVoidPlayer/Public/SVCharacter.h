#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "SVCharacter.generated.h"

class UCameraComponent;
class UStaticMeshComponent;
class UTextRenderComponent;

/**
 * The player's body. First person only: the camera sits at the eyes (GAME_SPEC 1).
 * Size, eye height and speed come from player.json; the placeholder model comes from visuals.json (GAME_SPEC 13.1).
 * Movement is server-authoritative through UCharacterMovementComponent (client prediction, server correction).
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	ASVCharacter();

	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void OnRep_PlayerState() override;
	virtual void PossessedBy(AController* NewController) override;

	UCameraComponent* GetFirstPersonCamera() const { return FirstPersonCamera; }

	/** Text shown above the body to other players. */
	FString GetLabelText() const;

private:
	/** Applies player.json and visuals.json. Gameplay code never names a model directly. */
	void ApplyGameData();
	void RefreshLabel();

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UCameraComponent> FirstPersonCamera;

	/** Placeholder body: seen by everyone except its owner. */
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UStaticMeshComponent> Body;

	/** Name label above the body: seen by everyone except its owner. */
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UTextRenderComponent> NameLabel;
};
