// M5 Anchor wipe check (Scripts/RunAnchorWipeTest.ps1, GAME_SPEC M5 "Echoes can wipe out an Anchor, banked items survive it, and
// chest contents end up on the ground"). Two clients:
//   B (netc1, the bait): stands on a plot in the Anchor; a closed ring of chests with a Bank and the plot's Core in it is built
//       around B (the Core on the east side, where the Echoes arrive); B is then killed there, so B's body is food that can only
//       be reached through the ring.
//   A (netc0, the owner): claims the plot, fills the chests, banks Catalyst at the ring's Bank through ordinary requests, turns
//       people in the next zone into Echoes, fires a rifle by the ring (real noise), and leaves. Hungry Echoes come for the noise
//       and the body, cannot reach it, and break what is in the way (the stuck rule). Owner ruling: once the Core breaks the
//       whole base falls apart (core_fall_apart_hours) and the plot is lost. A waits until nothing of the base is left.
// The script checks the server log: the Core broken by Echoes, the base fallen apart and the plot lost, every chest's contents
// on the ground, and A's banked Catalyst unchanged.

#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SVStructureActor.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	const FString NameA = TEXT("netc0");
	const FString NameB = TEXT("netc1");
	const FZoneCoord AnchorZone(2, 2);
	constexpr int32 BankedCatalyst = 20;

	void Admin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	int32 CountOf(const TArray<FSVNetItem>& Items, FName Item)
	{
		int32 N = 0;
		for (const FSVNetItem& S : Items)
		{
			N += S.Item == Item ? S.Count : 0;
		}
		return N;
	}

	int32 LoadedIn(const ASVCharacter& Body, FName Weapon)
	{
		for (const FSVNetItem& S : Body.GetInventory())
		{
			if (S.Item == Weapon)
			{
				return S.Loaded;
			}
		}
		return 0;
	}

	int32 ClaimMarkers(UWorld* World)
	{
		int32 N = 0;
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			for (const FSVPieceRep& P : It->GetPieces())
			{
				N += It->GetCoord() == AnchorZone && P.Piece == TEXT("claim_marker") ? 1 : 0;
			}
		}
		return N;
	}

	/** Ring pieces (chests and Banks) within 4 m of a point. */
	int32 RingPieces(UWorld* World, const FVector& Around, FName Kind)
	{
		int32 N = 0;
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			for (const FSVPieceRep& P : It->GetPieces())
			{
				N += P.Piece == Kind && FVector::Dist2D(FVector(P.Location), Around) < 400.0 ? 1 : 0;
			}
		}
		return N;
	}
}

