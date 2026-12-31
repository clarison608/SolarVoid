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
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "SVBuildRules.h"
#include "SVCharacter.h"
#include "SVCrafting.h"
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
	BuildAction = NewAction(TEXT("IA_Build"), false);
	SalvageAction = NewAction(TEXT("IA_Salvage"), false);
	RepairAction = NewAction(TEXT("IA_Repair"), false);
	MoveCoreAction = NewAction(TEXT("IA_MoveCore"), false);
	CraftAction = NewAction(TEXT("IA_Craft"), false);
	WheelUpAction = NewAction(TEXT("IA_WheelUp"), false);
	WheelDownAction = NewAction(TEXT("IA_WheelDown"), false);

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
	MappingContext->MapKey(BuildAction, EKeys::B);
	MappingContext->MapKey(SalvageAction, EKeys::X);
	MappingContext->MapKey(RepairAction, EKeys::V);
	MappingContext->MapKey(MoveCoreAction, EKeys::H);
	MappingContext->MapKey(CraftAction, EKeys::C);
	MappingContext->MapKey(WheelUpAction, EKeys::MouseScrollUp);
	MappingContext->MapKey(WheelDownAction, EKeys::MouseScrollDown);

	const FKey AbilityKeys[] = { EKeys::Q, EKeys::F, EKeys::G };
	for (int32 I = 0; I < UE_ARRAY_COUNT(AbilityKeys); ++I)
	{
		UInputAction* Action = NewAction(*FString::Printf(TEXT("IA_Ability%d"), I + 1), false);
		MappingContext->MapKey(Action, AbilityKeys[I]);
		AbilityActions.Add(Action);
	}
	const FKey NumberKeys[] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight };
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
	Input->BindActionValueLambda(ReloadAction, ETriggerEvent::Started, [this](const FInputActionValue&)
	{
		const ASVCharacter* Body = GetSVCharacter();
		if (bBuildMode || (Body && Body->IsMovingCore()))
		{
			BuildYaw = FRotator::NormalizeAxis(BuildYaw + 90.0); // R turns the piece in build mode (or the Core being moved)
		}
		else if (ASVCharacter* C = GetSVCharacter())
		{
			C->RequestReload();
		}
	});
	Input->BindActionValueLambda(BuildAction, ETriggerEvent::Started, [this](const FInputActionValue&) { ToggleBuild(); });
	Input->BindActionValueLambda(SalvageAction, ETriggerEvent::Started, [this](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->RequestStructure(ESVStructureOp::Salvage); } });
	Input->BindActionValueLambda(RepairAction, ETriggerEvent::Started, [this](const FInputActionValue&) { if (ASVCharacter* C = GetSVCharacter()) { C->RequestStructure(ESVStructureOp::Repair); } });
	Input->BindActionValueLambda(MoveCoreAction, ETriggerEvent::Started, [this](const FInputActionValue&) { ToggleCoreMove(); });
	Input->BindActionValueLambda(CraftAction, ETriggerEvent::Started, [this](const FInputActionValue&) { ToggleCraft(); });
	Input->BindActionValueLambda(WheelUpAction, ETriggerEvent::Started, [this](const FInputActionValue&) { CycleBuild(1); });
	Input->BindActionValueLambda(WheelDownAction, ETriggerEvent::Started, [this](const FInputActionValue&) { CycleBuild(-1); });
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

// ---------------------------------------------------------------------------------------------------------------------
// Build mode (M5). The client only shows where the piece would go; the server decides.

FName ASVPlayerController::GetBuildPiece() const
{
	if (!bBuildMode || !FSVGameData::IsGlobalValid())
	{
		return NAME_None;
	}
	const TArray<FSVPieceDef>& Pieces = FSVGameData::Get().Building.Pieces;
	return Pieces.IsValidIndex(BuildIndex) ? Pieces[BuildIndex].Id : NAME_None;
}

FName ASVPlayerController::GetPreviewPiece() const
{
	const ASVCharacter* C = GetSVCharacter();
	if (C && C->IsMovingCore() && FSVGameData::IsGlobalValid())
	{
		const FSVPieceDef* Core = FSVGameData::Get().Building.FirstOfKind(ESVPieceKind::Core);
		return Core ? Core->Id : NAME_None;
	}
	return GetBuildPiece();
}

