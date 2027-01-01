#include "SVHUD.h"

#include "SVCueSubsystem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVDrone.h"
#include "SVVehicle.h"
#include "SVGameData.h"
#include "SVHudText.h"
#include "SVSurvivorRules.h"
#include "SVPlayerController.h"
#include "SVPlayerState.h"
#include "SVRegionInfo.h"
#include "SVZoneActor.h"
#include "SVZoneGrid.h"
#include "SVZoneManagerSubsystem.h"

namespace
{
	const FLinearColor Amber(1.0f, 0.85f, 0.6f);
	const FLinearColor Alarm(1.0f, 0.3f, 0.2f);
	constexpr float LineH = 22.0f;
	constexpr double DeathReportShowS = 30.0;
}

FString ASVHUD::ItemName(FName Item) const
{
	const FSVItemDef* Def = FSVGameData::Get().Items.Find(Item);
	return Def ? Def->Name : Item.ToString();
}

void ASVHUD::DrawBar(float X, float Y, float W, const FString& Label, double Value, double Max, const FLinearColor& Colour)
{
	const float H = 18.0f;
	DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.55f), X, Y, W, H);
	const float Fill = Max > 0.0 ? float(FMath::Clamp(Value / Max, 0.0, 1.0)) : 0.0f;
	DrawRect(Colour, X + 1.0f, Y + 1.0f, (W - 2.0f) * Fill, H - 2.0f);
	DrawText(Label, FLinearColor::White, X + 6.0f, Y + 1.0f, GEngine->GetSmallFont());
}

float ASVHUD::DrawPanel(const TArray<FString>& Lines, float X, float Y, const FLinearColor& Colour, bool bCentre)
{
	float MaxW = 0.0f;
	for (const FString& Line : Lines)
	{
		float W = 0.0f;
		float H = 0.0f;
		GetTextSize(Line, W, H, GEngine->GetMediumFont());
		MaxW = FMath::Max(MaxW, W);
	}
	const float Height = Lines.Num() * LineH + 16.0f;
	const float Left = bCentre ? (Canvas->ClipX - MaxW) * 0.5f - 12.0f : X;
	DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.7f), Left, Y, MaxW + 24.0f, Height);
	float LineY = Y + 8.0f;
	for (const FString& Line : Lines)
	{
		DrawText(Line, Colour, Left + 12.0f, LineY, GEngine->GetMediumFont());
		LineY += LineH;
	}
	return Height;
}

void ASVHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas || !GEngine)
	{
		return;
	}

	TArray<FString> Lines;
	TArray<FString> Alerts;
	Lines.Add(FString::Printf(TEXT("SOLAR VOID  |  %s"), *SolarVoid::HudText::NetRole(GetNetMode())));

	const AGameStateBase* GameState = GetWorld()->GetGameState();
	const double ServerNow = GameState ? GameState->GetServerWorldTimeSeconds() : GetWorld()->GetTimeSeconds();
	if (GameState)
	{
		Lines.Add(FString::Printf(TEXT("Players: %d"), GameState->PlayerArray.Num()));
	}
	if (const ASVRegionInfo* Region = ASVRegionInfo::Find(GetWorld()))
	{
		Lines.Add(Region->IsDay() ? TEXT("Day") : TEXT("Night"));
	}

	const ASVPlayerState* PS = PlayerOwner ? PlayerOwner->GetPlayerState<ASVPlayerState>() : nullptr;
	if (PS && !PS->CharacterName.IsEmpty() && !PS->bNoCharacter)
	{
		// Lives are always shown as remaining (GAME_SPEC 6.3).
		Lines.Add(FString::Printf(TEXT("%s  -  %s  -  level %d"), *PS->CharacterName, *SolarVoid::HudText::LivesRemaining(PS->LivesRemaining), PS->Level));
	}

	double Saturation = 1.0;
	const APawn* Pawn = PlayerOwner ? PlayerOwner->GetPawn() : nullptr;
	const ASVCharacter* Body = Cast<ASVCharacter>(Pawn);
	const bool bZoneWorld = USVZoneManagerSubsystem::IsZoneWorld(GetWorld());
	if (Pawn && FSVGameData::IsGlobalValid())
	{
		const FSVGameData& Data = FSVGameData::Get();
		const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
		const FZoneCoord Here = Grid.WorldToZone(Pawn->GetActorLocation());
		const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
		const ASVZoneActor* Zone = (bZoneWorld && Zones) ? Zones->FindZoneActor(Here) : nullptr;
		if (Zone)
		{
			const FSVZonePublicState& State = Zone->GetPublicState();
			Lines.Add(SolarVoid::HudText::ZoneStatus(Here, State.ProfileType, State.State, State.DeadZone));
		}
		else
		{
			Lines.Add(SolarVoid::HudText::Zone(Here));
		}

		// Fade: a countdown inside the zone; the colour drains here and, less, next door (GAME_SPEC 3.3).
		if (Zones && GameState && bZoneWorld)
		{
			double LeftHere = -1.0;
			const double Depth = Zones->FadeDepthAt(Pawn->GetActorLocation(), GameState->GetServerWorldTimeSeconds(), &LeftHere);
			Saturation = 1.0 - Depth * (1.0 - Data.Lighting.FadeMinSaturation);
			if (LeftHere >= 0.0)
			{
				Alerts.Add(SolarVoid::HudText::FadeCountdown(LeftHere));
			}
		}
	}
	if (!FSVGameData::IsGlobalValid())
	{
		Lines.Add(TEXT("GAME DATA INVALID - see log"));
	}
	ApplySaturation(Saturation);
	const USVCueSubsystem* Cues = GetWorld()->GetSubsystem<USVCueSubsystem>();

	float Y = 20.0f;
	for (const FString& Line : Lines)
	{
		DrawText(Line, Amber, 20.0f, Y, GEngine->GetMediumFont());
		Y += LineH;
	}

	// M6.8 sound subtitles (GAME_SPEC 13 accessibility; on by default, sv.Subtitles 0 turns them off), bottom centre.
	if (Cues && USVCueSubsystem::AreSubtitlesOn() && !Cues->GetSubtitles().IsEmpty() && PlayerOwner)
	{
		FVector Eyes;
		FRotator View;
		PlayerOwner->GetPlayerViewPoint(Eyes, View);
		TArray<FString> Said;
		for (const FSVSubtitle& S : Cues->GetSubtitles())
		{
			Said.Add(SolarVoid::HudText::SoundSubtitle(S.Text, Eyes, View.Yaw, S.At));
		}
		DrawPanel(Said, 0.0f, Canvas->ClipY - 60.0f - Said.Num() * LineH, FLinearColor::White, true);
	}

	const ASVPlayerController* PC = Cast<ASVPlayerController>(PlayerOwner);
	if (Body && FSVGameData::IsGlobalValid() && !Body->IsDead())
	{
		DrawCharacter(*Body, PC, ServerNow, Alerts);
	}
	else if (PS)
	{
		// Dead or waiting: the death report and what happens next (GAME_SPEC 6.4, 15).
		TArray<FString> Report;
		if (PS->LastDeath.bValid && ServerNow - PS->LastDeathAt < DeathReportShowS || (Body && Body->IsDead()))
		{
			Report = SolarVoid::HudText::DeathReport(PS->LastDeath);
		}
		if (PS->bNoCharacter)
		{
			Report.Add(TEXT("No living character on this account. An admin can grant one (sv.Admin.GrantCharacter)."));
		}
		else if (PS->RespawnWaitSeconds >= 0.0f)
		{
			Report.Add(SolarVoid::HudText::RespawnWait(PS->RespawnWaitSeconds));
		}
		else if (!Pawn || (Body && Body->IsDead()))
		{
			Report.Add(TEXT("Press Space or E to respawn in a Fresh zone."));
		}
		if (!Report.IsEmpty())
		{
			DrawPanel(Report, 0.0f, Canvas->ClipY * 0.3f, Report.Num() > 0 && PS->LastDeath.bFinal ? Alarm : Amber, true);
		}
		else if (bZoneWorld && !Pawn)
		{
			Alerts.Add(TEXT("Waiting for a safe zone..."));
		}
	}

	if (PC)
	{
		const FString Logout = PC->GetLogoutWarning();
		if (!Logout.IsEmpty())
		{
			DrawPanel({ Logout }, 0.0f, Canvas->ClipY * 0.12f, Alarm, true);
		}
	}

	float AlertY = Canvas->ClipY * 0.2f;
	for (const FString& Alert : Alerts)
	{
		float W = 0.0f;
		float H = 0.0f;
		GetTextSize(Alert, W, H, GEngine->GetLargeFont());
		DrawText(Alert, Alarm, (Canvas->ClipX - W) * 0.5f, AlertY, GEngine->GetLargeFont());
		AlertY += H + 6.0f;
	}

	// Centre dot, so first-person aim is readable.
	DrawRect(FLinearColor::White, Canvas->ClipX * 0.5f - 2.0f, Canvas->ClipY * 0.5f - 2.0f, 4.0f, 4.0f);
}

