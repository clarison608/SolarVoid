#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "SVCharacterRecord.h"
#include "SVCombat.h"
#include "SVGameData.h"
#include "SVInventory.h"
#include "SVPlayerRules.h"
#include "SVPlayerTypes.h"
#include "SVRequestRules.h"
#include "SVCharacter.generated.h"

class UCameraComponent;
class UStaticMeshComponent;
class UTextRenderComponent;

/** Bank requests (GAME_SPEC 9.4). Item NAME_None with Count -1 means everything. */
UENUM()
enum class ESVBankOp : uint8
{
	Deposit,
	Withdraw,
};

/**
 * The player's body. First person only: the camera sits at the eyes (GAME_SPEC 1).
 * Size, eye height and speed come from player.json; the placeholder model comes from visuals.json (GAME_SPEC 13.1).
 * Movement is server-authoritative through UCharacterMovementComponent (client prediction, server correction).
 *
 * Survival (GAME_SPEC 6), attributes (7.1-7.2), abilities (7.3), weapons and inventory (8) all live here on the server;
 * the owning client gets a read-only copy for its HUD and sends requests that the server validates (GAME_SPEC 10).
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVCharacter : public ACharacter, public ISVHittable
{
	GENERATED_BODY()

public:
	ASVCharacter();

	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void OnRep_PlayerState() override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	UCameraComponent* GetFirstPersonCamera() const { return FirstPersonCamera; }

	/** Text shown above the body to other players. */
	FString GetLabelText() const;

	// ---- Server API, used by the game mode ----

	/** Takes over a saved character: stats, attributes, inventory, bank, abilities. */
	void ServerLoad(const FSVCharacterRecord& Record, const FString& InPlayerKey, TSharedPtr<FSVPlayerServices> InServices);
	/** Writes the body's current state back into the record (not where it stands: the game mode does that). */
	void ServerSave(FSVCharacterRecord& Record) const;
	/** Kill credit (GAME_SPEC 7.1): progress per attribute, indexed like progression.json attributes. */
	void ServerAddKillProgress(const TArray<double>& ProgressByAttribute, int32 Stage);
	/** Admin and loot: adds items that fit; returns how many. */
	int32 ServerGiveItem(FName Item, int32 Count);
	void ServerSetAttribute(FName Attribute, int32 Value);
	/** Admin: health, stamina, stability, hunger or thirst. */
	bool ServerSetVital(FName Vital, double Value);
	void ServerKill(const FString& Cause);
	bool IsDead() const { return bDead; }
	bool IsLoaded() const { return bLoaded; }
	const FString& GetPlayerKey() const { return PlayerKey; }
	const FSVAttributeSet& GetServerAttributes() const { return Attributes; }
	FSVInventory& GetServerInventory() { return Inventory; }
	const FSVInventory& GetServerBank() const { return Bank; }
	const FSVVitals& GetServerVitals() const { return Vitals; }
	const FString& GetLastDamageCause() const { return LastDamageCause; }
	/** Server: bank transfers applied (for tests and logs). */
	int32 GetBankTransfers() const { return BankTransfers; }

	// ---- Requests from the owning client (input) ----

	void RequestAttack();
	void RequestReload();
	void RequestEquip(FName Item);
	void RequestInteract();
	void RequestUseItem(FName Item);
	void RequestAbility(int32 Slot);
	void RequestChooseAbility(int32 Index);
	void RequestRankUp(int32 Slot);
	void RequestBank(ESVBankOp Op, FName Item, int32 Count);
	void SetSprinting(bool bWant);
	void CloseBank() { bBankOpen = false; }

	// ---- Read by the HUD (owning client) ----

	const FSVNetVitals& GetVitals() const { return NetVitals; }
	const TArray<FSVNetItem>& GetInventory() const { return NetInventory; }
	const TArray<FSVNetItem>& GetBank() const { return NetBank; }
	FName GetEquipped() const { return Equipped; }
	const TArray<int32>& GetAttributeValues() const { return NetAttributes; }
	const TArray<float>& GetAttributeProgress() const { return NetProgress; }
	const TArray<FSVNetAbility>& GetAbilities() const { return NetAbilities; }
	const TArray<FName>& GetAbilityChoices() const { return NetChoices; }
	bool IsBankOpen() const { return bBankOpen; }
	bool IsSprinting() const { return bSprinting; }
	float GetReloadUntil() const { return ReloadUntil; }
	/** Timesense: exact seconds left in the zone, while the ability lasts. */
	bool GetTimesense(double& OutSecondsLeft, FString& OutZone) const;
	/** The thing in front of the camera that E would use ("Loot box", "Bank"...), or empty. */
	FString GetFocusText() const;
	/** Movement noise radius right now, metres (HUD noise indicator). */
	double GetNoiseRadiusM() const;
	/** Short feedback after a hit ("Hit", "Weak point", "Kill"), with the server time it happened. */
	const FString& GetHitText(float& OutAt) const { OutAt = HitTextAt; return HitText; }
	double ServerNow() const;

	// ---- ISVHittable ----
	virtual void SVApplyHit(const FSVHit& Hit) override;
	virtual bool SVIsAlive() const override { return !bDead; }
	virtual double SVNoiseMultiplier() const override;