void ASVPlayerController::ToggleBuild()
{
	bBuildMode = !bBuildMode && FSVGameData::IsGlobalValid() && !FSVGameData::Get().Building.Pieces.IsEmpty();
	bCraftOpen = bCraftOpen && !bBuildMode;
	if (ASVCharacter* C = GetSVCharacter())
	{
		C->CancelCoreMove();
	}
	UpdatePreview();
}

void ASVPlayerController::ToggleCoreMove()
{
	ASVCharacter* C = GetSVCharacter();
	if (!C)
	{
		return;
	}
	if (C->IsMovingCore())
	{
		C->CancelCoreMove(); // nothing was moved; the Core stays where it is
		C->ClientNotice(TEXT("Core move cancelled"));
		return;
	}
	bBuildMode = false;
	C->RequestStructure(ESVStructureOp::MoveCore);
}

void ASVPlayerController::CycleBuild(int32 Step)
{
	if (bCraftOpen)
	{
		const int32 Num = GetCraftEntries().Num();
		CraftIndex = Num > 0 ? (CraftIndex - Step + Num) % Num : 0; // wheel up moves up the list
		return;
	}
	if (!bBuildMode || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const int32 Num = FSVGameData::Get().Building.Pieces.Num();
	BuildIndex = Num > 0 ? (BuildIndex + Step + Num) % Num : 0;
}

void ASVPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	const ASVCharacter* C = GetSVCharacter();
	const bool bMovingCore = C && C->IsMovingCore();
	if (bMovingCore && !bWasMovingCore)
	{
		BuildYaw = C->GetCoreMoveYaw(); // start from the way the Core faces now
	}
	bWasMovingCore = bMovingCore;
	if (IsLocalPlayerController() && (bBuildMode || bMovingCore || (Preview && Preview->GetInstanceCount() > 0)))
	{
		UpdatePreview();
	}
}

