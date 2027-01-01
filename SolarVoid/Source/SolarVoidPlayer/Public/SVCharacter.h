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
	ASVCharacter(const FObjectInitializer& ObjectInitializer);

	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void OnRep_PlayerState() override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	UCameraComponent* GetFirstPersonCamera() const { return FirstPersonCamera; }
	/** Farsight (M6.3) moves the view away from the body on the owning client. */
	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;
	/** During Farsight, movement input moves the view, not the body. */
	virtual void AddMovementInput(FVector WorldDirection, float ScaleValue = 1.0f, bool bForce = false) override;

	/** Text shown above the body to other players. */
	FString GetLabelText() const;

	// ---- Server API, used by the game mode ----

	/** Takes over a saved character: stats, attributes, inventory, bank, abilities. */
	void ServerLoad(const FSVCharacterRecord& Record, const FString& InPlayerKey, TSharedPtr<FSVPlayerServices> InServices);
	/** Writes the body's current state back into the record (not where it stands: the game mode does that). */
	void ServerSave(FSVCharacterRecord& Record) const;
	/** Kill credit (GAME_SPEC 7.1): progress per attribute, indexed like progression.json attributes. */
	void ServerAddKillProgress(const TArray<double>& ProgressByAttribute, int32 Stage);
	/** Server: one use of a skill (GAME_SPEC 7.4); Key names what it was used on, so repeats are worth less. Returns the gain. */
	double ServerSkillGain(FName Skill, FName Action, uint32 Key, double Scale = 1.0);
	/** Server: a skill effect at this character's level (progression.json skills.effects). */
	double SkillReduction(FName Skill, FName Effect) const;
	double SkillBonus(FName Skill, FName Effect) const;
	/** Server (admin, tests). */
	FSVSkillSet& GetServerSkills() { return Skills; }
	bool ServerGrantAbility(FName Id, int32 Rank);
	bool ServerSetSkill(FName Skill, double Value);
	/** Sets the wear of the first stack of Item (admin, tests). False if not carried. */
	bool ServerSetWear(FName Item, int32 Wear);
	/** M6.5 (tests): set what a carried item holds (fuel in a can, battery in a drone). */
	bool ServerSetLoaded(FName Item, int32 Loaded);
	/** Admin and loot: adds items that fit; returns how many. */
	int32 ServerGiveItem(FName Item, int32 Count);
	void ServerSetAttribute(FName Attribute, int32 Value);
	/** Admin: health, stamina, stability, hunger or thirst. */
	bool ServerSetVital(FName Vital, double Value);
	void ServerKill(const FString& Cause, const FString& KillerKey = FString());
	/** Alignment (owner ruling, M4): adds Delta, clamped to alignment.json min..max, and logs the reason. */
	void ServerAddAlignment(double Delta, const FString& Reason);
	double GetServerAlignment() const { return Alignment; }
	void ServerCountKill(bool bPlayer) { (bPlayer ? PlayersKilled : CitizensKilled) += 1; }
	/** PvP flags, group and markers for this player's HUD (owner only). */
	void ServerSetSocial(TArray<FSVNetPvpFlag> Flags, TArray<FSVNetGroupMember> Group, TArray<FSVNetMarker> Markers, TArray<FString> Invites);
	/** A message shown large in the middle of the screen (PvP turning on, GAME_SPEC 10.1). */
	UFUNCTION(Client, Reliable) void ClientAlert(const FString& Text, bool bUrgent);
	UFUNCTION(Client, Reliable) void ClientNotice(const FString& Text);
	/** Name with the alignment tier (for death reports). */
	FString GetCharacterName() const;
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
	/** M6.4 crafting (owning client): make a recipe, repair or upgrade a carried item (by inventory slot), stop the job. */
	void RequestCraft(FName Recipe) { ServerCraft(Recipe); }
	void RequestRepair(int32 Slot) { ServerRepairItem(Slot); }
	void RequestUpgrade(FName Upgrade, int32 Slot) { ServerUpgradeItem(Upgrade, Slot); }
	void RequestCancelCraft() { ServerCancelCraft(); }
	void RequestEquip(FName Item);
	void RequestInteract();
	void RequestUseItem(FName Item);
	void RequestAbility(int32 Slot);
	void RequestChooseAbility(int32 Index);
	void RequestRankUp(int32 Slot);
	void RequestBank(ESVBankOp Op, FName Item, int32 Count);
	void SetSprinting(bool bWant);
	void CloseBank();
	/** M5: build the piece where the view meets the world. */
	void RequestBuild(FName Piece, double YawDeg);
	/** M5: salvage or repair the piece in view, or start moving the Core in view. */
	void RequestStructure(ESVStructureOp Op);
	/** M5 (owner ruling): finish moving the Core to where the view meets the world. Nothing moves unless the spot is good. */
	void RequestMoveCore(double YawDeg);
	/** M5: ask the server whether the outline fits (answer in IsPlacementOk). */
	void RequestPlacementCheck(FName Piece, double YawDeg, bool bMoveCore);
	/** Client: moving the Core (the server accepted the start). */
	bool IsMovingCore() const { return bMovingCore; }
	double GetCoreMoveYaw() const { return CoreMoveYaw; }
	void CancelCoreMove() { bMovingCore = false; }
	/** Client: the server's last answer on the outline, fresh for a second. */
	bool IsPlacementOk(FString& OutWhy) const;
	/** Server: tell the owning client it is moving its Core (or no longer). */
	UFUNCTION(Client, Reliable) void ClientCoreMove(bool bMoving, float YawDeg);
	/** Server: takes all of these items or none. */
	bool ServerTakeItems(const TArray<FSVItemCost>& Items);
	/** Server: the chest this player has open, if any. */
	class ASVLootContainer* GetOpenChest() const { return OpenChest.Get(); }
	/** Server: the eye point and view direction (for requests the server traces itself). */
	FVector GetServerEye() const { return EyeLocation(); }
	/** Group: Invite with an empty name invites the player in front of the camera. */
	void RequestGroup(ESVGroupOp Op, const FString& Name);
	/** Places this player's marker where the camera points. */
	void RequestMarker();

	// ---- Read by the HUD (owning client) ----

	const FSVNetVitals& GetVitals() const { return NetVitals; }
	const TArray<FSVNetItem>& GetInventory() const { return NetInventory; }
	const TArray<FSVNetItem>& GetBank() const { return NetBank; }
	FName GetEquipped() const { return Equipped; }
	const TArray<int32>& GetAttributeValues() const { return NetAttributes; }
	const TArray<float>& GetAttributeProgress() const { return NetProgress; }
	const TArray<FSVNetAbility>& GetAbilities() const { return NetAbilities; }
	const TArray<FName>& GetAbilityChoices() const { return NetChoices; }
	/** Skill values, indexed like progression.json skills.ids (M6.3). */
	const TArray<float>& GetSkills() const { return NetSkills; }
	/** Pulse: Echoes revealed (positions at the last update) and until when, server time. */
	const TArray<FVector_NetQuantize>& GetPulseMarks(double& OutUntil) const { OutUntil = PulseShownUntil; return PulseMarks; }
	/** Farsight: the view is away from the body and the body cannot move (server and owning client). */
	bool IsFarsightActive() const;
	FVector GetFarsightView() const { return FarsightView; }
	/** Brace: damage taken is reduced (server). */
	double GetDamageTakenMultiplier() const;
	bool IsBankOpen() const { return bBankOpen; }
	/** The open panel is a chest, not the Bank. */
	bool IsChestOpen() const { return bBankOpen && bChestOpen; }
	bool IsSprinting() const { return bSprinting; }
	float GetReloadUntil() const { return ReloadUntil; }
	/** M6.4: the best crafting station in reach (owner), and the job under way (Kind 0 = none). */
	ESVStation GetStation() const { return ESVStation(NetStation); }
	const FSVNetCraft& GetCraft() const { return NetCraft; }

	// ---- M6.5 vehicles and the drone ----
	class ASVVehicle* GetVehicle() const { return SeatVehicle; }
	int32 GetSeat() const { return SeatVehicle ? int32(SeatIndex) : INDEX_NONE; }
	bool IsDriving() const { return SeatVehicle && SeatIndex == 0; }
	/** Server (called by the vehicle): sit in Seat, at SeatCm from the vehicle's centre. */
	void SitIn(class ASVVehicle* Vehicle, int32 Seat, const FVector& SeatCm);
	/** Server (called by the vehicle): out of it, standing at At. */
	void StandUp(const FVector& At);
	/** Any machine: seated or not, set movement and collision to match. */
	void OnSeatChanged();
	/** Owning client: a job beside a vehicle or at a gas station (ESVVehicleJob), by inventory slot where it needs one. */
	void RequestVehicleJob(uint8 Job, class ASVVehicle* Vehicle, int32 Slot) { ServerVehicleJob(Job, Vehicle, Slot); }
	/** Owner: litres left at the gas station in reach, negative when there is none. */
	int32 GetFuelStationLitres() const { return NetFuelStation; }
	/** The drone this player is flying (owner), or null. */
	class ASVDrone* GetDrone() const { return ActiveDrone; }
	/** Owning client (Z): launch the drone carried, or land the one flying. */
	void RequestDrone();
	/** Server (called by the drone): it landed; its item comes back to hand, or lies at Feet. */
	void ServerDroneGone(const FSVItemStack& Item, bool bOnGround, const FVector& Feet = FVector::ZeroVector, const FString& Why = FString());
	/** Server (called by the drone): it was shot down at Feet. */
	void ServerDroneShotDown(const FVector& Feet);
	/** Timesense: exact seconds left in the zone, while the ability lasts. */
	bool GetTimesense(double& OutSecondsLeft, FString& OutZone) const;
	/** The thing in front of the camera that E would use ("Loot box", "Bank"...), or empty. */
	FString GetFocusText() const;
	/** M6.6: the talk panel (owning client). */
	const FSVTalkView& GetTalkView() const { return TalkView; }
	bool IsTalking() const { return TalkView.bOpen; }
	/** Owning client: ask the person being talked to (or Person, to start talking). */
	void RequestTalk(const FSVTalkRequest& Request, AActor* Person = nullptr);
	/** Owning client: close the talk panel. */
	void CloseTalk();
	/** Owning client: the trade list (their items, then the player's) with the offer so far, and the cursor on it. */
	TArray<FSVTalkRow> GetTalkRows() const;
	int32 GetTalkCursor() const { return TalkCursor; }
	void MoveTalkCursor(int32 Step);
	/** Adds one of the row under the cursor to the offer (up to what is carried). */
	void AddToOffer();
	void ClearOffer() { OfferGive.Reset(); OfferTake.Reset(); }
	/** Sends the offer as a trade. */
	void SendOffer();
	/** Server: what this body can carry, kg (items to the player from trades). */
	double ServerCarryKg() const;
	/** Movement noise radius right now, metres (HUD noise indicator). */
	double GetNoiseRadiusM() const;
	/** Short feedback after a hit ("Hit", "Weak point", "Kill"), with the server time it happened. */
	const FString& GetHitText(float& OutAt) const { OutAt = HitTextAt; return HitText; }
	float GetAlignment() const { return NetAlignment; }
	/** 0 Hostile, 1 Neutral, 2 Trusted: replicated to everyone (name tag). */
	uint8 GetAlignmentTier() const { return AlignmentTier; }
	FString GetAlignmentTierName() const;
	const TArray<FSVNetPvpFlag>& GetPvpFlags() const { return NetPvpFlags; }
	const TArray<FSVNetGroupMember>& GetGroup() const { return NetGroup; }
	const TArray<FSVNetMarker>& GetMarkers() const { return NetMarkers; }
	const TArray<FString>& GetInvites() const { return NetInvites; }
	const FString& GetAlert(float& OutAt, bool& bOutUrgent) const { OutAt = AlertAt; bOutUrgent = bAlertUrgent; return AlertText; }
	double ServerNow() const;

	// ---- ISVHittable ----
	virtual void SVApplyHit(const FSVHit& Hit) override;
	virtual bool SVIsAlive() const override { return !bDead; }
	virtual double SVNoiseMultiplier() const override;

	/** Server: requests refused for bad input (each one logged "SVRequestRefused: <key> <reason>"). */
	int32 GetRefusedRequests() const { return RefusedRequests; }