private:
	UFUNCTION(Server, Reliable) void ServerAttack(FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction);
	UFUNCTION(Server, Reliable) void ServerReload();
	UFUNCTION(Server, Reliable) void ServerEquip(FName Item);
	UFUNCTION(Server, Reliable) void ServerInteract(AActor* Target);
	UFUNCTION(Server, Reliable) void ServerUseItem(FName Item);
	UFUNCTION(Server, Reliable) void ServerUseAbility(int32 Slot);
	UFUNCTION(Server, Reliable) void ServerChooseAbility(int32 Index);
	UFUNCTION(Server, Reliable) void ServerRankUp(int32 Slot);
	UFUNCTION(Server, Reliable) void ServerBank(ESVBankOp Op, FName Item, int32 Count, const FString& RequestId);
	UFUNCTION(Server, Reliable) void ServerSetSprint(bool bWant);

	UFUNCTION(Client, Reliable) void ClientOpenBank(bool bOpen);
	UFUNCTION(Client, Reliable) void ClientTimesense(float SecondsLeft, float Duration, const FString& Zone);
	UFUNCTION(Client, Unreliable) void ClientHitConfirm(bool bWeakPoint, bool bKilled);
	UFUNCTION(Client, Reliable) void ClientNotice(const FString& Text);

	/** Applies player.json and visuals.json. Gameplay code never names a model directly. */
	void ApplyGameData();
	void RefreshLabel();
	void UpdateMovementSpeed();
	/** Server: per-tick survival, abilities, sprint history; replicates the owner's copy. */
	void ServerTick(float DeltaSeconds);
	void PublishToOwner();
	void PublishInventory();
	/** Server: offers ability choices for a newly unlocked slot. */
	void CheckAbilitySlots();
	bool ConsumeRequest();
	FVector EyeLocation() const;
	void MeleeAttack(const FSVWeaponDef& Weapon, const FVector& Origin, const FVector& Direction);
	void FireAttack(const FSVWeaponDef& Weapon, FSVItemStack& Stack, const FVector& Origin, const FVector& Direction);
	void LandHit(AActor* Target, const FVector& Where, double Damage, ESVHitMethod Method, double StaggerS);
	void MakeNoise(double RadiusM);
	void FinishReload();
	AActor* FindFocus() const;
	bool IsNearBank() const;
	const FSVWeaponDef* EquippedWeapon(FSVItemStack** OutStack = nullptr);

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UCameraComponent> FirstPersonCamera;

	/** Placeholder body: seen by everyone except its owner. */
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UStaticMeshComponent> Body;

	/** Name label above the body: seen by everyone except its owner. */
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UTextRenderComponent> NameLabel;

	// Replicated to the owner only (HUD).
	UPROPERTY(Replicated) FSVNetVitals NetVitals;
	UPROPERTY(Replicated) TArray<FSVNetItem> NetInventory;
	UPROPERTY(Replicated) TArray<FSVNetItem> NetBank;
	UPROPERTY(Replicated) TArray<int32> NetAttributes;
	UPROPERTY(Replicated) TArray<float> NetProgress;
	UPROPERTY(Replicated) TArray<FSVNetAbility> NetAbilities;
	UPROPERTY(Replicated) TArray<FName> NetChoices;
	UPROPERTY(Replicated) float ReloadUntil = 0.0f;
	// Replicated to everyone.
	UPROPERTY(Replicated) FName Equipped;
	UPROPERTY(Replicated) bool bSprinting = false;
	UPROPERTY(Replicated) bool bDead = false;

	// Server state.
	TSharedPtr<FSVPlayerServices> Services;
	FString PlayerKey;
	bool bLoaded = false;
	FSVAttributeSet Attributes;
	FSVVitals Vitals;
	FSVInventory Inventory;
	FSVInventory Bank;
	TArray<FSVAbilitySlot> Abilities;
	TArray<double> AbilityReadyAt;
	TArray<double> AbilityActiveUntil;
	TArray<FName> Choices;
	TArray<int32> KillsByStage;
	TArray<FString> AppliedTransfers;
	FSVSprintHistory Sprint;
	FVector LastServerLocation = FVector::ZeroVector;
	double SecondsSurvived = 0.0;
	double LastAttackAt = -1000.0;
	double HushUntil = 0.0;
	double MendUntil = 0.0;
	double MendPerS = 0.0;
	double NextPublish = 0.0;
	FString LastDamageCause;
	int32 BankTransfers = 0;
	FSVRateLimiter Requests = FSVRateLimiter(20.0, 40.0);
	FTimerHandle ReloadTimer;

	// Owning client state.
	bool bBankOpen = false;
	double TimesenseUntil = 0.0;
	double TimesenseSecondsAt = 0.0;
	double TimesenseReceivedAt = 0.0;
	FString TimesenseZone;
	FString HitText;
	float HitTextAt = -1000.0f;
	FRotator TremorOffset = FRotator::ZeroRotator;
};
