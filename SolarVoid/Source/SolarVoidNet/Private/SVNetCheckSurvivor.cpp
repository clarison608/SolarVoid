// M6.6 survivor check (Scripts/RunSurvivorTest.ps1, owner rulings in docs/DECISIONS.md). One client, ordinary requests:
//   0    in the Anchor on a claimed plot, with rations, Catalyst, a pistol and rounds, alignment -500;
//   1-2  a survivor carrying a knife is made in front; E on them opens the talk panel;
//   3-4  the trade list: one ration for the knife is not enough, two are (the knife comes over);
//   5-6  asked to join at -500: refused; asked again: "later";
//   7-8  at alignment 1000 a second survivor (with a knife) joins (E, then ask);
//   9    the recruit is given the pistol and rounds (own recruit: no price);
//   10   Catalyst spent on the recruit's health and damage;
//   11   the client walks away: the recruit follows;
//   12   a Faint is put near the recruit: the recruit shoots it dead;
//   13   sent home: the recruit heads for the plot;
//   14   a third survivor gathers a pile of rations dropped near them;
//   15   the recruit is dismissed.
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerController.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	void SurvivorAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	int32 SurvivorCount(const ASVCharacter& Body, FName Item)
	{
		int32 N = 0;
		for (const FSVNetItem& S : Body.GetInventory())
		{
			N += S.Item == Item ? S.Count : 0;
		}
		return N;
	}

	/** The nearest survivor within MaxCm that nobody recruited, other than Exclude. */
	ASVLifeCharacter* NearestStranger(UWorld* World, const FVector& At, double MaxCm, int64 Exclude)
	{
		ASVLifeCharacter* Best = nullptr;
		double BestD = MaxCm;
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			const FSVLifeLook& Look = It->GetLook();
			const double D = FVector::Dist2D(It->GetActorLocation(), At);
			if (Look.Kind == uint8(ESVLifeKind::Person) && Look.bSurvivor && Look.OwnerName.IsEmpty() && Look.RecordId != Exclude && D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}

	ASVLifeCharacter* ByRecord(UWorld* World, int64 Id)
	{
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			if (It->GetLook().RecordId == Id)
			{
				return *It;
			}
		}
		return nullptr;
	}

	/** Moves the talk panel's cursor to the row of Item (theirs or the player's). False if there is no such row. */
	bool SelectRow(ASVCharacter& Body, bool bTheirs, FName Item)
	{
		const TArray<FSVTalkRow> Rows = Body.GetTalkRows();
		const int32 Index = Rows.IndexOfByPredicate([&](const FSVTalkRow& R) { return R.bTheirs == bTheirs && R.Item == Item; });
		for (int32 Guard = 0; Index != INDEX_NONE && Body.GetTalkCursor() != Index && Guard < 200; ++Guard)
		{
			Body.MoveTalkCursor(-1); // wheel down
		}
		return Index != INDEX_NONE && Body.GetTalkCursor() == Index;
	}

	const FZoneCoord SurvivorAnchor(2, 2);
	TWeakObjectPtr<ASVLifeCharacter> SStranger;
	int64 SStrangerId = 0;
	int64 SRecruitId = 0;
	double SFarthest = 0.0;
	double SHomeStart = 0.0;
	bool SEchoSeen = false;
	double SClearFor = 0.0;
	FVector SPile = FVector::ZeroVector;
	bool SPileSeen = false;
}