private:
	/** The M4 cheater check (USVNetCheckSubsystem, -SVNetCheckCheat) sends malformed requests straight to these. */
	friend class USVNetCheckSubsystem;
	/** Logs and counts a refused request. The caller then changes nothing. */
	void Refuse(const FString& Why);
	int32 RefusedRequests = 0;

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
	UFUNCTION(Server, Reliable) void ServerGroup(ESVGroupOp Op, const FString& Name, ASVCharacter* Target);
	UFUNCTION(Server, Reliable) void ServerMarker(FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction);
	UFUNCTION(Server, Reliable) void ServerBuild(FName Piece, float YawDeg, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction);
	UFUNCTION(Server, Reliable) void ServerStructure(ESVStructureOp Op, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction);
	UFUNCTION(Server, Reliable) void ServerMoveCore(float YawDeg, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction);
	UFUNCTION(Server, Unreliable) void ServerCheckPlacement(FName Piece, float YawDeg, FVector_NetQuantize Origin, FVector_NetQuantizeNormal Direction, bool bMoveCore);
	UFUNCTION(Client, Unreliable) void ClientPlacementResult(bool bOk, const FString& Why);
	/** Server: where a build request from this view lands (the view meets the world, within build_reach_m). */
	FVector BuildAimPoint(const FVector& From, const FVector& Dir) const;
	UFUNCTION(Server, Reliable) void ServerCloseStorage();
	UFUNCTION(Server, Reliable) void ServerCraft(FName Recipe);
	UFUNCTION(Server, Reliable) void ServerRepairItem(int32 Slot);
	UFUNCTION(Server, Reliable) void ServerUpgradeItem(FName Upgrade, int32 Slot);
	UFUNCTION(Server, Reliable) void ServerCancelCraft();
	UFUNCTION(Server, Reliable) void ServerEnterVehicle(class ASVVehicle* Vehicle);
	UFUNCTION(Server, Reliable) void ServerExitVehicle();
	UFUNCTION(Server, Reliable) void ServerVehicleJob(uint8 Job, class ASVVehicle* Vehicle, int32 Slot);
	UFUNCTION(Server, Reliable) void ServerLaunchDrone();
	UFUNCTION(Server, Reliable) void ServerLandDrone();
	UFUNCTION(Server, Reliable) void ServerTalk(AActor* Person, const FSVTalkRequest& Request);
	UFUNCTION(Client, Reliable) void ClientTalk(const FSVTalkView& View);
	/** Server: closes the talk panel once the person is gone or out of reach. */
	void CheckTalkReach();
	bool InTalkReach(const AActor& Person) const;
	UFUNCTION() void OnRep_Seat();
	UFUNCTION(Client, Reliable) void ClientPlaceAt(FVector_NetQuantize At);
	UFUNCTION() void OnRep_Drone();
	/** Checks a claimed view origin against the eyes; returns the one to use. */
	FVector CheckedOrigin(const FVector& Origin, const TCHAR* What);
	UFUNCTION() void OnRep_AlignmentTier();

	UFUNCTION(Client, Reliable) void ClientOpenBank(bool bOpen);
	UFUNCTION(Client, Reliable) void ClientOpenChest(bool bOpen);
	UFUNCTION(Client, Reliable) void ClientTimesense(float SecondsLeft, float Duration, const FString& Zone);
	UFUNCTION(Client, Unreliable) void ClientHitConfirm(bool bWeakPoint, bool bKilled);
	UFUNCTION(Client, Reliable) void ClientPulse(const TArray<FVector_NetQuantize>& Marks, float Until);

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
	/** M6.3 abilities that act on the world (server). */
	bool AbilityBlink(double DistanceM);
	int32 AbilityShove(const FSVAbilityDef& Def, double PushMps, double StaggerS);
	void SendPulse();
	/** Fire and reload speed (Overclock), 1 when not active. */
	double SpeedBonus() const;
	void LandHit(AActor* Target, const FVector& Where, double Damage, ESVHitMethod Method, double StaggerS, const FHitResult* Struck = nullptr);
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
	UPROPERTY(Replicated) TArray<float> NetSkills;
	/** Server time Farsight ends (owner: stop moving the body, move the view). */
	UPROPERTY(Replicated) float FarsightUntil = 0.0f;
	UPROPERTY(Replicated) float ReloadUntil = 0.0f;
	UPROPERTY(Replicated) uint8 NetStation = 0;
	UPROPERTY(Replicated) int16 NetFuelStation = -1;
	UPROPERTY(ReplicatedUsing = OnRep_Drone) TObjectPtr<class ASVDrone> ActiveDrone;
	UPROPERTY(ReplicatedUsing = OnRep_Seat) TObjectPtr<class ASVVehicle> SeatVehicle;
	UPROPERTY(ReplicatedUsing = OnRep_Seat) int8 SeatIndex = -1;
	UPROPERTY(Replicated) FSVNetCraft NetCraft;
	UPROPERTY(Replicated) float NetAlignment = 0.0f;
	UPROPERTY(Replicated) TArray<FSVNetPvpFlag> NetPvpFlags;
	UPROPERTY(Replicated) TArray<FSVNetGroupMember> NetGroup;
	UPROPERTY(Replicated) TArray<FSVNetMarker> NetMarkers;
	UPROPERTY(Replicated) TArray<FString> NetInvites;
	// Replicated to everyone.
	UPROPERTY(Replicated) FName Equipped;
	UPROPERTY(Replicated) bool bSprinting = false;
	UPROPERTY(Replicated) bool bDead = false;
	UPROPERTY(ReplicatedUsing = OnRep_AlignmentTier) uint8 AlignmentTier = 1;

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
	/** Fire rate on the server (weapons.json rate_tolerance, rate_jitter_s). */
	FSVAttackClock AttackClock;
	double HushUntil = 0.0;
	double MendUntil = 0.0;
	double MendPerS = 0.0;
	FSVSkillSet Skills;
	double BraceUntil = 0.0;
	double BraceReduction = 0.0;
	double OverclockUntil = 0.0;
	double OverclockBonus = 0.0;
	double PulseUntil = 0.0;
	double PulseRadiusCm = 0.0;
	double NextPulseAt = 0.0;
	/** M6.4: the crafting job (one at a time). Kind 1 craft, 2 repair, 3 upgrade. */
	uint8 CraftKind = 0;
	FName CraftRecipe;
	FName CraftUpgrade;
	FName CraftItem;
	int32 CraftSlot = INDEX_NONE;
	FVector CraftFrom = FVector::ZeroVector;
	double CraftUntil = 0.0;
	double NextStationCheck = 0.0;
	ESVStation StationHere() const;
	/** M6.5: the vehicle job (CraftKind 4-10). */
	TWeakObjectPtr<class ASVVehicle> CraftVehicle;
	bool CheckVehicleJob(uint8 Job, class ASVVehicle* Vehicle, int32 Slot, FString& OutWhy, double& OutSeconds, FString& OutWhat) const;
	void FinishVehicleJob(uint8 Job);
	double DroneRechargeCarry = 0.0;
	double NextRechargeAt = 0.0;
	bool bSeatApplied = false;
	TWeakObjectPtr<class ASVVehicle> AppliedVehicle;
	void StartCraftJob(uint8 Kind, double Seconds, const FString& What);
	void CancelCraft(const FString& Why);
	void FinishCraft();
	double NextPublish = 0.0;
	FString LastDamageCause;
	int32 BankTransfers = 0;
	double Alignment = 0.0;
	int32 CitizensKilled = 0;
	int32 PlayersKilled = 0;
	FSVRateLimiter Requests = FSVRateLimiter(20.0, 40.0);
	FTimerHandle ReloadTimer;

	// Owning client state.
	bool bBankOpen = false;
	bool bChestOpen = false;
	/** Server: the chest whose contents the storage panel shows (instead of the Bank). */
	TWeakObjectPtr<class ASVLootContainer> OpenChest;
	/** M6.6: the talk panel (client copy), the person it is with on the client and on the server. */
	FSVTalkView TalkView;
	TWeakObjectPtr<AActor> TalkActor;
	TWeakObjectPtr<AActor> ServerTalkActor;
	TMap<FName, int32> OfferGive;
	TMap<FName, int32> OfferTake;
	int32 TalkCursor = 0;
	double TimesenseUntil = 0.0;
	double TimesenseSecondsAt = 0.0;
	double TimesenseReceivedAt = 0.0;
	FString TimesenseZone;
	FString HitText;
	float HitTextAt = -1000.0f;
	/** M5 Core move and outline checks (client copies; LastPlacementCheckAt is the server's rate limit). */
	bool bMovingCore = false;
	double CoreMoveYaw = 0.0;
	bool bPlacementOk = false;
	FString PlacementWhy;
	double PlacementAt = -1000.0;
	double LastPlacementCheckAt = -1000.0;
	FRotator TremorOffset = FRotator::ZeroRotator;
	/** Owning client (M6.3). */
	TArray<FVector_NetQuantize> PulseMarks;
	double PulseShownUntil = 0.0;
	FVector FarsightView = FVector::ZeroVector;
	FVector FarsightInput = FVector::ZeroVector;
	bool bFarsightWasActive = false;
	/** Clients refresh the name tag now and then: the character name and tier replicate after the body. */
	double NextLabelRefresh = 0.0;
	FString AlertText;
	float AlertAt = -1000.0f;
	bool bAlertUrgent = false;
};