void ASVHUD::DrawCharacter(const ASVCharacter& Body, const ASVPlayerController* PC, double ServerNow, TArray<FString>& OutAlerts)
{
	const FSVGameData& Data = FSVGameData::Get();
	const FSVNetVitals& V = Body.GetVitals();
	using namespace SolarVoid::HudText;

	// Survival stats, bottom left (GAME_SPEC 6.1).
	const float BarW = 260.0f;
	float Y = Canvas->ClipY - 190.0f;
	DrawBar(20.0f, Y, BarW, Vital(TEXT("Health"), V.Health, V.MaxHealth), V.Health, V.MaxHealth, FLinearColor(0.75f, 0.12f, 0.1f)); Y += 22.0f;
	DrawBar(20.0f, Y, BarW, Vital(TEXT("Stamina"), V.Stamina, V.MaxStamina), V.Stamina, V.MaxStamina, FLinearColor(0.2f, 0.6f, 0.2f)); Y += 22.0f;
	DrawBar(20.0f, Y, BarW, Vital(TEXT("Stability"), V.Stability, Data.Player.Survival.StabilityMax), V.Stability, Data.Player.Survival.StabilityMax, FLinearColor(0.55f, 0.3f, 0.8f)); Y += 22.0f;
	DrawBar(20.0f, Y, BarW, Vital(TEXT("Hunger"), V.Hunger, Data.Player.Survival.HungerMax), V.Hunger, Data.Player.Survival.HungerMax, FLinearColor(0.7f, 0.5f, 0.15f)); Y += 22.0f;
	DrawBar(20.0f, Y, BarW, Vital(TEXT("Thirst"), V.Thirst, Data.Player.Survival.ThirstMax), V.Thirst, Data.Player.Survival.ThirstMax, FLinearColor(0.2f, 0.45f, 0.8f)); Y += 24.0f;

	int32 Catalyst = 0;
	for (const FSVNetItem& Stack : Body.GetInventory())
	{
		Catalyst += Stack.Item == Data.Items.CatalystItem ? Stack.Count : 0;
	}
	DrawText(FString::Printf(TEXT("Catalyst %d   Carry %.1f / %.0f kg"), Catalyst, V.CarriedKg, V.CarryKg), Amber, 20.0f, Y, GEngine->GetMediumFont());
	Y += LineH;
	// Noise indicator (GAME_SPEC 5.4): how far Echoes can hear you right now.
	const double Noise = Body.GetNoiseRadiusM();
	DrawText(Noise > 0.0 ? FString::Printf(TEXT("Noise %.0f m"), Noise) : FString(TEXT("Noise: silent")), Noise > 20.0 ? Alarm : Amber, 20.0f, Y, GEngine->GetMediumFont());

	if (V.MaxHealth > 0.0f && V.Stability < Data.Player.Survival.TremorBelow)
	{
		OutAlerts.Add(V.Stability <= 0.0f ? TEXT("STABILITY GONE - losing Health. Use Catalyst (4).")
			: V.Stability < Data.Player.Survival.HalfHealthBelow ? TEXT("Stability critical: maximum Health halved, hands shaking")
			: TEXT("Low Stability: hands shaking"));
	}

	// Weapon and abilities, bottom right.
	TArray<FString> Right;
	const FName Equipped = Body.GetEquipped();
	if (Equipped.IsNone())
	{
		Right.Add(TEXT("Bare hands  (1 melee, 2 bow/pistol/shotgun, 3 rifles)"));
	}
	else
	{
		const FSVItemDef* Item = Data.Items.Find(Equipped);
		const FSVWeaponDef* Weapon = Item ? Data.Weapons.Find(Item->Weapon) : nullptr;
		FString Line = ItemName(Equipped);
		// M6.3 durability: of several of the same weapon, the first unbroken one is in hand (as on the server).
		const FSVNetItem* InHand = nullptr;
		for (const FSVNetItem& Stack : Body.GetInventory())
		{
			if (Stack.Item == Equipped && (!InHand || (InHand->MaxUses > 0 && InHand->Wear >= InHand->MaxUses)))
			{
				InHand = &Stack;
			}
		}
		if (InHand && InHand->MaxUses > 0)
		{
			const int32 Left = FMath::Max(0, InHand->MaxUses - InHand->Wear);
			Line += Left == 0 ? FString(TEXT("  BROKEN")) : FString::Printf(TEXT("  [%d%%]"), FMath::CeilToInt32(100.0 * Left / InHand->MaxUses));
		}
		if (Weapon && Weapon->Kind == ESVWeaponKind::Bow)
		{
			int32 Arrows = 0;
			for (const FSVNetItem& Stack : Body.GetInventory())
			{
				Arrows += Stack.Item == Weapon->Ammo ? Stack.Count : 0;
			}
			Line += FString::Printf(TEXT("  %d arrows"), Arrows);
		}
		if (Weapon && Weapon->Kind == ESVWeaponKind::Firearm)
		{
			int32 Loaded = 0;
			int32 Spare = 0;
			for (const FSVNetItem& Stack : Body.GetInventory())
			{
				Spare += Stack.Item == Weapon->Ammo ? Stack.Count : 0;
			}
			Loaded = InHand ? InHand->Loaded : 0;
			Line += FString::Printf(TEXT("  %d / %d"), Loaded, Spare);
			if (Body.GetReloadUntil() > ServerNow)
			{
				Line += TEXT("  reloading...");
			}
		}
		Right.Add(Line);
	}
	const TCHAR* AbilityKeys[] = { TEXT("Q"), TEXT("F"), TEXT("G") };
	const TArray<FSVNetAbility>& Abilities = Body.GetAbilities();
	for (int32 I = 0; I < Abilities.Num(); ++I)
	{
		const FSVNetAbility& A = Abilities[I];
		const FSVAbilityDef* Def = Data.Abilities.Find(A.Id);
		FString State = ServerNow < A.ActiveUntil ? FString::Printf(TEXT("active %s"), *Duration(A.ActiveUntil - ServerNow))
			: ServerNow < A.ReadyAt ? Duration(A.ReadyAt - ServerNow) : FString(TEXT("ready"));
		Right.Add(FString::Printf(TEXT("[%s] %s %d  (%s, %.0f Stability)"), I < 3 ? AbilityKeys[I] : TEXT("-"), Def ? *Def->Name : *A.Id.ToString(), A.Rank, *State, Def ? Def->Stability : 0.0));
	}
	if (!Body.GetAbilityChoices().IsEmpty())
	{
		Right.Add(TEXT("New ability slot! Tab to choose"));
	}
	if (Body.IsFarsightActive())
	{
		Right.Add(TEXT("Farsight: your view is away from your body, which cannot move"));
	}
	float RW = 0.0f;
	for (const FString& Line : Right)
	{
		float W = 0.0f;
		float H = 0.0f;
		GetTextSize(Line, W, H, GEngine->GetMediumFont());
		RW = FMath::Max(RW, W);
	}
	DrawPanel(Right, Canvas->ClipX - RW - 44.0f, Canvas->ClipY - Right.Num() * LineH - 36.0f, Amber);

	// Pulse (GAME_SPEC 7.3): every Echo within reach is marked through walls while the ability lasts.
	double PulseUntil = 0.0;
	const TArray<FVector_NetQuantize>& Marks = Body.GetPulseMarks(PulseUntil);
	if (ServerNow < PulseUntil)
	{
		for (const FVector& At : Marks)
		{
			const FVector Screen = Canvas->Project(At + FVector(0.0, 0.0, 100.0));
			if (Screen.Z > 0.0 && Screen.X >= 0.0 && Screen.X <= Canvas->ClipX && Screen.Y >= 0.0 && Screen.Y <= Canvas->ClipY)
			{
				DrawText(TEXT("[ ! ]"), Alarm, float(Screen.X) - 14.0f, float(Screen.Y) - 8.0f, GEngine->GetMediumFont());
			}
		}
		DrawText(FString::Printf(TEXT("Pulse: %d Echo(es) near"), Marks.Num()), Alarm, Canvas->ClipX * 0.5f - 70.0f, 80.0f, GEngine->GetMediumFont());
	}

	// Timesense: the zone's exact time left, only while the ability lasts.
	double ZoneLeft = 0.0;
	FString ZoneName;
	if (Body.GetTimesense(ZoneLeft, ZoneName))
	{
		OutAlerts.Add(ZoneLeft < 0.0 ? ZoneName : FString::Printf(TEXT("%s collapses in %s"), *ZoneName, *Duration(ZoneLeft)));
	}

	// Interaction prompt and hit feedback near the crosshair.
	const FString Focus = Body.GetFocusText();
	if (!Focus.IsEmpty())
	{
		float W = 0.0f;
		float H = 0.0f;
		GetTextSize(Focus, W, H, GEngine->GetMediumFont());
		DrawText(Focus, FLinearColor::White, (Canvas->ClipX - W) * 0.5f, Canvas->ClipY * 0.5f + 24.0f, GEngine->GetMediumFont());
	}
	float HitAt = 0.0f;
	const FString& Hit = Body.GetHitText(HitAt);
	if (!Hit.IsEmpty() && ServerNow - HitAt < 1.5)
	{
		float W = 0.0f;
		float H = 0.0f;
		GetTextSize(Hit, W, H, GEngine->GetMediumFont());
		DrawText(Hit, Hit == TEXT("Kill") || Hit == TEXT("Weak point") ? Alarm : FLinearColor::White, (Canvas->ClipX - W) * 0.5f, Canvas->ClipY * 0.5f - 40.0f, GEngine->GetMediumFont());
	}

	DrawSocial(Body, ServerNow);

	// Build mode (M5): the piece, what it costs, and the keys.
	if (PC && PC->IsBuildMode() && FSVGameData::IsGlobalValid())
	{
		const FSVBuildingData& Building = FSVGameData::Get().Building;
		if (const FSVPieceDef* Def = Building.FindPiece(PC->GetBuildPiece()))
		{
			const TArray<FSVItemCost>& Cost = Def->Kind == ESVPieceKind::ClaimMarker ? Building.ClaimCost : Def->Cost;
			TArray<FString> Parts;
			for (const FSVItemCost& C : Cost)
			{
				Parts.Add(FString::Printf(TEXT("%d %s"), C.Count, *ItemName(C.Item)));
			}
			const FString Line = FString::Printf(TEXT("BUILD  %s  (%s)    wheel: piece   R: turn   click: place   X: salvage   V: repair   H: move Core   B: leave"),
				*Def->Name, Parts.IsEmpty() ? TEXT("free") : *FString::Join(Parts, TEXT(", ")));
			float W = 0.0f;
			float H = 0.0f;
			GetTextSize(Line, W, H, GEngine->GetMediumFont());
			DrawText(Line, Amber, (Canvas->ClipX - W) * 0.5f, Canvas->ClipY * 0.82f, GEngine->GetMediumFont());
		}
	}
	// Moving the Core (owner ruling M5): the outline is green where it fits; the Core stays put until then.
	if (Body.IsMovingCore())
	{
		FString Why;
		const bool bOk = Body.IsPlacementOk(Why);
		const FString Line = bOk ? FString(TEXT("MOVE CORE    click: move it here   R: turn   H: cancel"))
			: FString::Printf(TEXT("MOVE CORE    %s    R: turn   H: cancel (the Core stays where it is)"), Why.IsEmpty() ? TEXT("find a spot on your plot") : *Why);
		float W = 0.0f;
		float H = 0.0f;
		GetTextSize(Line, W, H, GEngine->GetMediumFont());
		DrawText(Line, bOk ? FLinearColor(0.3f, 1.0f, 0.4f) : Amber, (Canvas->ClipX - W) * 0.5f, Canvas->ClipY * 0.82f, GEngine->GetMediumFont());
	}

	// Bank screen (GAME_SPEC 9.4).
	if (Body.IsBankOpen())
	{
		const bool bChest = Body.IsChestOpen();
		TArray<FString> Panel = { bChest ? TEXT("CHEST") : TEXT("BANK"), TEXT("1 deposit everything   2 withdraw everything   3 deposit Catalyst   4 withdraw Catalyst   E close"), TEXT("") };
		Panel.Add(TEXT("Carried:"));
		for (const FSVNetItem& Stack : Body.GetInventory())
		{
			Panel.Add(FString::Printf(TEXT("   %s x%d%s"), *ItemName(Stack.Item), Stack.Count, Stack.MaxUses > 0 ? *FString::Printf(TEXT(" (%d/%d uses left)"), FMath::Max(0, Stack.MaxUses - Stack.Wear), Stack.MaxUses) : TEXT("")));
		}
		Panel.Add(bChest ? TEXT("In the chest:") : TEXT("In the bank:"));
		for (const FSVNetItem& Stack : Body.GetBank())
		{
			Panel.Add(FString::Printf(TEXT("   %s x%d%s"), *ItemName(Stack.Item), Stack.Count, Stack.MaxUses > 0 ? *FString::Printf(TEXT(" (%d/%d uses left)"), FMath::Max(0, Stack.MaxUses - Stack.Wear), Stack.MaxUses) : TEXT("")));
		}
		DrawPanel(Panel, 0.0f, Canvas->ClipY * 0.18f, Amber, true);
		return;
	}

	// Character sheet (Tab): attributes and their progress, level, abilities (GAME_SPEC 7).
	if (PC && PC->IsSheetOpen())
	{
		TArray<FString> Panel;
		const TArray<int32>& Values = Body.GetAttributeValues();
		const TArray<float>& Progress = Body.GetAttributeProgress();
		int32 Sum = 0;
		for (const int32 Value : Values)
		{
			Sum += Value;
		}
		Panel.Add(FString::Printf(TEXT("CHARACTER  -  level %d (attribute total %d / %d)"), Sum / FMath::Max(1, Data.Progression.LevelDivisor), Sum, Data.Progression.LevelDivisor));
		Panel.Add(FString::Printf(TEXT("Alignment %.0f  (%s)   Echo kills raise it; killing citizens, or players you shot first, lowers it"), Body.GetAlignment(), *Body.GetAlignmentTierName()));
		for (int32 I = 0; I < Data.Progression.Attributes.Num() && I < Values.Num(); ++I)
		{
			Panel.Add(FString::Printf(TEXT("   %-12s %3d   progress %.2f"), *Data.Progression.Attributes[I].ToString(), Values[I], Progress.IsValidIndex(I) ? Progress[I] : 0.0f));
		}
		// M6.3 skills (GAME_SPEC 7.4): 0-100, raised through use.
		const TArray<float>& SkillValues = Body.GetSkills();
		FString SkillLine = TEXT("Skills:");
		for (int32 I = 0; I < Data.Progression.Skills.Ids.Num(); ++I)
		{
			SkillLine += FString::Printf(TEXT("  %s %.1f"), *Data.Progression.Skills.Ids[I].ToString(), SkillValues.IsValidIndex(I) ? SkillValues[I] : 0.0f);
			if (I == 3)
			{
				Panel.Add(SkillLine);
				SkillLine = TEXT("       ");
			}
		}
		Panel.Add(SkillLine);
		Panel.Add(TEXT(""));
		const TArray<FName>& Choices = Body.GetAbilityChoices();
		if (!Choices.IsEmpty())
		{
			Panel.Add(TEXT("Choose an ability for your new slot:"));
			for (int32 I = 0; I < Choices.Num(); ++I)
			{
				const FSVAbilityDef* Def = Data.Abilities.Find(Choices[I]);
				Panel.Add(FString::Printf(TEXT("   %d  %s"), I + 1, Def ? *Def->Name : *Choices[I].ToString()));
			}
		}
		else if (!Abilities.IsEmpty())
		{
			Panel.Add(TEXT("1-3: raise an ability's rank with Catalyst"));
			for (int32 I = 0; I < Abilities.Num(); ++I)
			{
				const int32 Cost = SolarVoid::PlayerRules::RankUpCost(Data, Abilities[I].Rank);
				const FSVAbilityDef* Def = Data.Abilities.Find(Abilities[I].Id);
				Panel.Add(FString::Printf(TEXT("   %d  %s rank %d  -  %s"), I + 1, Def ? *Def->Name : *Abilities[I].Id.ToString(), Abilities[I].Rank,
					Cost < 0 ? TEXT("top rank") : *FString::Printf(TEXT("next rank %d Catalyst"), Cost)));
			}
		}
		else
		{
			Panel.Add(FString::Printf(TEXT("First ability slot at level %d"), Data.Progression.AbilitySlotLevels.IsEmpty() ? 0 : Data.Progression.AbilitySlotLevels[0]));
		}
		Panel.Add(TEXT(""));
		Panel.Add(TEXT("Keys: 1 melee, 2 bow/pistol/shotgun, 3 rifles (again to switch), 4 Catalyst, 5 eat, 6 drink, 7 holster, R reload, E use, Shift sprint, Ctrl crouch"));
		Panel.Add(TEXT("Group: T invite the player in front, Y accept, M marker; C crafting; console SVInvite/SVAccept/SVLeave/SVKick <name>"));
		DrawPanel(Panel, 0.0f, Canvas->ClipY * 0.15f, Amber, true);
	}

	// M6.4 crafting: the job under way (always), and the panel (C).
	const FSVNetCraft& Job = Body.GetCraft();
	if (Job.Kind != 0)
	{
		const double Left = FMath::Max(0.0, double(Job.Until) - ServerNow);
		DrawBar((Canvas->ClipX - 360.0f) * 0.5f, Canvas->ClipY * 0.74f, 360.0f, FString::Printf(TEXT("Crafting %s  %.1f s  (moving stops it)"), *Job.What, Left),
			FMath::Max(0.0, double(Job.Seconds) - Left), FMath::Max(0.1, double(Job.Seconds)), FLinearColor(0.9f, 0.7f, 0.3f));
	}
	// M6.5: the vehicle the player sits in, and the drone they fly.
	if (const ASVVehicle* Vehicle = Body.GetVehicle(); Vehicle && Vehicle->GetType())
	{
		const FSVVehicleTypeDef& Type = *Vehicle->GetType();
		const float W = 420.0f;
		const float X = (Canvas->ClipX - W) * 0.5f;
		const float VY = Canvas->ClipY * 0.86f;
		DrawText(FString::Printf(TEXT("%s  %s   %.0f km/h   plates %d/%d%s"), Body.IsDriving() ? TEXT("Driving") : TEXT("Riding in"), *Type.Name, FMath::Abs(Vehicle->GetSpeed()) * 3.6,
			Vehicle->GetPlates(), Type.MaxPlates, Body.IsDriving() ? TEXT("   W/S A/D, Space brake, E out") : TEXT("   E out")), FLinearColor::White, X, VY - 22.0f, GEngine->GetMediumFont());
		DrawBar(X, VY, W, FString::Printf(TEXT("Fuel %.1f / %.0f L"), Vehicle->GetFuel(), Type.TankL), Vehicle->GetFuel(), Type.TankL, FLinearColor(0.9f, 0.75f, 0.2f));
		DrawBar(X, VY + 20.0f, W, FString::Printf(TEXT("%s %.0f / %.0f"), *Type.Name.Left(12), Vehicle->GetHealth(), Type.Health), Vehicle->GetHealth(), Type.Health,
			Vehicle->GetHealth() < Type.Health * 0.3 ? Alarm : FLinearColor(0.4f, 0.8f, 0.4f));
	}
	if (const ASVDrone* Drone = Body.GetDrone(); Drone && FSVGameData::IsGlobalValid())
	{
		const FSVDroneData& D = FSVGameData::Get().Vehicles.Drone;
		const float W = 420.0f;
		const float X = (Canvas->ClipX - W) * 0.5f;
		const float VY = Canvas->ClipY * 0.86f;
		const double Range = Drone->GetRangeM();
		const FSVItemDef* DroneItem = FSVGameData::Get().Items.Find(D.Item);
		const double BatteryMax = DroneItem ? FMath::Max(1, DroneItem->Capacity) : 180.0;
		DrawText(FString::Printf(TEXT("DRONE   %.0f / %.0f m from your body   move keys, Space up, Ctrl down, Z land"), Range, D.RangeM), Range > D.RangeM * 0.85 ? Alarm : FLinearColor::White,
			X, VY - 22.0f, GEngine->GetMediumFont());
		DrawBar(X, VY, W, FString::Printf(TEXT("Battery %d:%02d"), int32(Drone->GetBattery()) / 60, int32(Drone->GetBattery()) % 60), Drone->GetBattery(), BatteryMax, FLinearColor(0.3f, 0.7f, 1.0f));
		DrawBar(X, VY + 20.0f, W, FString::Printf(TEXT("Drone %.0f / %.0f"), Drone->GetHealth(), D.Health), Drone->GetHealth(), D.Health, FLinearColor(0.4f, 0.8f, 0.4f));
		if (Body.GetVitals().Health < LastBodyHealth - 0.01f)
		{
			BodyHurtUntil = GetWorld()->GetTimeSeconds() + 2.0;
		}
		if (GetWorld()->GetTimeSeconds() < BodyHurtUntil)
		{
			const FString Warn = TEXT("YOUR BODY IS BEING HURT - press Z to land");
			float WW = 0.0f, WH = 0.0f;
			GetTextSize(Warn, WW, WH, GEngine->GetLargeFont());
			DrawText(Warn, Alarm, (Canvas->ClipX - WW) * 0.5f, Canvas->ClipY * 0.2f, GEngine->GetLargeFont());
		}
	}
	LastBodyHealth = Body.GetVitals().Health;
	if (Body.IsTalking() && FSVGameData::IsGlobalValid())
	{
		DrawTalk(Body);
	}
	if (PC && PC->IsCraftOpen() && FSVGameData::IsGlobalValid())
	{
		const TArray<FSVCraftEntry> Entries = PC->GetCraftEntries();
		const int32 Selected = Entries.IsEmpty() ? 0 : FMath::Clamp(PC->GetCraftIndex(), 0, Entries.Num() - 1);
		const ESVStation Station = Body.GetStation();
		TArray<FString> Lines;
		TArray<FLinearColor> Colours;
		Lines.Add(FString::Printf(TEXT("CRAFTING  -  at %s    wheel: choose   click: make   C: close"),
			Station == ESVStation::Workshop ? TEXT("a Workshop") : Station == ESVStation::Workbench ? TEXT("a Workbench") : TEXT("hand (no station in reach on your plot)")));
		Colours.Add(Amber);
		// A window of the list around the selection, so long lists fit.
		const int32 Window = 18;
		const int32 First = FMath::Clamp(Selected - Window / 2, 0, FMath::Max(0, Entries.Num() - Window));
		for (int32 I = First; I < FMath::Min(Entries.Num(), First + Window); ++I)
		{
			const FSVCraftEntry& E = Entries[I];
			Lines.Add(FString::Printf(TEXT("%s %s  -  %s"), I == Selected ? TEXT(">") : TEXT(" "), *E.Label, *E.Detail));
			Colours.Add(E.bReady ? FLinearColor(0.4f, 1.0f, 0.5f) : FLinearColor(0.6f, 0.6f, 0.6f));
		}
		float MaxW = 0.0f;
		for (const FString& Line : Lines)
		{
			float W = 0.0f;
			float H = 0.0f;
			GetTextSize(Line, W, H, GEngine->GetMediumFont());
			MaxW = FMath::Max(MaxW, W);
		}
		const float Left = (Canvas->ClipX - MaxW) * 0.5f - 12.0f;
		const float Top = Canvas->ClipY * 0.12f;
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.75f), Left, Top, MaxW + 24.0f, Lines.Num() * LineH + 16.0f);
		for (int32 I = 0; I < Lines.Num(); ++I)
		{
			DrawText(Lines[I], Colours[I], Left + 12.0f, Top + 8.0f + I * LineH, GEngine->GetMediumFont());
		}
	}
}

