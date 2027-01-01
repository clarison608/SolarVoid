// M6.4 crafting check (Scripts/RunCraftTest.ps1, GAME_SPEC 8 and the owner's M6.4 rulings). One client, ordinary requests:
//   1-2  claim a plot in the Anchor and build its Core from a crafted Core item (the item is used up);
//   3    a bow (Workbench recipe) is refused by hand;
//   4    craft a Workbench by hand: it takes its time, then the materials are gone and the item is carried;
//   5    a craft is stopped by walking away, and nothing is lost;
//   6    place the Workbench on the plot (the item is used up); the client now stands at a Workbench;
//   7    craft a bow at it; Crafting skill grows;
//   8    the bow worn out is repaired at the Workbench: unworn again, its uses 10% lower for good;
//   9    an Echo shard hones the bow;
//   10   salvaging the whole Workbench gives the item back;
//   11   with every Echo made to drop a rare item, a Faint killed with the bow drops one, and the client takes it.

#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SVStructureActor.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	const FZoneCoord CraftAnchor(2, 2);

	void CraftAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	const FSVPieceRep* CraftPiece(UWorld* World, FName Piece)
	{
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			if (It->GetCoord() == CraftAnchor)
			{
				for (const FSVPieceRep& P : It->GetPieces())
				{
					if (P.Piece == Piece)
					{
						return &P;
					}
				}
			}
		}
		return nullptr;
	}

	bool CraftOwnsPlot(UWorld* World, const FString& Name)
	{
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			if (It->GetCoord() == CraftAnchor && It->GetPlots().ContainsByPredicate([&](const FSVPlotRep& P) { return P.OwnerName == Name; }))
			{
				return true;
			}
		}
		return false;
	}

	int32 CraftCount(const ASVCharacter& Body, FName Item)
	{
		int32 N = 0;
		for (const FSVNetItem& S : Body.GetInventory())
		{
			N += S.Item == Item ? S.Count : 0;
		}
		return N;
	}

	int32 CraftSlot(const ASVCharacter& Body, FName Item)
	{
		return Body.GetInventory().IndexOfByPredicate([Item](const FSVNetItem& S) { return S.Item == Item; });
	}

	double CraftSkill(const ASVCharacter& Body, FName Skill)
	{
		const int32 I = FSVGameData::Get().Progression.Skills.Index(Skill);
		return Body.GetSkills().IsValidIndex(I) ? Body.GetSkills()[I] : 0.0;
	}

	double CraftNow(const UWorld* World)
	{
		const AGameStateBase* GS = World->GetGameState();
		return GS ? GS->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
	}
}

