#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "SVCombat.h"
#include "SVLifeCharacter.generated.h"

class UStaticMeshComponent;
class UTextRenderComponent;
class UMaterialInstanceDynamic;
struct FSVLifeRecord;

/** What clients need to show a person, animal or Echo (placeholder art, GAME_SPEC 13.1). */
USTRUCT()
struct SOLARVOIDCREATURES_API FSVLifeLook
{
	GENERATED_BODY()

	/** ESVLifeKind. */
	UPROPERTY() uint8 Kind = 0;
	UPROPERTY() uint8 Stage = 1;
	/** Exposure 0-100, rounded: people shift from white to orange. */
	UPROPERTY() uint8 Exposure = 0;
	/** ESVMind, for debug labels. */
	UPROPERTY() uint8 Mind = 0;
	UPROPERTY() int64 RecordId = 0;
	/** M6.6 people: name, whether they resist the sun (survivors carry a name label), and who they joined. */
	UPROPERTY() FString Name;
	UPROPERTY() bool bSurvivor = false;
	UPROPERTY() FString OwnerName;
	/** M7.4: a ghost of a player on the neighbouring Region's server (player body and size, Name shown above it). */
	UPROPERTY() bool bPlayer = false;

	bool operator==(const FSVLifeLook& O) const
	{
		return Kind == O.Kind && Stage == O.Stage && Exposure == O.Exposure && Mind == O.Mind && RecordId == O.RecordId
			&& Name == O.Name && bSurvivor == O.bSurvivor && OwnerName == O.OwnerName && bPlayer == O.bPlayer;
	}
};

/**
 * The actor that stands for one life record while a player is near (GAME_SPEC 5.5 Full and Reduced levels).
 * It owns no state of its own: the server's USVLifeSubsystem moves it and writes everything back to the record,
 * so promoting and demoting never changes who it is. Sizes and looks come from data (echoes.json, visuals.json).
 */
UCLASS()
class SOLARVOIDCREATURES_API ASVLifeCharacter : public ACharacter, public ISVHittable
{
	GENERATED_BODY()

public:
	ASVLifeCharacter();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void Tick(float DeltaSeconds) override;

	/** Server: show this record. Sets size, speed and look. */
	void ServerSetLook(const FSVLifeRecord& Record);
	/**
	 * M7.4 (server): make this a ghost of a body on the neighbouring Region's server. A ghost has no record here; the
	 * border code moves it, and hits on it are handed to OnGhostHit (sent to the owner) instead of this server's life sim.
	 */
	void ServerMakeGhost(const FSVLifeLook& InLook, const FString& InGhostKey);
	bool IsGhost() const { return bGhost; }
	const FString& GetGhostKey() const { return GhostKey; }
	static TFunction<void(ASVLifeCharacter&, const FSVHit&)> OnGhostHit;
	const FSVLifeLook& GetLook() const { return Look; }
	uint64 GetRecordId() const { return uint64(Look.RecordId); }

	/** Ground point under the capsule, cm. */
	FVector GetFeet() const;
	/** Capsule size for a record, from data. */
	static void BodySize(uint8 Kind, uint8 Stage, double& OutRadiusCm, double& OutHalfHeightCm);

	// ISVHittable (server): players' hits go to the record through USVLifeSubsystem.
	virtual void SVApplyHit(const FSVHit& Hit) override;
	virtual bool SVIsHunting(const UObject* Attacker) const override;
	virtual double SVWeakPointZ() const override;
	virtual bool SVIsAlive() const override;
	virtual bool SVIsEcho() const override;
	/** M6.6: people can be talked to (E). */
	virtual FString SVTalkName() const override;

	/** Debug: show kind, id and Mind above each one (sv.Life.Labels). */
	static bool AreLabelsEnabled();

private:
	UFUNCTION()
	void OnRep_Look();
	void ApplyLook();
	/** M6.8: Echo sounds from the replicated mind (client). */
	void TickEchoSound();
	uint8 HeardMind = 0;
	double NextIdleCallAt = 0.0;
	double LastAlertAt = -1.0e9;
	bool HasNameLabel() const;
	FString NameLabel() const;

	UPROPERTY(ReplicatedUsing = OnRep_Look)
	FSVLifeLook Look;
	bool bGhost = false;
	FString GhostKey;

	UPROPERTY(VisibleAnywhere, Category = "Life")
	TObjectPtr<UStaticMeshComponent> Body;

	/** Echo placeholders carry a floating stage number (GAME_SPEC 13.1). */
	UPROPERTY(VisibleAnywhere, Category = "Life")
	TObjectPtr<UTextRenderComponent> StageLabel;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> BodyMaterial;

	FName AppliedVisual;
};
