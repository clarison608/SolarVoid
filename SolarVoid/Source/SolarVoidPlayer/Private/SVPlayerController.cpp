#include "SVPlayerController.h"

#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/PlayerState.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "Misc/StringOutputDevice.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SolarVoidPlayerLog.h"

TWeakObjectPtr<ASVPlayerController> ASVPlayerController::CurrentAdmin;

namespace
{
	constexpr double LogoutConfirmS = 10.0;

	UInputModifierNegate* MakeNegate(UObject* Outer, bool bX, bool bY)
	{
		UInputModifierNegate* Negate = NewObject<UInputModifierNegate>(Outer);
		Negate->bX = bX;
		Negate->bY = bY;
		Negate->bZ = false;
		return Negate;
	}

	UInputModifierSwizzleAxis* MakeSwizzleYX(UObject* Outer)
	{
		UInputModifierSwizzleAxis* Swizzle = NewObject<UInputModifierSwizzleAxis>(Outer);
		Swizzle->Order = EInputAxisSwizzle::YXZ;
		return Swizzle;
	}
}

ASVPlayerController::ASVPlayerController()
{
}

UInputAction* ASVPlayerController::NewAction(const TCHAR* Name, bool bAxis2D)
{
	UInputAction* Action = NewObject<UInputAction>(this, Name);
	Action->ValueType = bAxis2D ? EInputActionValueType::Axis2D : EInputActionValueType::Boolean;
	return Action;
}

void ASVPlayerController::CreateInputObjects()
{
	if (MappingContext)
	{
		return;
	}

	MoveAction = NewAction(TEXT("IA_Move"), true);
	LookAction = NewAction(TEXT("IA_Look"), true);
	JumpAction = NewAction(TEXT("IA_Jump"), false);
	SprintAction = NewAction(TEXT("IA_Sprint"), false);
	CrouchAction = NewAction(TEXT("IA_Crouch"), false);
	FireAction = NewAction(TEXT("IA_Fire"), false);
	ReloadAction = NewAction(TEXT("IA_Reload"), false);
	InteractAction = NewAction(TEXT("IA_Interact"), false);
	SheetAction = NewAction(TEXT("IA_Sheet"), false);
	InviteAction = NewAction(TEXT("IA_Invite"), false);
	AcceptAction = NewAction(TEXT("IA_Accept"), false);
	MarkerAction = NewAction(TEXT("IA_Marker"), false);

	MappingContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Default"));

	// Move: X = right, Y = forward.
	MappingContext->MapKey(MoveAction, EKeys::D);
	MappingContext->MapKey(MoveAction, EKeys::A).Modifiers.Add(MakeNegate(MappingContext, true, false));
	MappingContext->MapKey(MoveAction, EKeys::W).Modifiers.Add(MakeSwizzleYX(MappingContext));
	{
		FEnhancedActionKeyMapping& Back = MappingContext->MapKey(MoveAction, EKeys::S);
		Back.Modifiers.Add(MakeSwizzleYX(MappingContext));
		Back.Modifiers.Add(MakeNegate(MappingContext, false, true));
	}
	MappingContext->MapKey(MoveAction, EKeys::Gamepad_Left2D);

	// Look: mouse up should look up, so negate Y (positive pitch input looks down).
	MappingContext->MapKey(LookAction, EKeys::Mouse2D).Modifiers.Add(MakeNegate(MappingContext, false, true));
	MappingContext->MapKey(LookAction, EKeys::Gamepad_Right2D).Modifiers.Add(MakeNegate(MappingContext, false, true));

	MappingContext->MapKey(JumpAction, EKeys::SpaceBar);
	MappingContext->MapKey(JumpAction, EKeys::Gamepad_FaceButton_Bottom);
	MappingContext->MapKey(SprintAction, EKeys::LeftShift);
	MappingContext->MapKey(SprintAction, EKeys::Gamepad_LeftThumbstick);
	MappingContext->MapKey(CrouchAction, EKeys::LeftControl);
	MappingContext->MapKey(CrouchAction, EKeys::Gamepad_RightThumbstick);
	MappingContext->MapKey(FireAction, EKeys::LeftMouseButton);
	MappingContext->MapKey(FireAction, EKeys::Gamepad_RightTrigger);
	MappingContext->MapKey(ReloadAction, EKeys::R);
	MappingContext->MapKey(ReloadAction, EKeys::Gamepad_FaceButton_Left);
	MappingContext->MapKey(InteractAction, EKeys::E);
	MappingContext->MapKey(InteractAction, EKeys::Gamepad_FaceButton_Right);
	MappingContext->MapKey(SheetAction, EKeys::Tab);
	MappingContext->MapKey(SheetAction, EKeys::Gamepad_Special_Right);
	MappingContext->MapKey(InviteAction, EKeys::T);
	MappingContext->MapKey(AcceptAction, EKeys::Y);
	MappingContext->MapKey(MarkerAction, EKeys::M);

	const FKey AbilityKeys[] = { EKeys::Q, EKeys::F, EKeys::G };
	for (int32 I = 0; I < UE_ARRAY_COUNT(AbilityKeys); ++I)
	{
		UInputAction* Action = NewAction(*FString::Printf(TEXT("IA_Ability%d"), I + 1), false);
		MappingContext->MapKey(Action, AbilityKeys[I]);
		AbilityActions.Add(Action);
	}
	const FKey NumberKeys[] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven };
	for (int32 I = 0; I < UE_ARRAY_COUNT(NumberKeys); ++I)
	{
		UInputAction* Action = NewAction(*FString::Printf(TEXT("IA_Number%d"), I + 1), false);
		MappingContext->MapKey(Action, NumberKeys[I]);
		NumberActions.Add(Action);
	}
}