void USVNetCheckSubsystem::TickCraft(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	auto Fail = [&](const FString& Why)
	{
		Finish(false, FString::Printf(TEXT("craft step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	if (Body->IsDead())
	{
		Fail(TEXT("the client died"));
		return;
	}
	if (Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	const FZoneCoord Here = Grid.WorldToZone(Body->GetActorLocation());
	const double Now = CraftNow(World);
	auto Next = [&](const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: craft step %d done: %s"), Step, *Note);
		Step += 1;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		ArsenalValue = 0.0;
		ArsenalSkill = 0.0;
		Target = nullptr;
		bHadStagesTarget = false;
	};
	// A craft started and then finished: true once, after the job came and went.
	auto CraftDone = [&]() -> bool
	{
		if (Body->GetCraft().Kind != 0)
		{
			ArsenalSkill = 1.0; // seen under way
			return false;
		}
		if (ArsenalSkill == 1.0)
		{
			ArsenalSkill = 2.0; // just ended: the inventory that shows the result may arrive a moment later
			ActionCooldown = 1.0;
			return false;
		}
		return ArsenalSkill == 2.0 && ActionCooldown <= 0.0;
	};
	if (StepSeconds > 60.0)
	{
		Fail(TEXT("took longer than 60 s"));
		return;
	}
	// A job asked for (ArsenalValue set to the request's phase by the steps below) that never started: say why.
	if ((Step == 4 || Step == 7) && ArsenalValue == 1.0 && ArsenalSkill == 0.0 && StepSeconds > 4.0)
	{
		float At = 0.0f;
		Fail(FString::Printf(TEXT("the craft never started: '%s' (carrying %.1f of %.1f kg, %d slots)"), *Body->GetHitText(At), Body->GetVitals().CarriedKg, Body->GetVitals().CarryKg, Body->GetInventory().Num()));
		return;
	}
	const FSVPieceRep* Bench = CraftPiece(World, TEXT("workbench"));

	switch (Step)
	{
	case 0:
		if (Here != CraftAnchor)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; CraftAdmin(PC, TEXT("sv.Admin.Teleport me 2 2")); }
			break;
		}
		if (StepSeconds < 2.0)
		{
			break;
		}
		CraftAdmin(PC, TEXT("sv.Admin.SetAttribute me endurance 100"));
		CraftAdmin(PC, TEXT("sv.Admin.GoToPlot me 0"));
		CraftAdmin(PC, TEXT("sv.Admin.Give me core 1"));
		Next(TEXT("in the Anchor with a Core item"));
		break;

	case 1: // Claim a plot.
		PC->SetControlRotation(FRotator::ZeroRotator);
		if (StepSeconds > 3.0 && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1000.0;
			CraftAdmin(PC, TEXT("sv.Admin.Place me claim_marker 6 once"));
		}
		if (CraftOwnsPlot(World, Body->GetCharacterName()) && CraftPiece(World, TEXT("claim_marker")))
		{
			Next(TEXT("plot claimed"));
		}
		break;

	case 2: // The Core from its crafted item, with an ordinary build request (the ground 3 m east).
		PC->SetControlRotation(FRotator(-30.0, 0.0, 0.0));
		if (!CraftPiece(World, TEXT("core")))
		{
			if (ActionCooldown <= 0.0 && StepSeconds > 1.0) { ActionCooldown = 2.0; Body->RequestBuild(TEXT("core"), 0.0); }
			break;
		}
		if (CraftCount(*Body, TEXT("core")) != 0)
		{
			if (StepSeconds > 6.0) { Fail(TEXT("the Core was built but its item is still carried")); }
			break;
		}
		// The materials only now: with the 15 kg Core item they would pass the 30 kg carry limit.
		CraftAdmin(PC, TEXT("sv.Admin.Give me wood 26"));
		CraftAdmin(PC, TEXT("sv.Admin.Give me steel 6"));
		Next(TEXT("built the Core with the Core item (used up); given 26 wood and 6 steel"));
		break;

	case 3: // A Workbench recipe by hand is refused.
		if (ArsenalValue == 0.0 && StepSeconds > 1.0)
		{
			ArsenalValue = 1.0;
			if (Body->GetStation() != ESVStation::Hand)
			{
				Fail(TEXT("the client stands at a station before building one"));
				return;
			}
			Body->RequestCraft(TEXT("bow"));
		}
		if (StepSeconds > 3.0)
		{
			float At = 0.0f;
			const FString& Notice = Body->GetHitText(At);
			if (Body->GetCraft().Kind != 0 || CraftCount(*Body, TEXT("bow")) != 0 || !Notice.Contains(TEXT("Workbench")))
			{
				Fail(FString::Printf(TEXT("a bow by hand was not refused (job %d, notice '%s')"), Body->GetCraft().Kind, *Notice));
				return;
			}
			Next(FString::Printf(TEXT("a bow by hand refused: '%s'"), *Notice));
		}
		break;

	case 4: // A Workbench by hand.
		if (ArsenalValue == 0.0 && StepSeconds > 1.0)
		{
			ArsenalValue = 1.0;
			ArsenalMark = FVector(CraftCount(*Body, TEXT("wood")), CraftCount(*Body, TEXT("steel")), Now);
			Body->RequestCraft(TEXT("workbench"));
		}
		if (ArsenalValue == 1.0 && CraftDone())
		{
			const double Took = Now - ArsenalMark.Z;
			const int32 Wood = CraftCount(*Body, TEXT("wood"));
			const int32 Steel = CraftCount(*Body, TEXT("steel"));
			if (CraftCount(*Body, TEXT("workbench")) != 1 || Wood != int32(ArsenalMark.X) - 12 || Steel != int32(ArsenalMark.Y) - 2)
			{
				Fail(FString::Printf(TEXT("a Workbench by hand: benches %d, wood %d -> %d, steel %d -> %d"), CraftCount(*Body, TEXT("workbench")), int32(ArsenalMark.X), Wood, int32(ArsenalMark.Y), Steel));
				return;
			}
			if (Took < Data.Recipes.Find(TEXT("workbench"))->TimeS * 0.5)
			{
				Fail(FString::Printf(TEXT("a Workbench took only %.1f s"), Took));
				return;
			}
			Next(FString::Printf(TEXT("crafted a Workbench by hand in %.1f s (12 wood, 2 steel used)"), Took));
		}
		break;

	case 5: // Walking away stops a craft; nothing is lost.
		if (ArsenalValue == 0.0 && StepSeconds > 1.0)
		{
			ArsenalValue = 1.0;
			ArsenalMark = FVector(CraftCount(*Body, TEXT("wood")), 0.0, 0.0);
			Body->RequestCraft(TEXT("arrows"));
		}
		if (ArsenalValue == 1.0 && Body->GetCraft().Kind != 0 && StepSeconds > 2.0)
		{
			ArsenalValue = 2.0;
			ArsenalSkill = StepSeconds;
		}
		if (ArsenalValue == 2.0)
		{
			if (StepSeconds - ArsenalSkill < 1.2)
			{
				Body->AddMovementInput(FVector(0.0, -1.0, 0.0), 1.0f); // north, away from the Core and the marker
				break;
			}
			if (Body->GetCraft().Kind != 0 || CraftCount(*Body, TEXT("arrow")) != 0 || CraftCount(*Body, TEXT("wood")) != int32(ArsenalMark.X))
			{
				Fail(FString::Printf(TEXT("walking did not stop the craft cleanly (job %d, arrows %d, wood %d of %d)"), Body->GetCraft().Kind, CraftCount(*Body, TEXT("arrow")),
					CraftCount(*Body, TEXT("wood")), int32(ArsenalMark.X)));
				return;
			}
			Next(TEXT("walking away stopped a craft of arrows; no wood was lost"));
		}
		else if (StepSeconds > 6.0)
		{
			Fail(TEXT("the arrows craft never started"));
		}
		break;

	case 6: // Place the Workbench on the plot (the ground 3 m west), then the client stands at it.
		PC->SetControlRotation(FRotator(-30.0, 180.0, 0.0));
		if (!Bench)
		{
			if (ActionCooldown <= 0.0 && StepSeconds > 1.0) { ActionCooldown = 2.0; Body->RequestBuild(TEXT("workbench"), 0.0); }
			break;
		}
		if (CraftCount(*Body, TEXT("workbench")) != 0 || Body->GetStation() != ESVStation::Workbench)
		{
			if (StepSeconds > 8.0)
			{
				Fail(FString::Printf(TEXT("after placing the Workbench: %d items left, station %d"), CraftCount(*Body, TEXT("workbench")), int32(Body->GetStation())));
			}
			break;
		}
		Next(TEXT("placed the Workbench (item used up); the client stands at a Workbench"));
		break;

	case 7: // A bow at the Workbench.
		if (ArsenalValue == 0.0 && StepSeconds > 1.0)
		{
			ArsenalValue = 1.0;
			Body->RequestCraft(TEXT("bow"));
		}
		if (ArsenalValue == 1.0 && CraftDone())
		{
			const double Skill = CraftSkill(*Body, TEXT("crafting"));
			if (CraftCount(*Body, TEXT("bow")) != 1 || Skill <= 0.0)
			{
				Fail(FString::Printf(TEXT("a bow at the Workbench: bows %d, Crafting %.2f"), CraftCount(*Body, TEXT("bow")), Skill));
				return;
			}
			Next(FString::Printf(TEXT("crafted a bow at the Workbench; Crafting %.2f"), Skill));
		}
		break;

	case 8: // Repair the worn-out bow.
	{
		const int32 Slot = CraftSlot(*Body, TEXT("bow"));
		if (Slot == INDEX_NONE)
		{
			Fail(TEXT("no bow"));
			return;
		}
		const FSVNetItem& BowItem = Body->GetInventory()[Slot];
		if (ArsenalValue == 0.0 && StepSeconds > 0.5)
		{
			ArsenalValue = 1.0;
			CraftAdmin(PC, TEXT("sv.Admin.SetWear me bow 100000"));
			// A hit stops the 5 s repair (M7.2 regression: an Echo walked up and cancelled it), so clear Echoes nearby first.
			const FVector M = Body->GetActorLocation() / 100.0;
			CraftAdmin(PC, FString::Printf(TEXT("sv.Life.ClearEchoes %.1f %.1f 50"), M.X, M.Y));
		}
		if (ArsenalValue == 1.0 && StepSeconds > 2.0)
		{
			if (BowItem.Wear < BowItem.MaxUses)
			{
				Fail(TEXT("the bow did not wear out"));
				return;
			}
			ArsenalValue = 2.0;
			ArsenalMark = FVector(BowItem.MaxUses, CraftCount(*Body, TEXT("wood")), 0.0);
			Body->RequestRepair(Slot);
		}
		if (ArsenalValue == 2.0 && CraftDone())
		{
			const int32 Expected = FMath::RoundToInt32(Data.MaxUses(FName(TEXT("bow"))) * (1.0 - Data.Recipes.RepairMaxLoss));
			if (BowItem.Wear != 0 || BowItem.Repairs != 1 || BowItem.MaxUses != Expected || CraftCount(*Body, TEXT("wood")) != int32(ArsenalMark.Y) - 3)
			{
				Fail(FString::Printf(TEXT("repair: wear %d, repairs %d, uses %d (expected %d), wood %d -> %d"), BowItem.Wear, BowItem.Repairs, BowItem.MaxUses, Expected,
					int32(ArsenalMark.Y), CraftCount(*Body, TEXT("wood"))));
				return;
			}
			Next(FString::Printf(TEXT("repaired the worn-out bow: unworn, %d of %d uses for good, 3 wood paid"), BowItem.MaxUses, int32(ArsenalMark.X)));
		}
		break;
	}

	case 9: // An Echo shard hones the bow.
	{
		const int32 Slot = CraftSlot(*Body, TEXT("bow"));
		if (ArsenalValue == 0.0 && StepSeconds > 0.5)
		{
			ArsenalValue = 1.0;
			CraftAdmin(PC, TEXT("sv.Admin.Give me echo_shard 1"));
		}
		if (ArsenalValue == 1.0 && StepSeconds > 2.0 && CraftCount(*Body, TEXT("echo_shard")) == 1)
		{
			ArsenalValue = 2.0;
			Body->RequestUpgrade(TEXT("echo_shard"), Slot);
		}
		if (ArsenalValue == 2.0 && CraftDone())
		{
			const int32 Now2 = CraftSlot(*Body, TEXT("bow"));
			if (Now2 == INDEX_NONE || Body->GetInventory()[Now2].Honed != 1 || CraftCount(*Body, TEXT("echo_shard")) != 0)
			{
				Fail(TEXT("the shard did not hone the bow"));
				return;
			}
			Next(TEXT("an Echo shard honed the bow (+10% damage)"));
		}
		break;
	}

	case 10: // Salvage the whole Workbench: the item comes back.
		if (!Bench && CraftCount(*Body, TEXT("workbench")) == 1)
		{
			Next(TEXT("salvaged the Workbench whole: the Workbench item came back"));
			break;
		}
		if (Bench && ActionCooldown <= 0.0 && StepSeconds > 1.0)
		{
			ActionCooldown = 2.0;
			PC->SetControlRotation((FVector(Bench->Location) + FVector(0.0, 0.0, 45.0) - Body->GetPawnViewLocation()).Rotation());
			Body->RequestStructure(ESVStructureOp::Salvage);
		}
		if (StepSeconds > 12.0)
		{
			float At = 0.0f;
			Fail(FString::Printf(TEXT("salvage: bench standing %d, items %d, notice '%s', %.1f m from it"), Bench ? 1 : 0, CraftCount(*Body, TEXT("workbench")), *Body->GetHitText(At),
				Bench ? FVector::Dist(FVector(Bench->Location), Body->GetActorLocation()) / 100.0 : -1.0));
		}
		break;

	case 11: // A rare drop from a Faint killed with the honed bow, taken.
	{
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			CraftAdmin(PC, TEXT("sv.Echo.RareDropChance 1"));
			CraftAdmin(PC, TEXT("sv.Admin.Teleport me 1 2"));
			CraftAdmin(PC, TEXT("sv.Admin.Give me arrow 20"));
			break;
		}
		if (ArsenalValue == 1.0 && StepSeconds > 4.0)
		{
			ArsenalValue = 2.0;
			Body->RequestEquip(TEXT("bow"));
			const FVector F = Body->GetActorForwardVector().GetSafeNormal2D();
			const FVector At = (Body->GetActorLocation() + F * 900.0) / 100.0;
			CraftAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 1"), At.X, At.Y));
			break;
		}
		if (ArsenalValue == 2.0 && StepSeconds > 6.0)
		{
			AActor* Echo = Target.Get();
			float HitAt = 0.0f;
			const FString& Hit = Body->GetHitText(HitAt);
			if (!Echo)
			{
				if (bHadStagesTarget && Hit == TEXT("Kill") && Now - HitAt < 3.0)
				{
					ArsenalValue = 3.0;
					ArsenalSkill = StepSeconds;
					break;
				}
				bHadStagesTarget = false;
				double BestD = 2500.0;
				for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
				{
					const double D = FVector::Dist2D(It->GetActorLocation(), Body->GetActorLocation());
					if (It->GetRecordId() != 0 && It->GetLook().Kind == uint8(ESVLifeKind::Echo) && D < BestD)
					{
						BestD = D;
						Target = *It;
					}
				}
				break;
			}
			bHadStagesTarget = true;
			KillSpot = Echo->GetActorLocation();
			PC->SetControlRotation((Echo->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
			FHitResult Line;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(SVCraftSight), false, Body);
			if (World->LineTraceSingleByChannel(Line, Body->GetPawnViewLocation(), Echo->GetActorLocation(), ECC_Visibility, Params) && Line.GetActor() != Echo)
			{
				Body->AddMovementInput((Echo->GetActorLocation() - Body->GetActorLocation()).GetSafeNormal2D(), 1.0f);
				break;
			}
			if (Body->GetEquipped() != TEXT("bow"))
			{
				if (ActionCooldown <= 0.0) { ActionCooldown = 1.0; Body->RequestEquip(TEXT("bow")); }
				break;
			}
			if (ActionCooldown <= 0.0 && Body->GetVelocity().Size2D() < 15.0)
			{
				ActionCooldown = 1.6;
				Body->RequestAttack();
			}
			break;
		}
		if (ArsenalValue == 3.0)
		{
			const int32 Rare = CraftCount(*Body, TEXT("echo_shard")) + CraftCount(*Body, TEXT("echo_sinew"));
			if (Rare > 0)
			{
				CraftAdmin(PC, TEXT("sv.Echo.RareDropChance -1"));
				Next(FString::Printf(TEXT("a Faint killed with the honed bow dropped a rare item, taken (%d shard, %d sinew)"), CraftCount(*Body, TEXT("echo_shard")), CraftCount(*Body, TEXT("echo_sinew"))));
				break;
			}
			ASVLootContainer* Drop = nullptr;
			double BestD = 800.0;
			for (TActorIterator<ASVLootContainer> It(World); It; ++It)
			{
				const double D = FVector::Dist2D(It->GetActorLocation(), KillSpot);
				if (It->GetObjectKind() == TEXT("catalyst_drop") && D < BestD)
				{
					BestD = D;
					Drop = *It;
				}
			}
			if (Drop)
			{
				const FVector Box = Drop->GetActorLocation() + FVector(0.0, 0.0, 12.0);
				const FVector To = Box - Body->GetActorLocation();
				if (To.Size2D() > 110.0)
				{
					Body->AddMovementInput(To.GetSafeNormal2D(), 0.6f);
				}
				PC->SetControlRotation((Box - Body->GetPawnViewLocation()).Rotation());
				if (To.Size2D() < 180.0 && ActionCooldown <= 0.0)
				{
					ActionCooldown = 1.5;
					Body->ServerInteract(Drop);
				}
			}
			if (StepSeconds - ArsenalSkill > 20.0)
			{
				Fail(Drop ? TEXT("took the drop but found no rare item in it") : TEXT("no drop where the Faint fell"));
			}
		}
		break;
	}

	default:
		bPassed = true;
		Finish(true, TEXT("crafting, stations, repair and upgrades: ") + FString::Join(LoopNotes, TEXT("; ")));
		break;
	}
}
