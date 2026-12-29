#include "SVPlayerController.h"

#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerState.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "Engine/Engine.h"
#include "Misc/StringOutputDevice.h"
#include "SolarVoidPlayerLog.h"

namespace
{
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

void ASVPlayerController::CreateInputObjects()
{
	if (MappingContext)
	{
		return;
	}

	MoveAction = NewObject<UInputAction>(this, TEXT("IA_Move"));
	MoveAction->ValueType = EInputActionValueType::Axis2D;

	LookAction = NewObject<UInputAction>(this, TEXT("IA_Look"));
	LookAction->ValueType = EInputActionValueType::Axis2D;

	JumpAction = NewObject<UInputAction>(this, TEXT("IA_Jump"));
	JumpAction->ValueType = EInputActionValueType::Boolean;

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
}

void ASVPlayerController::Move(const FInputActionValue& Value)
{
	if (APawn* P = GetPawn())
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
	if (ACharacter* C = GetCharacter())
	{
		C->Jump();
	}
}

void ASVPlayerController::JumpCompleted(const FInputActionValue& Value)
{
	if (ACharacter* C = GetCharacter())
	{
		C->StopJumping();
	}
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
	GEngine->Exec(GetWorld(), *Command, Output);
	UE_LOG(LogSolarVoidPlayer, Log, TEXT("Admin command from %s: %s"), *GetNameSafe(PlayerState.Get()), *Command);
	ClientAdminReply(Output.IsEmpty() ? FString(TEXT("ok")) : FString(Output));
#endif
}

void ASVPlayerController::ClientAdminReply_Implementation(const FString& Reply)
{
	UE_LOG(LogSolarVoidPlayer, Display, TEXT("SVAdmin: %s"), *Reply);
	ClientMessage(Reply);
}