void ASVPlayerController::UpdatePreview()
{
	const ASVCharacter* C = GetSVCharacter();
	const FSVGameData* Data = FSVGameData::IsGlobalValid() ? &FSVGameData::Get() : nullptr;
	const FSVPieceDef* Def = Data ? Data->Building.FindPiece(GetPreviewPiece()) : nullptr;
	if (!Def || !C || C->IsDead())
	{
		if (Preview)
		{
			Preview->ClearInstances();
		}
		return;
	}
	if (!Preview)
	{
		const FSVVisualDef* Visual = Data->FindVisual(TEXT("build_preview"));
		Preview = NewObject<UInstancedStaticMeshComponent>(this);
		Preview->SetMobility(EComponentMobility::Movable);
		Preview->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Preview->SetCastShadow(false);
		Preview->SetAbsolute(true, true, true);
		Preview->RegisterComponent();
		const FSVVisualDef* Bad = Data->FindVisual(TEXT("build_preview_bad"));
		if (Visual)
		{
			Preview->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, *Visual->Mesh));
			if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *Visual->Material))
			{
				PreviewOk = UMaterialInstanceDynamic::Create(Base, this);
				PreviewOk->SetVectorParameterValue(TEXT("Color"), Visual->Color);
				PreviewBad = UMaterialInstanceDynamic::Create(Base, this);
				PreviewBad->SetVectorParameterValue(TEXT("Color"), Bad ? Bad->Color : Visual->Color);
			}
		}
	}
	// Green only where the server says it fits (checked a few times a second); red otherwise.
	ASVCharacter* Body = GetSVCharacter();
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastPlacementCheckAt >= 0.2)
	{
		LastPlacementCheckAt = Now;
		Body->RequestPlacementCheck(Def->Id, BuildYaw, Body->IsMovingCore());
	}
	FString Why;
	UMaterialInstanceDynamic* Look = Body->IsPlacementOk(Why) ? PreviewOk : PreviewBad;
	if (Look && Preview->GetMaterial(0) != Look)
	{
		Preview->SetMaterial(0, Look);
	}
	FVector Origin;
	FRotator Rotation;
	GetPlayerViewPoint(Origin, Rotation);
	const FVector To = Origin + Rotation.Vector() * Data->Building.BuildReachM * 100.0;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVBuildPreview), false, C);
	const FVector Where = GetWorld()->LineTraceSingleByChannel(Hit, Origin, To, ECC_Visibility, Params) ? Hit.ImpactPoint : To;
	const FTransform Piece = SolarVoid::BuildRules::Snap(Data->Building, *Def, Where, BuildYaw);
	TArray<FTransform> Shapes;
	for (const FSVPieceShape& Shape : Def->Shapes)
	{
		Shapes.Add(SolarVoid::BuildRules::ShapeTransform(Shape, Piece));
	}
	if (Preview->GetInstanceCount() == Shapes.Num())
	{
		Preview->BatchUpdateInstancesTransforms(0, Shapes, true, true, true);
	}
	else
	{
		Preview->ClearInstances();
		Preview->AddInstances(Shapes, false, true);
	}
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
	if (bCraftOpen)
	{
		const double Now = GetWorld()->GetTimeSeconds();
		if (Now - LastFireAt >= 0.3)
		{
			LastFireAt = Now;
			DoCraftEntry();
		}
		return;
	}
	if (bBuildMode || C->IsMovingCore())
	{
		// One piece per click: held, the button would place a row.
		const double Now = GetWorld()->GetTimeSeconds();
		if (Now - LastFireAt >= 0.3)
		{
			LastFireAt = Now;
			if (C->IsMovingCore())
			{
				C->RequestMoveCore(BuildYaw);
			}
			else
			{
				C->RequestBuild(GetBuildPiece(), BuildYaw);
			}
		}
		return;
	}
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
		// M6.3: each weapon has a key (weapons.json key). The carried weapons on this key, in data order; pressing again
		// moves on from the one in hand.
		TArray<FName> OnKey;
		for (const FSVItemDef& Item : Data.Items.Items)
		{
			const FSVWeaponDef* Weapon = Item.Kind == ESVItemKind::Weapon ? Data.Weapons.Find(Item.Weapon) : nullptr;
			if (Weapon && Weapon->Key == Number && C->GetInventory().ContainsByPredicate([&Item](const FSVNetItem& S) { return S.Item == Item.Id; }))
			{
				OnKey.Add(Item.Id);
			}
		}
		if (!OnKey.IsEmpty())
		{
			const int32 Current = OnKey.IndexOfByKey(C->GetEquipped());
			C->RequestEquip(OnKey[(Current + 1) % OnKey.Num()]);
		}
		return;
	}
	switch (Number)
	{
	case 4: UseFirstOfKind(uint8(ESVItemKind::Catalyst)); break;
	case 5: UseFirstOfKind(uint8(ESVItemKind::Food)); break;
	case 6: UseFirstOfKind(uint8(ESVItemKind::Drink)); break;
	case 7: C->RequestEquip(NAME_None); break;
	case 8: UseFirstOfKind(uint8(ESVItemKind::Explosive)); break;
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

// ---------------------------------------------------------------------------------------------------------------------
// Crafting panel (M6.4). The list is checked here with the same rules the server uses; the server decides.

void ASVPlayerController::ToggleCraft()
{
	bCraftOpen = !bCraftOpen && FSVGameData::IsGlobalValid();
	if (bCraftOpen)
	{
		bBuildMode = false;
		bSheetOpen = false;
		UpdatePreview();
	}
}

TArray<FSVCraftEntry> ASVPlayerController::GetCraftEntries() const
{
	TArray<FSVCraftEntry> Out;
	const ASVCharacter* C = GetSVCharacter();
	if (!C || !FSVGameData::IsGlobalValid())
	{
		return Out;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FSVInventory Inv;
	for (const FSVNetItem& N : C->GetInventory())
	{
		FSVItemStack& S = Inv.Stacks.AddDefaulted_GetRef();
		S.Item = N.Item;
		S.Count = N.Count;
		S.Loaded = N.Loaded;
		S.Wear = N.Wear;
		S.Repairs = N.Repairs;
		S.Reinforced = N.Reinforced;
		S.Honed = N.Honed;
	}
	const ESVStation Station = C->GetStation();
	const double CarryKg = C->GetVitals().CarryKg;
	auto Name = [&Data](FName Item) { const FSVItemDef* D = Data.Items.Find(Item); return D ? D->Name : Item.ToString(); };
	auto CostText = [&](const TArray<FSVItemCost>& Costs)
	{
		TArray<FString> Parts;
		for (const FSVItemCost& Cost : Costs) { Parts.Add(FString::Printf(TEXT("%d %s"), Cost.Count, *Name(Cost.Item))); }
		return FString::Join(Parts, TEXT(", "));
	};
	for (const FSVRecipeDef& R : Data.Recipes.Recipes)
	{
		FSVCraftEntry& E = Out.AddDefaulted_GetRef();
		E.Kind = 1;
		E.Recipe = R.Id;
		E.Label = R.Count > 1 ? FString::Printf(TEXT("%d %s"), R.Count, *Name(R.Output)) : Name(R.Output);
		FString Why;
		E.bReady = SolarVoid::Crafting::CanCraft(Data, Inv, R, Station, Data.Player.Slots, CarryKg, Why);
		E.Detail = E.bReady ? FString::Printf(TEXT("%s (%.0f s)"), *CostText(R.Inputs), R.TimeS) : FString::Printf(TEXT("%s - %s"), *CostText(R.Inputs), *Why);
	}
	for (int32 Slot = 0; Slot < Inv.Stacks.Num(); ++Slot)
	{
		const FSVItemStack& S = Inv.Stacks[Slot];
		if (Data.MaxUses(S.Item) <= 0)
		{
			continue;
		}
		if (S.Wear > 0)
		{
			FSVCraftEntry& E = Out.AddDefaulted_GetRef();
			E.Kind = 2;
			E.Slot = Slot;
			E.Label = FString::Printf(TEXT("Repair %s (%d/%d uses left)"), *Name(S.Item), FMath::Max(0, Data.MaxUses(S) - S.Wear), Data.MaxUses(S));
			FString Why;
			E.bReady = SolarVoid::Crafting::CanRepair(Data, Inv, Slot, Station, Why);
			const TArray<FSVItemCost>* Cost = SolarVoid::Crafting::RepairCost(Data, S.Item);
			E.Detail = FString::Printf(TEXT("%s%s"), Cost ? *CostText(*Cost) : TEXT(""), E.bReady ? *FString::Printf(TEXT("; each repair costs %.0f%% of its uses for good"), Data.Recipes.RepairMaxLoss * 100.0) : *(TEXT(" - ") + Why));
		}
		for (const FSVItemDef& Up : Data.Items.Items)
		{
			if (Up.Kind != ESVItemKind::Upgrade || Inv.Count(Up.Id) <= 0)
			{
				continue;
			}
			FSVCraftEntry& E = Out.AddDefaulted_GetRef();
			E.Kind = 3;
			E.Slot = Slot;
			E.Upgrade = Up.Id;
			const int32 Level = Up.UpgradeEffect == ESVUpgradeEffect::Damage ? S.Honed : S.Reinforced;
			E.Label = FString::Printf(TEXT("%s on %s (%d/%d)"), *Up.Name, *Name(S.Item), Level, Up.UpgradeMax);
			FString Why;
			E.bReady = SolarVoid::Crafting::CanUpgrade(Data, Inv, Up.Id, Slot, Station, Why);
			E.Detail = E.bReady ? FString::Printf(TEXT("+%.0f%% %s"), Up.UpgradeStep * 100.0, Up.UpgradeEffect == ESVUpgradeEffect::Damage ? TEXT("damage") : TEXT("uses")) : Why;
		}
	}
	return Out;
}

void ASVPlayerController::DoCraftEntry()
{
	ASVCharacter* C = GetSVCharacter();
	const TArray<FSVCraftEntry> Entries = GetCraftEntries();
	if (!C || !Entries.IsValidIndex(CraftIndex))
	{
		return;
	}
	const FSVCraftEntry& E = Entries[CraftIndex];
	switch (E.Kind)
	{
	case 1: C->RequestCraft(E.Recipe); break;
	case 2: C->RequestRepair(E.Slot); break;
	case 3: C->RequestUpgrade(E.Upgrade, E.Slot); break;
	default: break;
	}
}
