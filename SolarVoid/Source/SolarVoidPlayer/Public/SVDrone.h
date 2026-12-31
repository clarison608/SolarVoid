#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SVCombat.h"
#include "SVInventory.h"
#include "SVDrone.generated.h"

class ASVCharacter;
class UCameraComponent;
class USphereComponent;
class UStaticMeshComponent;

/**
 * M6.5 drone (GAME_SPEC 8: "a camera view away from the body, up to 150 m for 3 minutes. It makes noise and can be shot
 * down. The player's body stays where it is and can be attacked"; owner ruling: a Workshop item that recharges).
 * The pilot's client flies it (movement keys, Space up, Ctrl down) and sends where it is; the server checks each move
 * (speed, height, never through walls), drains the battery, makes noise, and lands it when the battery is flat, the
 * signal is lost past range_m, the pilot asks (Z), or the body dies. A landed drone is its item again: back in the
 * pilot's hands when it lands within pickup_reach_m of the body, otherwise lying on the ground. Shot down, it is lost.
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVDrone : public AActor, public ISVHittable
{
	GENERATED_BODY()

public:
	ASVDrone();

	/** Server: take off from the body with this drone item (its Loaded is the battery). */
	void ServerStart(ASVCharacter& InBody, const FSVItemStack& InItem);
	/** Server: come down where it is and become its item again. */
	void ServerLand(const FString& Why);

	ASVCharacter* GetBody() const { return Body; }
	float GetBattery() const { return Battery; }
	float GetHealth() const { return Health; }
	/** Metres from the body, flat. */
	double GetRangeM() const;
	/** Pilot's client: movement this frame (x forward, y right, z up), each -1..1. */
	void SetLocalInput(const FVector& Input) { LocalInput = Input; }

	// ISVHittable
	virtual void SVApplyHit(const FSVHit& Hit) override;
	virtual bool SVIsAlive() const override { return Health > 0.0f; }

	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void PostNetReceiveLocationAndRotation() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

protected:
	UFUNCTION(Server, Unreliable)
	void ServerDroneMove(FVector_NetQuantize10 Location);
	UFUNCTION(Client, Reliable)
	void ClientDroneCorrect(FVector_NetQuantize10 Location);

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<USphereComponent> Sphere;
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UStaticMeshComponent> Mesh;
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UCameraComponent> Camera;

	UPROPERTY(Replicated) TObjectPtr<ASVCharacter> Body;
	UPROPERTY(Replicated) float Battery = 0.0f;
	UPROPERTY(Replicated) float Health = 0.0f;

private:
	bool IsPilotHere() const;
	FVector GroundBelow(const FVector& At) const;

	FSVItemStack Item;
	FVector LocalInput = FVector::ZeroVector;
	double SendAccumulator = 0.0;
	double LastMoveAt = -1.0;
	double MoveBudgetS = 0.0;
	double NextNoiseAt = 0.0;
	bool bLanded = false;
};