void ASVHUD::DrawTalk(const ASVCharacter& Body)
{
	// M6.6 talk panel: who they are, the trade list (their items, then yours) with the offer, and what the keys do.
	const FSVGameData& Data = FSVGameData::Get();
	const FSVTalkView& V = Body.GetTalkView();
	const TArray<FSVTalkRow> Rows = Body.GetTalkRows();
	const int32 Cursor = Rows.IsEmpty() ? 0 : FMath::Clamp(Body.GetTalkCursor(), 0, Rows.Num() - 1);
	const FLinearColor Grey(0.65f, 0.65f, 0.65f);
	const FLinearColor White(0.95f, 0.95f, 0.95f);
	TArray<FString> Lines;
	TArray<FLinearColor> Colours;
	auto Add = [&](const FString& Line, const FLinearColor& Colour) { Lines.Add(Line); Colours.Add(Colour); };

	static const TCHAR* Modes[] = { TEXT(""), TEXT("guarding your plot"), TEXT("following you") };
	FString Who = V.Relation == 1 ? FString::Printf(TEXT("your recruit, %s"), Modes[FMath::Clamp(int32(V.Mode), 0, 2)])
		: V.Relation == 2 ? FString::Printf(TEXT("with %s"), *V.OwnerName)
		: V.bSurvivor ? FString(TEXT("survivor")) : FString(TEXT("townsperson"));
	Add(FString::Printf(TEXT("%s  -  %s    health %.0f/%.0f"), *V.Name, *Who, V.Health, V.MaxHealth), Amber);
	if (V.Relation == 1)
	{
		Add(FString::Printf(TEXT("Training: health %d, damage %d"), V.HealthPoints, V.DamagePoints), Grey);
	}
	else if (V.Relation == 0)
	{
		Add(V.JoinChance < 0.0f ? FString(TEXT("Will not join anyone")) : FString::Printf(TEXT("Chance they join you: %.0f%%"), V.JoinChance * 100.0f), Grey);
	}

	// The offer, checked the way the server will check it.
	TArray<FSVItemStack> Pack, Given, Taken;
	for (const FSVNetItem& I : V.Pack)
	{
		FSVItemStack S;
		S.Item = I.Item;
		S.Count = I.Count;
		S.Loaded = I.Loaded;
		Pack.Add(S);
	}
	for (const FSVTalkRow& Row : Rows)
	{
		if (Row.Offered > 0)
		{
			FSVItemStack S;
			S.Item = Row.Item;
			S.Count = Row.Offered;
			(Row.bTheirs ? Taken : Given).Add(S);
		}
	}
	const int32 Window = 16;
	const int32 First = FMath::Clamp(Cursor - Window / 2, 0, FMath::Max(0, Rows.Num() - Window));
	bool bHeaderTheirs = false, bHeaderYours = false;
	for (int32 I = First; I < FMath::Min(Rows.Num(), First + Window); ++I)
	{
		const FSVTalkRow& R = Rows[I];
		if (R.bTheirs && !bHeaderTheirs)
		{
			bHeaderTheirs = true;
			Add(TEXT("They carry (click: take one more):"), Amber);
		}
		if (!R.bTheirs && !bHeaderYours)
		{
			bHeaderYours = true;
			Add(TEXT("You carry (click: give one more):"), Amber);
		}
		const FSVItemDef* Def = Data.Items.Find(R.Item);
		const bool bNeed = !R.bTheirs && SolarVoid::Survivors::Needs(Data, Pack, R.Item);
		Add(FString::Printf(TEXT("%s %s x%d   value %d%s%s"), I == Cursor ? TEXT(">") : TEXT(" "), Def ? *Def->Name : *R.Item.ToString(), R.Have, R.Value,
			bNeed ? TEXT("  (they need this)") : TEXT(""), R.Offered > 0 ? *FString::Printf(TEXT("   [%s %d]"), R.bTheirs ? TEXT("take") : TEXT("give"), R.Offered) : TEXT("")),
			R.Value <= 0 ? Grey : R.Offered > 0 ? FLinearColor(0.4f, 1.0f, 0.5f) : White);
	}
	if (Rows.IsEmpty())
	{
		Add(TEXT("Nothing to trade"), Grey);
	}
	if (!Given.IsEmpty() || !Taken.IsEmpty())
	{
		const FSVTradeCheck Check = SolarVoid::Survivors::CheckTrade(Data, Pack, Given, Taken, V.Relation == 1);
		Add(Check.bAccept ? FString::Printf(TEXT("Offer: you give %.0f for %.0f  -  they would accept"), Check.Give, Check.Take)
			: FString::Printf(TEXT("Offer: %s"), *Check.Why), Check.bAccept ? FLinearColor(0.4f, 1.0f, 0.5f) : FLinearColor(1.0f, 0.45f, 0.35f));
	}
	if (!V.Message.IsEmpty())
	{
		Add(V.Message, Amber);
	}
	Add(V.Relation == 1 ? FString::Printf(TEXT("wheel: choose  1: %s  2: offer  3: clear  4: train health  5: train damage  6: dismiss  E: close"), V.Mode == 2 ? TEXT("go to my plot") : TEXT("follow me"))
		: V.Relation == 2 ? FString(TEXT("wheel: choose  2: offer  3: clear  E: close"))
		: FString(TEXT("wheel: choose  1: ask to join  2: offer  3: clear  E: close")), Grey);

	float MaxW = 0.0f;
	for (const FString& Line : Lines)
	{
		float W = 0.0f, H = 0.0f;
		GetTextSize(Line, W, H, GEngine->GetMediumFont());
		MaxW = FMath::Max(MaxW, W);
	}
	const float Left = (Canvas->ClipX - MaxW) * 0.5f - 12.0f;
	const float Top = Canvas->ClipY * 0.12f;
	DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.75f), Left, Top, MaxW + 24.0f, Lines.Num() * LineH + 16.0f);
	for (int32 I = 0; I < Lines.Num(); ++I)
	{
		DrawText(Lines[I], Colours[I], Left + 12.0f, Top + 8.0f + I * LineH, GEngine->GetMediumFont());
	}
}