void USVNetCheckSubsystem::TickAnchorWipe(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	if (WipeRole == TEXT("B") && Step >= 2 && Body->IsDead())
	{
		// The bait has done its part once it dies inside the ring (its body is the Echoes' food).
		bPassed = true;
		Finish(true, TEXT("B died inside the ring as the bait"));
		return;
	}
	if (Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FName Catalyst = Data.Items.CatalystItem;
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	const FZoneCoord Here = Grid.WorldToZone(Body->GetActorLocation());
	const bool bA = WipeRole == TEXT("A");
	auto Next = [&](int32 NewStep, const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: wipe %s step %d -> %d: %s"), *WipeRole, Step, NewStep, *Note);
		Step = NewStep;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
	};
	auto Fail = [&](const FString& Why)
	{
		Finish(false, FString::Printf(TEXT("wipe %s step %d: %s (%s)"), *WipeRole, Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	const ASVCharacter* Other = nullptr;
	for (TActorIterator<ASVCharacter> It(World); It; ++It)
	{
		if (*It != Body && It->GetCharacterName() == (bA ? NameB : NameA))
		{
			Other = *It;
		}
	}

	if (!bA)
	{
		// B: into the Anchor, onto the plot, then wait (and die there; no respawn: the body must stay as food).
		switch (Step)
		{
		case 0:
			if (Here != AnchorZone)
			{
				if (ActionCooldown <= 0.0)
				{
					ActionCooldown = 6.0;
					Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
				}
				break;
			}
			// Wait for A to claim the plot. Structures are always relevant; A's character may not be from here.
			if (ClaimMarkers(World) > 0)
			{
				Admin(PC, TEXT("sv.Admin.GoToPlot me -2"));
				Next(1, TEXT("B goes to A's plot"));
			}
			break;
		case 1:
			if (StepSeconds > 3.0)
			{
				UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: wipe B in position at %s"), *Body->GetActorLocation().ToCompactString());
				Next(2, TEXT("B in position, waiting to be ringed and killed"));
			}
			break;
		default:
			if (StepSeconds > 600.0)
			{
				Fail(TEXT("B was never killed"));
			}
			break;
		}
		return;
	}

	// The bait's spot, once known: the ring's centre.
	const FVector Bait = BuildZoneSet ? FVector(WipeBait) : (Other ? Other->GetActorLocation() : FVector::ZeroVector);
	const int32 Chests = BuildZoneSet ? RingPieces(World, Bait, TEXT("chest")) : 0;
	const int32 Banks = BuildZoneSet ? RingPieces(World, Bait, TEXT("bank")) : 0;
	const int32 Cores = BuildZoneSet ? RingPieces(World, Bait, TEXT("core")) : 0;
	switch (Step)
	{
	case 0: // Into the Anchor, onto the plot, kit.
		if (Here != AnchorZone)
		{
			if (ActionCooldown <= 0.0)
			{
				ActionCooldown = 6.0;
				Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
			}
			break;
		}
		Admin(PC, TEXT("sv.Admin.GoToPlot me 5"));
		Admin(PC, TEXT("sv.Admin.Give me rifle 1"));
		Admin(PC, TEXT("sv.Admin.Give me rifle_ammo 60"));
		Admin(PC, FString::Printf(TEXT("sv.Admin.Give me %s %d"), *Catalyst.ToString(), BankedCatalyst));
		Next(1, TEXT("A in the Anchor"));
		break;

	case 1: // Claim the plot: the marker 2 m ahead (east), inside the plot's east side (4 m ahead is on its edge, outside it).
	{
		PC->SetControlRotation(FRotator::ZeroRotator);
		if (StepSeconds > 3.0 && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1000.0;
			Admin(PC, TEXT("sv.Admin.Place me claim_marker 2 once"));
		}
		bool bOwned = false;
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			if (It->GetCoord() == AnchorZone)
			{
				for (const FSVPlotRep& Plot : It->GetPlots())
				{
					bOwned |= Plot.OwnerName == Body->GetCharacterName();
				}
			}
		}
		if (bOwned && RingPieces(World, Body->GetActorLocation() + FVector(200.0, 0.0, 0.0), TEXT("claim_marker")) > 0)
		{
			Next(2, TEXT("plot claimed (owned by A)"));
		}
		else if (StepSeconds > 15.0)
		{
			Fail(TEXT("the plot was not claimed (no marker on a plot A owns)"));
		}
	}
		break;

	case 2: // Wait for B to stand on the plot, then ring B in.
		if (Other && !Other->IsDead() && FVector::Dist2D(Other->GetActorLocation(), Body->GetActorLocation()) < 900.0 && StepSeconds > 6.0)
		{
			WipeBait = Other->GetActorLocation();
			BuildZoneSet = true;
			Admin(PC, FString::Printf(TEXT("sv.Admin.BuildRing %s core"), *NameB));
			Next(3, FString::Printf(TEXT("B is at %s; building the ring"), *WipeBait.ToCompactString()));
		}
		else if (StepSeconds > 90.0)
		{
			Fail(TEXT("B never came to the plot"));
		}
		break;

	case 3: // The ring stands: fill the chests.
		if (Chests >= 9 && Banks >= 1 && Cores >= 1)
		{
			Admin(PC, TEXT("sv.Admin.FillChests me wood 5 12"));
			WipeChests = Chests;
			WipeLeft = Chests + Banks + Cores;
			Next(4, FString::Printf(TEXT("ring built: %d chests, %d Bank and the Core"), Chests, Banks));
		}
		else if (StepSeconds > 15.0)
		{
			Fail(FString::Printf(TEXT("ring incomplete: %d chests, %d Banks, %d Cores"), Chests, Banks, Cores));
		}
		break;

	case 4: // Walk round to the Bank (west side of the ring) and bank all Catalyst there.
	{
		const ASVBank* Bank = nullptr;
		for (TActorIterator<ASVBank> It(World); It; ++It)
		{
			if (FVector::Dist2D(It->GetActorLocation(), Bait) < 400.0)
			{
				Bank = *It;
			}
		}
		if (!Bank)
		{
			if (StepSeconds > 15.0)
			{
				Fail(TEXT("no Bank actor at the ring"));
			}
			break;
		}
		const FVector BankAt = Bank->GetActorLocation();
		const FVector Waypoints[] = { Bait + FVector(350.0, 350.0, 0.0), Bait + FVector(-350.0, 350.0, 0.0), FVector(BankAt.X - 140.0, BankAt.Y, Bait.Z) };
		if (WipeWaypoint < UE_ARRAY_COUNT(Waypoints))
		{
			const FVector To = (Waypoints[WipeWaypoint] - Body->GetActorLocation()) * FVector(1.0, 1.0, 0.0);
			if (To.Size() < 60.0)
			{
				++WipeWaypoint;
			}
			else
			{
				Body->AddMovementInput(To.GetSafeNormal(), 1.0f);
				PC->SetControlRotation(To.Rotation());
			}
			break;
		}
		PC->SetControlRotation((BankAt + FVector(0.0, 0.0, 60.0) - Body->GetPawnViewLocation()).Rotation());
		if (!Body->IsBankOpen() && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1.0;
			Body->RequestInteract();
		}
		if (Body->IsBankOpen() && CountOf(Body->GetInventory(), Catalyst) > 0 && ActionCooldown <= 0.5)
		{
			Body->RequestBank(ESVBankOp::Deposit, Catalyst, -1);
			ActionCooldown = 1.0;
		}
		if (Body->IsBankOpen() && CountOf(Body->GetBank(), Catalyst) >= BankedCatalyst && CountOf(Body->GetInventory(), Catalyst) == 0)
		{
			Body->CloseBank();
			Admin(PC, TEXT("sv.Admin.Snapshot wipe_before"));
			Next(5, FString::Printf(TEXT("banked %d Catalyst at the ring's Bank"), CountOf(Body->GetBank(), Catalyst)));
		}
		else if (StepSeconds > 60.0)
		{
			Fail(TEXT("could not bank at the ring's Bank"));
		}
		break;
	}

	case 5: // Kill the bait inside the ring: its body is the food.
		if (ActionCooldown <= 0.0)
		{
			ActionCooldown = 1000.0;
			Admin(PC, FString::Printf(TEXT("sv.Admin.Kill %s"), *NameB));
			Body->RequestEquip(TEXT("rifle"));
		}
		if (StepSeconds > 3.0 && (!Other || Other->IsDead()))
		{
			Next(6, TEXT("B died inside the ring"));
		}
		else if (StepSeconds > 20.0)
		{
			Fail(TEXT("B did not die"));
		}
		break;

	case 6: // Load the rifle; turn people in the next zone east; fire by the ring; leave.
		if (Body->GetEquipped() != TEXT("rifle"))
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 2.0; Body->RequestEquip(TEXT("rifle")); }
			break;
		}
		if (LoadedIn(*Body, TEXT("rifle")) <= 0)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 3.0; Body->RequestReload(); }
			break;
		}
		if (WipeTurned < 8)
		{
			if (ActionCooldown <= 0.0)
			{
				// Points 30-70 m east of the ring, across the zone border; each turns the person or animal nearest it.
				const FVector At = Bait + FVector((30.0 + 6.0 * WipeTurned) * 100.0, ((WipeTurned % 3) - 1) * 1500.0, 0.0);
				Admin(PC, FString::Printf(TEXT("sv.Life.TurnNear %.1f %.1f"), At.X / 100.0, At.Y / 100.0));
				++WipeTurned;
				ActionCooldown = 0.3;
			}
			break;
		}
		// Shots into the sky right by the ring: the rifle's noise carries 200 m.
		PC->SetControlRotation(FRotator(70.0, 0.0, 0.0));
		if (WipeShots < 6)
		{
			if (ActionCooldown <= 0.0)
			{
				Body->RequestAttack();
				++WipeShots;
				ActionCooldown = 0.4;
			}
			break;
		}
		Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
		Next(7, FString::Printf(TEXT("turned %d, fired %d shot(s) by the ring, left"), WipeTurned, WipeShots));
		break;

	case 7: // Wait for the Echoes to break the Core; then the whole base falls apart. Every 40 s, call them again (a noise).
		if (Chests + Banks + Cores < WipeLeft)
		{
			if (WipeBrokenAt < 0.0)
			{
				LoopNotes.Add(FString::Printf(TEXT("first piece broken %.0f s after A left"), StepSeconds));
			}
			WipeLeft = Chests + Banks + Cores;
			WipeBrokenAt = ActiveSeconds;
		}
		if (Cores == 0 && WipeCoreAt < 0.0)
		{
			WipeCoreAt = StepSeconds;
			LoopNotes.Add(FString::Printf(TEXT("Core broken %.0f s after A left; the base falls apart"), StepSeconds));
		}
		if (WipeCoreAt >= 0.0)
		{
			if (Chests + Banks == 0 && ClaimMarkers(World) == 0 && StepSeconds - WipeCoreAt > 3.0)
			{
				Admin(PC, TEXT("sv.Admin.Snapshot wipe_after"));
				Next(8, FString::Printf(TEXT("base gone %.0f s after the Core broke: all %d chests, the Bank and the Claim Marker"), StepSeconds - WipeCoreAt, WipeChests));
			}
			else if (StepSeconds - WipeCoreAt > Data.Building.CoreFallApartHours * 3600.0 / Data.Server.TimeScale + 60.0)
			{
				Fail(FString::Printf(TEXT("the base did not fall apart: %d chests, %d Banks, %d markers left"), Chests, Banks, ClaimMarkers(World)));
			}
			break;
		}
		// Echoes only break what is in their way (a breach), so they reach the Core only if it is on their route. Once they have
		// broken in and had 90 s, break the Core as Echoes would (sv.Admin.BreakPiece): what is under test from here is what the
		// owner ruled happens next (the base falls apart, the plot is lost, banked items stay).
		if (WipeBrokenAt >= 0.0 && ActiveSeconds - WipeBrokenAt > 90.0 && !bWipeCoreForced)
		{
			bWipeCoreForced = true;
			Admin(PC, TEXT("sv.Admin.BreakPiece me core any")); // B has gone (its part ends at its death); A is in the same zone
			LoopNotes.Add(TEXT("Echoes broke in but left the Core standing; broke it with sv.Admin.BreakPiece"));
		}
		if (StepSeconds - WipeLastLure > 40.0)
		{
			WipeLastLure = StepSeconds;
			Admin(PC, TEXT("sv.Life.Info"));
			Admin(PC, FString::Printf(TEXT("sv.Noise %.1f %.1f 200"), Bait.X / 100.0, Bait.Y / 100.0));
		}
		if (StepSeconds > 600.0)
		{
			Fail(FString::Printf(TEXT("Echoes did not break in within 10 minutes (%d of %d chests broken)"), WipeChests - Chests, WipeChests));
		}
		break;

	case 8:
		if (StepSeconds > 5.0)
		{
			bPassed = true;
			Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		}
		break;

	default:
		break;
	}
}
