#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SVCharge.generated.h"

class UStaticMeshComponent;

/**
 * A placed explosive charge (GAME_SPEC 9.2, weapons.json explosives). The server counts down the fuse and then damages
 * every structure part in the radius (USVBuildSubsystem::Explode) and makes a loud noise. Clients see the charge.
 */
UCLASS()
class SOLARVOIDNET_API ASVCharge : public AActor
{
	GENERATED_BODY()

public:
	ASVCharge();
	virtual void BeginPlay() override;

	/** Server: arms the charge. Fires OnExploded when it goes off. */
	void ServerArm(FName InExplosive, const FString& InOwnerKey);

	TFunction<void(ASVCharge& Charge)> OnExploded;
	FName GetExplosive() const { return Explosive; }
	const FString& GetOwnerKey() const { return OwnerKey; }
	/** Server: seconds until it goes off. */
	float GetFuseLeft() const { return GetWorldTimerManager().GetTimerRemaining(Fuse); }

private:
	void Explode();

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UStaticMeshComponent> Mesh;

	FName Explosive;
	FString OwnerKey;
	FTimerHandle Fuse;
};