void USVNetCheckSubsystem::TickSurvivor(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	ASVPlayerController* SVPC = Cast<ASVPlayerController>(PC);
	auto Fail = [&](const FString& Why)
	{
		if (SVPC) { SVPC->SetTestInput(false); }
		Finish(false, FString::Printf(TEXT("survivor step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	if (Body->IsDead())
	{
		Fail(TEXT("the client died"));
		return;
	}
	if (!SVPC || Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVSurvivorData& S = Data.Survivors;
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	const FSVTalkView& View = Body->GetTalkView();
	auto Next = [&](const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: survivor step %d done: %s"), Step, *Note);
		Step += 1;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		ArsenalValue = 0.0;
		ArsenalSkill = 0.0;
		ArsenalMark = FVector::ZeroVector;
		SVPC->SetTestInput(false);
	};
	auto Ask = [&](ESVTalkOp Op, FName Stat = NAME_None)
	{
		FSVTalkRequest Request;
		Request.Op = Op;
		Request.Stat = Stat;
		Body->RequestTalk(Request);
	};
	// Walks up to a person and presses E while looking at them; true once the panel is open on them.
	auto TalkTo = [&](ASVLifeCharacter* Person) -> bool
	{
		if (!Person)
		{
			return false;
		}
		if (Body->IsTalking() && View.RecordId == Person->GetLook().RecordId)
		{
			SVPC->SetTestInput(false);
			return true;
		}
		const FVector To = Person->GetActorLocation() - Body->GetPawnViewLocation();
		PC->SetControlRotation(To.Rotation());
		if (FVector::Dist2D(Person->GetActorLocation(), Body->GetActorLocation()) > S.TalkReachM * 100.0 - 60.0)
		{
			SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			return false;
		}
		SVPC->SetTestInput(false);
		if (ActionCooldown <= 0.0)
		{
			ActionCooldown = 1.5;
			if (Body->IsTalking())
			{
				Body->CloseTalk();
			}
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: E with focus '%s'"), *Body->GetFocusText());
			Body->RequestInteract();
		}
		return false;
	};
	if (StepSeconds > 75.0)
	{
		Fail(FString::Printf(TEXT("took longer than 75 s (panel %d, message '%s')"), Body->IsTalking() ? 1 : 0, *View.Message));
		return;
	}
	ASVLifeCharacter* Recruit = SRecruitId != 0 ? ByRecord(World, SRecruitId) : nullptr;

	switch (Step)
	{
	case 0: // The Anchor, a plot of our own, things to trade.
		if (Grid.WorldToZone(Body->GetActorLocation()) != SurvivorAnchor && ArsenalValue == 0.0)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; SurvivorAdmin(PC, TEXT("sv.Admin.Teleport me 2 2")); }
			StepSeconds = 0.0;
			break;
		}
		if (StepSeconds < 3.0 || ActionCooldown > 0.0)
		{
			break;
		}
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 3.0;
			SurvivorAdmin(PC, TEXT("sv.Admin.SetAttribute me endurance 100"));
			SurvivorAdmin(PC, TEXT("sv.Admin.GoToPlot me 0"));
			SurvivorAdmin(PC, TEXT("sv.Admin.Give me ration 4"));
			SurvivorAdmin(PC, TEXT("sv.Admin.Give me catalyst 20"));
			SurvivorAdmin(PC, TEXT("sv.Admin.Give me pistol 1"));
			SurvivorAdmin(PC, TEXT("sv.Admin.Give me pistol_ammo 24"));
			SurvivorAdmin(PC, TEXT("sv.Admin.SetAlignment me -500"));
			break;
		}
		if (ArsenalValue == 1.0)
		{
			ArsenalValue = 2.0;
			ActionCooldown = 3.0;
			PC->SetControlRotation(FRotator::ZeroRotator);
			SurvivorAdmin(PC, TEXT("sv.Admin.Place me claim_marker 6 once"));
			break;
		}
		if (SurvivorCount(*Body, TEXT("ration")) == 4 && SurvivorCount(*Body, TEXT("pistol")) == 1 && Body->GetAlignment() < -400.0f)
		{
			// Face away from the marker for what follows.
			PC->SetControlRotation(FRotator(0.0, 180.0, 0.0));
			Next(TEXT("in the Anchor on a plot with rations, Catalyst and a pistol, alignment -500"));
		}
		break;

	case 1: // A survivor carrying a knife, in front.
		if (ArsenalValue == 0.0 && ActionCooldown <= 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 2.0;
			SurvivorAdmin(PC, TEXT("sv.Survivor.Make me 2.5 survivor knife"));
		}
		if (ASVLifeCharacter* Found = NearestStranger(World, Body->GetActorLocation(), 600.0, 0); Found && ArsenalValue == 1.0 && ActionCooldown <= 0.0)
		{
			SStranger = Found;
			SStrangerId = Found->GetLook().RecordId;
			Next(FString::Printf(TEXT("a survivor in front: %s"), *Found->SVTalkName()));
		}
		break;

	case 2: // E on them.
		if (!SStranger.IsValid())
		{
			Fail(TEXT("the survivor is gone"));
			return;
		}
		if (TalkTo(SStranger.Get()))
		{
			if (View.Name != SStranger->SVTalkName() || View.Relation != 0 || View.JoinChance != 0.0f)
			{
				Fail(FString::Printf(TEXT("the panel shows %s, relation %d, join chance %.2f"), *View.Name, View.Relation, View.JoinChance));
				return;
			}
			Next(FString::Printf(TEXT("E: talking to %s (carries %d item(s), join chance 0 at -500)"), *View.Name, View.Pack.Num()));
		}
		break;

	case 3: // One ration for the knife: not enough.
		if (ArsenalValue == 0.0)
		{
			if (!SelectRow(*Body, true, TEXT("knife")))
			{
				Fail(TEXT("no knife row in the trade list"));
				return;
			}
			Body->AddToOffer();
			if (!SelectRow(*Body, false, TEXT("ration")))
			{
				Fail(TEXT("no ration row in the trade list"));
				return;
			}
			Body->AddToOffer();
			ArsenalValue = 1.0;
			Body->SendOffer();
			break;
		}
		if (View.bTraded)
		{
			Fail(TEXT("one ration bought the knife"));
			return;
		}
		if (View.Message.Contains(TEXT("Not enough")))
		{
			Next(FString::Printf(TEXT("1 ration for the knife refused: %s"), *View.Message));
		}
		break;

	case 4: // Two rations: accepted.
		if (ArsenalValue == 0.0)
		{
			SelectRow(*Body, false, TEXT("ration"));
			Body->AddToOffer();
			ArsenalValue = 1.0;
			Body->SendOffer();
			break;
		}
		if (SurvivorCount(*Body, TEXT("knife")) == 1 && SurvivorCount(*Body, TEXT("ration")) == 2)
		{
			Next(FString::Printf(TEXT("2 rations bought the knife: %s"), *View.Message));
		}
		break;

	case 5: // Asked to join at -500: refused.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			Ask(ESVTalkOp::Join);
		}
		if (View.Message.Contains(TEXT("trust")))
		{
			Next(TEXT("asked to join at -500: refused"));
		}
		break;

	case 6: // Asked again at once: later.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			Ask(ESVTalkOp::Join);
		}
		if (View.Message.Contains(TEXT("later")))
		{
			Body->CloseTalk();
			SurvivorAdmin(PC, TEXT("sv.Admin.SetAlignment me 1000"));
			Next(TEXT("asked again: 'later'"));
		}
		break;

	case 7: // A second survivor, at alignment 1000.
		if (Body->GetAlignment() < 900.0f)
		{
			break;
		}
		if (ArsenalValue == 0.0)
		{
			// Turned a quarter away from the first survivor, so E finds the new one.
			ArsenalValue = 1.0;
			ActionCooldown = 2.0;
			PC->SetControlRotation(FRotator(0.0, PC->GetControlRotation().Yaw + 90.0, 0.0));
			break;
		}
		if (ArsenalValue == 1.0 && ActionCooldown <= 0.0)
		{
			ArsenalValue = 2.0;
			ActionCooldown = 2.0;
			SurvivorAdmin(PC, TEXT("sv.Survivor.Make me 2.5 survivor knife"));
			break;
		}
		if (ArsenalValue < 2.0)
		{
			break;
		}
		if (ASVLifeCharacter* Found = NearestStranger(World, Body->GetActorLocation(), 600.0, SStrangerId); Found && ActionCooldown <= 0.0)
		{
			SRecruitId = Found->GetLook().RecordId;
			Next(FString::Printf(TEXT("a second survivor: %s"), *Found->SVTalkName()));
		}
		break;

	case 8: // E, then ask: they join.
		if (!Recruit)
		{
			Fail(TEXT("the second survivor is gone"));
			return;
		}
		if (!TalkTo(Recruit))
		{
			break;
		}
		if (ArsenalValue == 0.0)
		{
			if (View.JoinChance < 0.99f)
			{
				Fail(FString::Printf(TEXT("join chance at 1000 is %.2f"), View.JoinChance));
				return;
			}
			ArsenalValue = 1.0;
			Ask(ESVTalkOp::Join);
		}
		if (View.Relation == 1 && View.Mode == 2)
		{
			Next(FString::Printf(TEXT("%s joined and follows"), *View.Name));
		}
		break;

	case 9: // The recruit gets the pistol and rounds, free.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			FSVTalkRequest Give;
			Give.Op = ESVTalkOp::Trade;
			FSVNetItem Gun;
			Gun.Item = TEXT("pistol");
			Gun.Count = 1;
			FSVNetItem Rounds;
			Rounds.Item = TEXT("pistol_ammo");
			Rounds.Count = 24;
			Give.Give = { Gun, Rounds };
			Body->RequestTalk(Give);
		}
		if (SurvivorCount(*Body, TEXT("pistol")) == 0 && View.Pack.ContainsByPredicate([](const FSVNetItem& I) { return I.Item == TEXT("pistol"); }) && View.bTraded)
		{
			Next(TEXT("the recruit carries the pistol and 24 rounds"));
		}
		break;

	case 10: // Catalyst into health and damage.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			Ask(ESVTalkOp::Train, TEXT("health"));
		}
		if (ArsenalValue == 1.0 && View.HealthPoints == 1)
		{
			ArsenalValue = 2.0;
			Ask(ESVTalkOp::Train, TEXT("damage"));
		}
		if (View.HealthPoints == 1 && View.DamagePoints == 1)
		{
			Next(FString::Printf(TEXT("trained: health %d, damage %d (health %.0f/%.0f), Catalyst left %d"), View.HealthPoints, View.DamagePoints, View.Health, View.MaxHealth,
				SurvivorCount(*Body, Data.Items.CatalystItem)));
		}
		break;

	case 11: // Walk away: the recruit follows.
		if (!Recruit)
		{
			Fail(TEXT("the recruit is gone"));
			return;
		}
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			Body->CloseTalk();
			SFarthest = 0.0;
			PC->SetControlRotation(FRotator(0.0, (Body->GetActorLocation() - Recruit->GetActorLocation()).Rotation().Yaw, 0.0));
		}
		{
			const double D = FVector::Dist2D(Recruit->GetActorLocation(), Body->GetActorLocation()) / 100.0;
			SFarthest = FMath::Max(SFarthest, D);
			if (StepSeconds < 7.0)
			{
				SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
				break;
			}
			SVPC->SetTestInput(false);
			if (SFarthest >= 8.0 && D <= S.FollowDistanceM + 3.0)
			{
				Next(FString::Printf(TEXT("walked off (the recruit fell %.1f m behind) and the recruit caught up to %.1f m"), SFarthest, D));
			}
		}
		break;

	case 12: // A Faint near the recruit: the recruit shoots it.
		if (!Recruit)
		{
			Fail(TEXT("the recruit is gone"));
			return;
		}
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			SEchoSeen = false;
			SClearFor = 0.0;
			const FVector At = Recruit->GetActorLocation() + (Recruit->GetActorLocation() - Body->GetActorLocation()).GetSafeNormal2D() * 900.0;
			ArsenalMark = At;
			SurvivorAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 1"), At.X / 100.0, At.Y / 100.0));
		}
		{
			bool bNear = false;
			for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
			{
				bNear |= It->SVIsEcho() && FVector::Dist2D(It->GetActorLocation(), ArsenalMark) < 2500.0;
			}
			SEchoSeen |= bNear;
			SClearFor = bNear ? 0.0 : SClearFor + DeltaTime;
			if (SEchoSeen && SClearFor > 2.0)
			{
				Next(TEXT("the Faint came and is gone (the recruit shot it)"));
			}
		}
		break;

	case 13: // Sent home to the plot.
		if (!Recruit)
		{
			Fail(TEXT("the recruit is gone"));
			return;
		}
		if (ArsenalValue == 0.0)
		{
			if (!TalkTo(Recruit))
			{
				break;
			}
			ArsenalValue = 1.0;
			Ask(ESVTalkOp::GoHome);
			break;
		}
		if (ArsenalValue == 1.0)
		{
			if (View.Mode == 1 && !View.Home.IsNearlyZero())
			{
				ArsenalValue = 2.0;
				ArsenalMark = View.Home;
				SHomeStart = FVector::Dist2D(Recruit->GetActorLocation(), ArsenalMark) / 100.0;
				Body->CloseTalk();
			}
			break;
		}
		{
			const double D = FVector::Dist2D(Recruit->GetActorLocation(), ArsenalMark) / 100.0;
			if (D <= S.HomeRadiusM * 2.0 + 2.0)
			{
				Next(FString::Printf(TEXT("sent home: %.1f m from the plot when told, %.1f m now"), SHomeStart, D));
			}
		}
		break;

	case 14: // A third survivor gathers rations dropped near them.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ActionCooldown = 1.0;
			SPileSeen = false;
			const FRotator Facing(0.0, Body->GetActorRotation().Yaw, 0.0);
			SPile = Body->GetActorLocation() + Facing.Vector() * 800.0;
			SurvivorAdmin(PC, TEXT("sv.Survivor.Make me 3 survivor none 0"));
			SurvivorAdmin(PC, TEXT("sv.Admin.DropAt me 8 ration 3"));
		}
		if (ActionCooldown > 0.0)
		{
			break;
		}
		{
			bool bPile = false;
			for (TActorIterator<ASVLootContainer> It(World); It; ++It)
			{
				bPile |= It->GetObjectKind() == TEXT("loose_items") && !It->IsEmpty() && FVector::Dist2D(It->GetActorLocation(), SPile) < 400.0;
			}
			SPileSeen |= bPile;
			if (SPileSeen && !bPile)
			{
				Next(TEXT("the rations on the ground were gathered"));
			}
		}
		break;

	case 15: // Dismissed.
		if (!Recruit)
		{
			Fail(TEXT("the recruit is gone"));
			return;
		}
		if (!TalkTo(Recruit))
		{
			break;
		}
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			Ask(ESVTalkOp::Dismiss);
		}
		if (View.Relation == 0)
		{
			Body->CloseTalk();
			Next(TEXT("the recruit was dismissed"));
			Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		}
		break;

	default:
		break;
	}
}
