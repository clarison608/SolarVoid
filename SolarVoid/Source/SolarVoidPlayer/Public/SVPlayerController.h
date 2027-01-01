#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "SVCueSubsystem.h"
#include "SVPlayerController.generated.h"

class ASVCharacter;
class UInputAction;
class UInstancedStaticMeshComponent;
class UInputMappingContext;
class UMaterialInstanceDynamic;
struct FInputActionValue;

/**
 * Player controller. Builds its Enhanced Input actions and key mappings in code, so no input assets are needed.
 * (Remappable controls come later, GAME_SPEC 13.)
 *
 * Keys: WASD move, mouse look, Space jump, Shift sprint (hold), Ctrl crouch (hold), left mouse attack, R reload, E use,
 * Q/F/G abilities 1-3, Tab character sheet.
 * Building (M5): B build mode on/off; in build mode the mouse wheel picks the piece, R turns it, left mouse places it.
 * X salvages and V repairs the built piece in view (any time). 8 places an explosive charge.
 * H starts moving your Core (the one in view): its outline follows the view, green where it fits and red where not; left
 * mouse moves it there (only if it fits; the Core stays put until then), R turns it, H again cancels.
 * Number keys depend on what is open:
 *   normal: 1-3 cycle the carried weapons with that key (1 melee, 2 bow/pistol/shotgun, 3 rifles), 4 use Catalyst, 5 eat,
 *           6 drink, 7 put the weapon away;
 *   sheet:  1-3 pick an offered ability, or raise the rank of ability 1-3 when nothing is offered;
 *   bank:   1 deposit everything, 2 withdraw everything, 3 deposit all Catalyst, 4 withdraw all Catalyst.
 * Crafting (M6.4): C opens the crafting panel: the mouse wheel picks a recipe, repair or upgrade and left mouse starts it.
 * Moving, attacking or being hurt stops a craft (nothing is lost).
 * Vehicles (M6.5): E on a car or motorbike gets in (driver's seat first), E again gets out (below 4 m/s). Driving: W/S
 * speed and reverse, A/D steer, Space brake; the driver cannot fight, passengers can. Beside a vehicle or at a gas station
 * the C panel also lists refuelling, pumping, filling cans, plates, repairs and searching the vehicle.
 * Drone (M6.5): Z launches the drone carried (or lands the one flying). Flying: move keys, Space up, Ctrl down.
 * When dead: Space or E asks to respawn.
 */
/**
 * M6.4: one line of the crafting panel. Kind 1 craft a recipe, 2 repair the weapon in Slot, 3 use Upgrade on it;
 * M6.5: 4-10 a vehicle job (ESVVehicleJob) on Vehicle, with the fuel can in Slot where it needs one.
 */
struct SOLARVOIDPLAYER_API FSVCraftEntry
{
	TWeakObjectPtr<class ASVVehicle> Vehicle;
	uint8 Kind = 1;
	FName Recipe;
	FName Upgrade;
	int32 Slot = INDEX_NONE;
	FString Label;
	/** Its cost, or why it cannot be done now. */
	FString Detail;
	bool bReady = false;
};

UCLASS()
class SOLARVOIDPLAYER_API ASVPlayerController : public APlayerController, public ISVCueListener
{
	GENERATED_BODY()

public:
	/** M6.8: the server tells this player about a cue in hearing range (USVCueSubsystem::Send). */
	virtual void SVSendCue(FName Cue, const FVector& At) override { ClientCue(Cue, At); }

	/** M6.5 (net checks): hold movement keys, Space and Ctrl as a player would; bOn false lets go. */
	void SetTestInput(bool bOn, const FVector2D& Move = FVector2D::ZeroVector, bool bSpace = false, bool bCtrl = false) { bTestInput = bOn; TestMove = Move; bTestSpace = bSpace; bTestCtrl = bCtrl; }
	ASVPlayerController();

	/** Console: "SVAdmin sv.Zone.Collapse 1 2" runs a debug command on the server. Development builds only (GAME_SPEC 11.4). */
	UFUNCTION(Exec)
	void SVAdmin(const FString& Command);

	/** Console: logs out. The first call warns that the body stays in the world; a second call within 10 s confirms. */
	UFUNCTION(Exec)
	void SVLogout();

	/** Console (and Space/E when dead): ask to respawn in a Fresh zone. */
	UFUNCTION(Exec)
	void SVRespawn() { ServerRequestRespawn(); }

	// Groups (GAME_SPEC 10). Keys: T invites the player in front, Y accepts the newest invite, M places a marker.
	/** Console: invite a player by character name (or the player in front with no name). */
	UFUNCTION(Exec) void SVInvite(const FString& Name);
	/** Console: accept the invite from Name (newest invite with no name). */
	UFUNCTION(Exec) void SVAccept(const FString& Name);
	UFUNCTION(Exec) void SVLeave();
	/** Console: the leader removes a member. */
	UFUNCTION(Exec) void SVKick(const FString& Name);
	/** Console: place a marker where the camera points. */
	UFUNCTION(Exec) void SVMarker();