void ASVPlayerController::BeginPlay()
{
	Super::BeginPlay();

	if (IsLocalPlayerController())
	{
		CreateInputObjects();
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
		{
			Subsystem->AddMappingContext(MappingContext, 0);
		}
		SetInputMode(FInputModeGameOnly());
		bShowMouseCursor = false;
	}
}

void ASVPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	CreateInputObjects();

	UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(InputComponent);
	if (!Input)
	{
		UE_LOG(LogSolarVoidPlayer, Error, TEXT("Input component is not an EnhancedInputComponent; check DefaultInput.ini."));
		return;
	}
	Input->BindAction(MoveAction, ETriggerEvent::Triggered, this, &ASVPlayerController::Move);
	Input->BindAction(LookAction, ETriggerEvent::Triggered, this, &ASVPlayerController::Look);
	Input->BindAction(JumpAction, ETriggerEvent::Started, this, &ASVPlayerController::JumpStarted);
	Input->BindAction(JumpAction, ETriggerEvent::Completed, this, &ASVPlayerController::JumpCompleted);
	Input->BindActionValueLambda(SprintAction, ETriggerEvent::Started, [this](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->SetSprinting(true); } });
	Input->BindActionValueLambda(SprintAction, ETriggerEvent::Completed, [this](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->SetSprinting(false); } });
	Input->BindActionValueLambda(CrouchAction, ETriggerEvent::Started, [this](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->Crouch(); } });
	Input->BindActionValueLambda(CrouchAction, ETriggerEvent::Completed, [this](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->UnCrouch(); } });
	// Held: the client asks no faster than the weapon fires; the server checks the rate again.
	Input->BindActionValueLambda(FireAction, ETriggerEvent::Triggered, [this](const FInputActionValue&) { Fire(); });
	Input->BindActionValueLambda(ReloadAction, ETriggerEvent::Started, [this](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->RequestReload(); } });
	Input->BindActionValueLambda(InteractAction, ETriggerEvent::Started, [this](const FInputActionValue&) { Interact(); });
	Input->BindActionValueLambda(SheetAction, ETriggerEvent::Started, [this](const FInputActionValue&) { bSheetOpen = !bSheetOpen; });
	Input->BindActionValueLambda(InviteAction, ETriggerEvent::Started, [this](const FInputActionValue&) { SVInvite(FString()); });
	Input->BindActionValueLambda(AcceptAction, ETriggerEvent::Started, [this](const FInputActionValue&) { SVAccept(FString()); });
	Input->BindActionValueLambda(MarkerAction, ETriggerEvent::Started, [this](const FInputActionValue&) { SVMarker(); });
	for (int32 I = 0; I < AbilityActions.Num(); ++I)
	{
		Input->BindActionValueLambda(AbilityActions[I], ETriggerEvent::Started, [this, I](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->RequestAbility(I); } });
	}
	for (int32 I = 0; I < NumberActions.Num(); ++I)
	{
		Input->BindActionValueLambda(NumberActions[I], ETriggerEvent::Started, [this, I](const FInputActionValue&) { NumberKey(I + 1); });
	}
}