void ASVHUD::ApplySaturation(double Saturation)
{
	if (!ColourDrain)
	{
		if (Saturation >= 1.0)
		{
			return;
		}
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		ColourDrain = GetWorld()->SpawnActor<APostProcessVolume>(Params);
		ColourDrain->bUnbound = true;
		ColourDrain->Priority = 100.0f;
		ColourDrain->Settings.bOverride_ColorSaturation = true;
	}
	const float S = float(Saturation);
	ColourDrain->Settings.ColorSaturation = FVector4(S, S, S, 1.0f);
	ColourDrain->BlendWeight = Saturation < 1.0 ? 1.0f : 0.0f;
}

void ASVHUD::DrawSocial(const ASVCharacter& Body, double ServerNow)
{
	using namespace SolarVoid::HudText;
	const FSVGameData& Data = FSVGameData::Get();

	// A big message in the middle: PvP turning on must be impossible to miss (GAME_SPEC 10.1).
	float AlertAt = 0.0f;
	bool bUrgent = false;
	const FString& Alert = Body.GetAlert(AlertAt, bUrgent);
	if (!Alert.IsEmpty() && ServerNow - AlertAt < 6.0)
	{
		const float Pulse = bUrgent ? 0.6f + 0.4f * FMath::Abs(FMath::Sin(float(ServerNow) * 6.0f)) : 1.0f;
		DrawPanel({ Alert }, 0.0f, Canvas->ClipY * 0.3f, bUrgent ? FLinearColor(1.0f, 0.15f, 0.1f, Pulse) : Amber, true);
	}

	// PvP flags with time left (GAME_SPEC 13), top right.
	TArray<FString> Flags;
	for (const FSVNetPvpFlag& F : Body.GetPvpFlags())
	{
		Flags.Add(F.bCombat ? FString::Printf(TEXT("PvP ON with %s  (%s)"), *F.Other, *Duration(F.SecondsLeft))
			: F.bOutgoing ? FString::Printf(TEXT("You attacked %s: they may fight back  %s"), *F.Other, *Duration(F.SecondsLeft))
			: FString::Printf(TEXT("%s attacked you: hit back to fight  %s"), *F.Other, *Duration(F.SecondsLeft)));
	}
	if (!Flags.IsEmpty())
	{
		float W = 0.0f;
		for (const FString& Line : Flags)
		{
			float LW = 0.0f;
			float LH = 0.0f;
			GetTextSize(Line, LW, LH, GEngine->GetMediumFont());
			W = FMath::Max(W, LW);
		}
		bool bCombat = false;
		for (const FSVNetPvpFlag& F : Body.GetPvpFlags()) { bCombat |= F.bCombat; }
		DrawPanel(Flags, Canvas->ClipX - W - 44.0f, 20.0f, bCombat ? Alarm : Amber);
	}

	// Group panel and invites, left middle.
	TArray<FString> Group;
	if (!Body.GetGroup().IsEmpty())
	{
		Group.Add(TEXT("GROUP"));
		for (const FSVNetGroupMember& M : Body.GetGroup())
		{
			const double Dist = FVector::Dist(M.Location, Body.GetActorLocation()) / 100.0;
			Group.Add(FString::Printf(TEXT("%s%s  %s"), *M.Name, M.bLeader ? TEXT(" (lead)") : TEXT(""),
				!M.bOnline ? TEXT("offline") : *FString::Printf(TEXT("%.0f%% health, %.0f m"), M.HealthFraction * 100.0f, Dist)));
		}
	}
	for (const FString& From : Body.GetInvites())
	{
		Group.Add(FString::Printf(TEXT("%s invites you: Y to accept"), *From));
	}
	if (!Group.IsEmpty())
	{
		DrawPanel(Group, 20.0f, Canvas->ClipY * 0.35f, Amber);
	}

	// Markers: a tag on screen with owner and distance, seen through walls (GAME_SPEC 10: shared map markers).
	const APlayerController* PC = GetOwningPlayerController();
	for (const FSVNetMarker& M : Body.GetMarkers())
	{
		FVector2D Screen;
		if (PC && PC->ProjectWorldLocationToScreen(M.Location, Screen, true))
		{
			const FString Tag = FString::Printf(TEXT("v %s  %.0f m"), *M.Owner, FVector::Dist(M.Location, Body.GetActorLocation()) / 100.0);
			DrawText(Tag, FLinearColor(0.3f, 0.9f, 1.0f), Screen.X - 6.0f, Screen.Y - 18.0f, GEngine->GetMediumFont());
		}
	}
	(void)Data;
}