	bool IsSheetOpen() const { return bSheetOpen; }
	/** M6.4 crafting panel. */
	bool IsCraftOpen() const { return bCraftOpen; }
	int32 GetCraftIndex() const { return CraftIndex; }
	/** What the panel lists now: every recipe, then repairs and upgrades for the weapons carried, checked like the server does. */
	TArray<FSVCraftEntry> GetCraftEntries() const;
	void ToggleCraft();
	void DoCraftEntry();
	/** M5 build mode: the piece being placed (none when off) and its yaw. */
	FName GetBuildPiece() const;
	bool IsBuildMode() const { return bBuildMode; }
	/** The piece the outline shows: the build piece, or the Core while moving it. */
	FName GetPreviewPiece() const;
	double GetBuildYaw() const { return BuildYaw; }
	virtual void PlayerTick(float DeltaTime) override;
	/** Non-empty while the logout warning is showing. */
	FString GetLogoutWarning() const;

	/** Server: set by the game mode; called when the dead player asks to respawn. */
	TFunction<void(ASVPlayerController& Controller)> OnRespawnRequested;
	/** Server: set by the game mode; the player is leaving and the engine would destroy the body. Return true if handled. */
	TFunction<bool(ASVPlayerController& Controller)> OnPawnLeavingGame;
	virtual void PawnLeavingGame() override;
	/** Server: the caller of the admin command being run, so sv.Admin.* commands can resolve "me". */
	static TWeakObjectPtr<ASVPlayerController> CurrentAdmin;

protected:
	UFUNCTION(Server, Reliable)
	void ServerAdmin(const FString& Command);

	UFUNCTION(Client, Reliable)
	void ClientAdminReply(const FString& Reply);

	/** M6.8: a sound and effect to play here (lost now and then under load: cosmetic only). */
	UFUNCTION(Client, Unreliable)
	void ClientCue(FName Cue, FVector_NetQuantize At);

	UFUNCTION(Server, Reliable)
	void ServerRequestRespawn();

	virtual void BeginPlay() override;
	virtual void SetupInputComponent() override;

private:
	void CreateInputObjects();
	UInputAction* NewAction(const TCHAR* Name, bool bAxis2D);
	ASVCharacter* GetSVCharacter() const;
	void Move(const FInputActionValue& Value);
	void Look(const FInputActionValue& Value);
	void JumpStarted(const FInputActionValue& Value);
	void JumpCompleted(const FInputActionValue& Value);
	void Fire();
	void Interact();
	void NumberKey(int32 Number);
	void UseFirstOfKind(uint8 Kind);
	void ToggleBuild();
	void CycleBuild(int32 Step);
	void UpdatePreview();
	void ToggleCoreMove();

	UPROPERTY(Transient) TObjectPtr<UInputMappingContext> MappingContext;
	UPROPERTY(Transient) TObjectPtr<UInputAction> MoveAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> LookAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> JumpAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> SprintAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> CrouchAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> FireAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> ReloadAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> InteractAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> SheetAction;
	UPROPERTY(Transient) TArray<TObjectPtr<UInputAction>> AbilityActions;
	UPROPERTY(Transient) TObjectPtr<UInputAction> InviteAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> AcceptAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> MarkerAction;
	UPROPERTY(Transient) TArray<TObjectPtr<UInputAction>> NumberActions;
	UPROPERTY(Transient) TObjectPtr<UInputAction> BuildAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> SalvageAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> RepairAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> MoveCoreAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> CraftAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> DroneAction;
	/** Outline colours: fits (green) and does not fit or not checked yet (red). */
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> PreviewOk;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> PreviewBad;
	UPROPERTY(Transient) TObjectPtr<UInputAction> WheelUpAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> WheelDownAction;
	/** Client-only outline of the piece about to be placed. */
	UPROPERTY(Transient) TObjectPtr<UInstancedStaticMeshComponent> Preview;

	bool bBuildMode = false;
	int32 BuildIndex = 0;
	double BuildYaw = 0.0;
	bool bWasMovingCore = false;
	double LastPlacementCheckAt = -1000.0;

	bool bSheetOpen = false;
	bool bCraftOpen = false;
	int32 CraftIndex = 0;
	double LastFireAt = -1000.0;
	double LogoutConfirmUntil = 0.0;
	/** M6.5: movement keys this frame (driving and the drone take them instead of the body), Space and Ctrl held. */
	FVector2D PendingMove = FVector2D::ZeroVector;
	bool bSpaceHeld = false;
	bool bCtrlHeld = false;
	/** M6.5 (net checks): held keys standing in for the player's (driving and the drone). */
	bool bTestInput = false;
	FVector2D TestMove = FVector2D::ZeroVector;
	bool bTestSpace = false;
	bool bTestCtrl = false;
	/** M6.5: the view turns with the vehicle the player sits in. */
	TWeakObjectPtr<AActor> LastSeatVehicle;
	double LastSeatYaw = 0.0;
};