ASVCharacter* ASVPlayerController::GetSVCharacter() const
{
	return Cast<ASVCharacter>(GetPawn());
}

void ASVPlayerController::Move(const FInputActionValue& Value)
{
	APawn* P = GetPawn();
	const ASVCharacter* C = GetSVCharacter();
	if (P && !(C && C->IsDead()))
	{
		const FVector2D Axis = Value.Get<FVector2D>();
		const FRotator YawOnly(0.0, GetControlRotation().Yaw, 0.0);
		P->AddMovementInput(FRotationMatrix(YawOnly).GetUnitAxis(EAxis::X), static_cast<float>(Axis.Y));
		P->AddMovementInput(FRotationMatrix(YawOnly).GetUnitAxis(EAxis::Y), static_cast<float>(Axis.X));
	}
}

void ASVPlayerController::Look(const FInputActionValue& Value)
{
	const FVector2D Axis = Value.Get<FVector2D>();
	AddYawInput(static_cast<float>(Axis.X));
	AddPitchInput(static_cast<float>(Axis.Y));
}

void ASVPlayerController::JumpStarted(const FInputActionValue& Value)
{
	ASVCharacter* C = GetSVCharacter();
	if (!C || C->IsDead())
	{
		ServerRequestRespawn();
		return;
	}
	C->Jump();
}

void ASVPlayerController::JumpCompleted(const FInputActionValue& Value)
{
	if (ASVCharacter* C = GetSVCharacter())
	{
		C->StopJumping();
	}
}

void ASVPlayerController::Fire()
{
	ASVCharacter* C = GetSVCharacter();
	if (!C || C->IsDead() || C->IsBankOpen() || bSheetOpen || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVItemDef* Item = Data.Items.Find(C->GetEquipped());
	const FSVWeaponDef* Weapon = Item ? Data.Weapons.Find(Item->Weapon) : nullptr;
	if (!Weapon || Weapon->RatePerS <= 0.0)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastFireAt < 1.0 / Weapon->RatePerS)
	{
		return;
	}
	LastFireAt = Now;
	C->RequestAttack();
}

void ASVPlayerController::Interact()
{
	ASVCharacter* C = GetSVCharacter();
	if (!C || C->IsDead())
	{
		ServerRequestRespawn();
		return;
	}
	C->RequestInteract();
}

void ASVPlayerController::UseFirstOfKind(uint8 Kind)
{
	ASVCharacter* C = GetSVCharacter();
	if (!C)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	for (const FSVNetItem& Stack : C->GetInventory())
	{
		const FSVItemDef* Def = Data.Items.Find(Stack.Item);
		if (Def && uint8(Def->Kind) == Kind)
		{
			C->RequestUseItem(Stack.Item);
			return;
		}
	}
}

void ASVPlayerController::NumberKey(int32 Number)
{
	ASVCharacter* C = GetSVCharacter();
	if (!C || C->IsDead() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	if (C->IsBankOpen())
	{
		switch (Number)
		{
		case 1: C->RequestBank(ESVBankOp::Deposit, NAME_None, -1); break;
		case 2: C->RequestBank(ESVBankOp::Withdraw, NAME_None, -1); break;
		case 3: C->RequestBank(ESVBankOp::Deposit, Data.Items.CatalystItem, -1); break;
		case 4: C->RequestBank(ESVBankOp::Withdraw, Data.Items.CatalystItem, -1); break;
		default: break;
		}
		return;
	}
	if (bSheetOpen)
	{
		if (Number <= 3)
		{
			if (!C->GetAbilityChoices().IsEmpty())
			{
				C->RequestChooseAbility(Number - 1);
			}
			else
			{
				C->RequestRankUp(Number - 1);
			}
		}
		return;
	}
	if (Number <= 3)
	{
		// Weapons in weapons.json order.
		if (Data.Weapons.Weapons.IsValidIndex(Number - 1))
		{
			const FName WeaponId = Data.Weapons.Weapons[Number - 1].Id;
			for (const FSVItemDef& Item : Data.Items.Items)
			{
				if (Item.Kind == ESVItemKind::Weapon && Item.Weapon == WeaponId)
				{
					C->RequestEquip(Item.Id);
					break;
				}
			}
		}
		return;
	}
	switch (Number)
	{
	case 4: UseFirstOfKind(uint8(ESVItemKind::Catalyst)); break;
	case 5: UseFirstOfKind(uint8(ESVItemKind::Food)); break;
	case 6: UseFirstOfKind(uint8(ESVItemKind::Drink)); break;
	case 7: C->RequestEquip(NAME_None); break;
	default: break;
	}
}

void ASVPlayerController::ServerRequestRespawn_Implementation()
{
	const ASVCharacter* C = GetSVCharacter();
	if (C && !C->IsDead())
	{
		return;
	}
	if (OnRespawnRequested)
	{
		OnRespawnRequested(*this);
	}
}

void ASVPlayerController::PawnLeavingGame()
{
	// The engine destroys the body before GameMode::Logout runs; a logged-out body may have to stay (GAME_SPEC 3.4).
	if (OnPawnLeavingGame && OnPawnLeavingGame(*this))
	{
		return;
	}
	Super::PawnLeavingGame();
}

void ASVPlayerController::SVLogout()
{
	const double Now = FPlatformTime::Seconds();
	if (Now < LogoutConfirmUntil)
	{
		UE_LOG(LogSolarVoidPlayer, Display, TEXT("SVLogout: logging out."));
		ConsoleCommand(TEXT("disconnect"));
		return;
	}
	LogoutConfirmUntil = Now + LogoutConfirmS;
	ClientMessage(GetLogoutWarning());
}

FString ASVPlayerController::GetLogoutWarning() const
{
	if (FPlatformTime::Seconds() >= LogoutConfirmUntil || !FSVGameData::IsGlobalValid())
	{
		return FString();
	}
	const FSVGameData& Data = FSVGameData::Get();
	const double BodyS = Data.Server.LogoutBodySeconds / FMath::Max(1.0, Data.Server.TimeScale);
	return FString::Printf(TEXT("Logging out leaves your body here, asleep, for %.0f s unless you are in an Anchor. If this zone resets before you return, you die. Type SVLogout again within %.0f s to confirm."),
		BodyS, LogoutConfirmS);
}

void ASVPlayerController::SVAdmin(const FString& Command)
{
	ServerAdmin(Command);
}

void ASVPlayerController::ServerAdmin_Implementation(const FString& Command)
{
#if UE_BUILD_SHIPPING
	ClientAdminReply(TEXT("Admin commands are disabled in shipping builds."));
#else
	// Only Solar Void debug commands; nothing else on the server console.
	if (!Command.StartsWith(TEXT("sv."), ESearchCase::IgnoreCase))
	{
		ClientAdminReply(TEXT("Only sv.* commands are allowed."));
		return;
	}
	FStringOutputDevice Output;
	CurrentAdmin = this;
	GEngine->Exec(GetWorld(), *Command, Output);
	CurrentAdmin = nullptr;
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("Admin command from %s: %s"), *GetNameSafe(PlayerState.Get()), *Command);
	ClientAdminReply(Output.IsEmpty() ? FString(TEXT("ok")) : FString(Output));
#endif
}

void ASVPlayerController::ClientAdminReply_Implementation(const FString& Reply)
{
	UE_LOG(LogSolarVoidPlayer, Display, TEXT("SVAdmin: %s"), *Reply);
	ClientMessage(Reply);
}

void ASVPlayerController::SVInvite(const FString& Name)
{
	if (ASVCharacter* C = GetSVCharacter()) { C->RequestGroup(ESVGroupOp::Invite, Name); }
}

void ASVPlayerController::SVAccept(const FString& Name)
{
	if (ASVCharacter* C = GetSVCharacter()) { C->RequestGroup(ESVGroupOp::Accept, Name); }
}

void ASVPlayerController::SVLeave()
{
	if (ASVCharacter* C = GetSVCharacter()) { C->RequestGroup(ESVGroupOp::Leave, FString()); }
}

void ASVPlayerController::SVKick(const FString& Name)
{
	if (ASVCharacter* C = GetSVCharacter()) { C->RequestGroup(ESVGroupOp::Kick, Name); }
}

void ASVPlayerController::SVMarker()
{
	if (ASVCharacter* C = GetSVCharacter()) { C->RequestMarker(); }
}