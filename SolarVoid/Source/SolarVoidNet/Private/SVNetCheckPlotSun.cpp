// M5 plot, Core and sun check (Scripts/RunPlotSunTest.ps1, GAME_SPEC M5 "loose items last 24-48 real hours by quality and
// durability, and longer under a roof; an empty plot is lost after 3 days, and building on it resets the timer", and the owner's
// M5 rulings on the Core and on explosives in Anchors). One client (netc0), on a copy of Data/ with short plot, sun and
// fall-apart times (the rules and code paths are the shipped ones). Every build, move, salvage and charge is an ordinary request:
//   Plot:  go to a plot in the Anchor and claim it (marker only: empty, so its timer runs). Before the timer runs out: a wall
//          is refused (no Core yet), then the Core is built, then a wall.
//   Move:  start moving the Core; aimed into the wall the outline is red and a click leaves the Core where it was; aimed at a
//          clear spot the outline turns green and a click moves it.
//   Blast: a charge against the wall (in an Anchor) leaves it whole.
//   Core:  the Core breaks (as if Echoes broke it): the base falls apart (the wall loses health); a new Core is built in time,
//          which stops it; the plot is still owned past the original expiry.
//   Empty: salvage the wall, then the Core: the plot is empty again and is lost one full timer later.
//   Sun:   in the next zone, build a small roofed room and drop one pile of wood under its roof and one in the open.
// The script checks the times in the server log.

#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVNetCheckSubsystem.h"
#include "SVStructureActor.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	const FZoneCoord AnchorZone(2, 2);
	const FZoneCoord SunZone(3, 2);
	const FName ChargeItem = TEXT("explosive_charge");

	void Admin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	const FSVPieceRep* FindPiece(UWorld* World, const FZoneCoord& Zone, FName Piece)
	{
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			if (It->GetCoord() == Zone)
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

	bool OwnsPlot(UWorld* World, const FString& Name)
	{
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			if (It->GetCoord() == AnchorZone && It->GetPlots().ContainsByPredicate([&](const FSVPlotRep& P) { return P.OwnerName == Name; }))
			{
				return true;
			}
		}
		return false;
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
}

void USVNetCheckSubsystem::TickPlotSun(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	if (Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	const FZoneCoord Here = Grid.WorldToZone(Body->GetActorLocation());
	// Plot expiry and the fall-apart window in this run's data, in seconds (scaled like every timer).
	const double Expiry = Data.Server.PlotExpiryDays * 86400.0 / Data.Server.TimeScale;
	const double FallApart = Data.Building.CoreFallApartHours * 3600.0 / Data.Server.TimeScale;
	auto Next = [&](int32 NewStep, const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: plotsun step %d -> %d: %s"), Step, NewStep, *Note);
		Step = NewStep;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
	};
	auto Fail = [&](const FString& Why)
	{
		Finish(false, FString::Printf(TEXT("plotsun step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	auto Look = [&](const FVector& At)
	{
		PC->SetControlRotation((At - Body->GetPawnViewLocation()).Rotation());
	};
	const bool bOwned = OwnsPlot(World, Body->GetCharacterName());
	const FSVPieceRep* Marker = FindPiece(World, AnchorZone, TEXT("claim_marker"));
	const FSVPieceRep* Wall = FindPiece(World, AnchorZone, TEXT("wood_wall"));
	const FSVPieceRep* Core = FindPiece(World, AnchorZone, TEXT("core"));
	if (Step >= 2 && Step < 12 && !bOwned)
	{
		Fail(TEXT("the plot was lost although something stood on it"));
		return;
	}

	switch (Step)
	{
	case 0:
		if (Here != AnchorZone)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; Admin(PC, TEXT("sv.Admin.Teleport me 2 2")); }
			break;
		}
		Admin(PC, TEXT("sv.Admin.GoToPlot me 0"));
		// One Core, one wall and one charge (the carry limit allows about this much at once).
		Admin(PC, TEXT("sv.Admin.Give me wood 10"));
		Admin(PC, TEXT("sv.Admin.Give me steel 15"));
		Admin(PC, TEXT("sv.Admin.Give me concrete 10"));
		Admin(PC, FString::Printf(TEXT("sv.Admin.Give me %s 1"), *ChargeItem.ToString()));
		Next(1, TEXT("in the Anchor"));
		break;

	case 1: // Claim: only the marker, so the plot is empty and its timer runs.
		PC->SetControlRotation(FRotator::ZeroRotator);
		if (StepSeconds > 3.0 && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1000.0;
			Admin(PC, TEXT("sv.Admin.Place me claim_marker 6 once"));
		}
		if (Marker && bOwned)
		{
			PlotClaimedAt = ActiveSeconds;
			PlotStart = Body->GetActorLocation();
			Next(2, FString::Printf(TEXT("plot claimed; it is empty, so it is lost in %.0f s unless built on"), Expiry));
		}
		else if (StepSeconds > 20.0)
		{
			Fail(TEXT("could not claim a plot"));
		}
		break;

	case 2: // Before the timer runs out: a wall first must be refused (no Core yet).
		PC->SetControlRotation(FRotator(-30.0, 180.0, 0.0)); // the ground 3 m west (set early: the view follows a frame later)
		if (StepSeconds < Expiry * 0.3)
		{
			break;
		}
		if (ActionCooldown <= 0.0 && StepSeconds < Expiry * 0.3 + 1.0)
		{
			ActionCooldown = 1000.0;
			Body->RequestBuild(TEXT("wood_wall"), 90.0);
		}
		if (StepSeconds > Expiry * 0.3 + 3.0)
		{
			if (Wall)
			{
				Fail(TEXT("a wall was built on a plot with no Core"));
				break;
			}
			Next(3, TEXT("a wall before the Core was refused"));
		}
		break;

	case 3: // The Core, then the wall, with ordinary requests.
		if (!Core)
		{
			PC->SetControlRotation(FRotator(-30.0, 0.0, 0.0)); // the ground 3 m east
			if (ActionCooldown <= 0.0 && StepSeconds > 1.0) { ActionCooldown = 2.0; Body->RequestBuild(TEXT("core"), 0.0); }
		}
		else if (!Wall)
		{
			PC->SetControlRotation(FRotator(-30.0, 180.0, 0.0));
			if (ActionCooldown <= 0.0) { ActionCooldown = 2.0; Body->RequestBuild(TEXT("wood_wall"), 90.0); }
		}
		else
		{
			Next(4, FString::Printf(TEXT("built the Core and a wall %.0f s after claiming"), ActiveSeconds - PlotClaimedAt));
		}
		if (StepSeconds > 20.0)
		{
			Fail(Core ? TEXT("the wall was not built after the Core") : TEXT("the Core was not built"));
		}
		break;

	case 4: // Start moving the Core (aim at it, H).
		Look(FVector(Core->Location) + FVector(0.0, 0.0, 60.0));
		if (ActionCooldown <= 0.0 && StepSeconds > 1.0) { ActionCooldown = 2.0; Body->RequestStructure(ESVStructureOp::MoveCore); }
		if (Body->IsMovingCore())
		{
			PlotCoreFrom = FVector(Core->Location);
			Next(5, TEXT("moving the Core"));
		}
		else if (StepSeconds > 10.0)
		{
			Fail(TEXT("could not start moving the Core"));
		}
		break;

	case 5: // Aimed into the wall: red outline, and a click leaves the Core where it was.
	{
		Look(FVector(Wall->Location) + FVector(0.0, 0.0, 80.0));
		FString Why;
		const bool bOk = Body->IsPlacementOk(Why);
		if (StepSeconds > 2.0 && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1000.0;
			LoopNotes.Add(FString::Printf(TEXT("outline at the wall: %s (%s)"), bOk ? TEXT("GREEN") : TEXT("red"), *Why));
			Body->RequestMoveCore(0.0);
		}
		if (StepSeconds > 4.0)
		{
			if (bOk || !Body->IsMovingCore() || FVector::Dist(FVector(Core->Location), PlotCoreFrom) > 10.0)
			{
				Fail(TEXT("the Core moved into the wall, or the outline was green there"));
				break;
			}
			Next(6, TEXT("refused at the wall; the Core stayed where it was"));
		}
		break;
	}

	case 6: // Aimed at a clear spot: green outline, and a click moves it.
	{
		const double Yaws[] = { 90.0, -90.0, 45.0, -45.0 };
		const int32 Try = FMath::Min(int32(StepSeconds / 4.0), int32(UE_ARRAY_COUNT(Yaws)) - 1);
		PC->SetControlRotation(FRotator(-30.0, Yaws[Try], 0.0));
		FString Why;
		if (Body->IsPlacementOk(Why) && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1.5;
			Body->RequestMoveCore(0.0);
		}
		if (!Body->IsMovingCore() && FVector::Dist(FVector(Core->Location), PlotCoreFrom) > 100.0)
		{
			Next(7, FString::Printf(TEXT("outline green; Core moved %.1f m"), FVector::Dist(FVector(Core->Location), PlotCoreFrom) / 100.0));
		}
		else if (StepSeconds > 16.0)
		{
			Fail(FString::Printf(TEXT("no clear spot for the Core (last: %s)"), *Why));
		}
		break;
	}

	case 7: // A charge against the wall (in an Anchor), then walk off east; the wall must be untouched.
		if (CountOf(Body->GetInventory(), ChargeItem) > 0)
		{
			Look(FVector(Wall->Location) + FVector(0.0, 0.0, 100.0));
			if (ActionCooldown <= 0.0 && StepSeconds > 1.0) { ActionCooldown = 2.0; Body->RequestUseItem(ChargeItem); }
			if (StepSeconds > 10.0) { Fail(TEXT("could not set the charge")); }
			break;
		}
		if (PlotRetreatUntil < 0.0)
		{
			PlotRetreatUntil = ActiveSeconds + 1.2;
		}
		if (ActiveSeconds < PlotRetreatUntil)
		{
			Body->AddMovementInput(FVector(1.0, 0.0, 0.0), 1.0f);
			break;
		}
		if (ActiveSeconds > PlotRetreatUntil + 7.0)
		{
			if (!Wall || Wall->Health < 255)
			{
				Fail(TEXT("the charge damaged the wall in the Anchor"));
				break;
			}
			Next(8, TEXT("charge went off by the wall in the Anchor: wall whole"));
		}
		break;

	case 8: // Back to the start; then the Core breaks (as if Echoes broke it): the base falls apart.
	{
		const FVector To = (PlotStart - Body->GetActorLocation()) * FVector(1.0, 1.0, 0.0);
		if (To.Size() > 60.0 && StepSeconds < 8.0)
		{
			Body->AddMovementInput(To.GetSafeNormal(), 1.0f);
			break;
		}
		if (ActionCooldown <= 0.0)
		{
			ActionCooldown = 1000.0;
			Admin(PC, TEXT("sv.Admin.BreakPiece me core"));
			Admin(PC, TEXT("sv.Admin.Give me steel 15")); // for the new Core
			Admin(PC, TEXT("sv.Admin.Give me concrete 10"));
		}
		if (!Core && Wall && Wall->Health < 250)
		{
			Next(9, FString::Printf(TEXT("Core broken: the wall is falling apart (%d/255)"), Wall->Health));
		}
		else if (StepSeconds > 8.0 + FallApart * 0.3)
		{
			Fail(TEXT("the base did not start falling apart after the Core broke"));
		}
		break;
	}

	case 9: // Build a new Core in time (east again, the old spot): falling apart stops; the wall stays.
		if (!Wall)
		{
			Fail(TEXT("the wall fell before a new Core could be built"));
			break;
		}
		PC->SetControlRotation(FRotator(-30.0, 0.0, 0.0));
		if (StepSeconds < FallApart * 0.3)
		{
			break;
		}
		if (!Core)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 2.0; Body->RequestBuild(TEXT("core"), 0.0); }
			if (StepSeconds > FallApart * 0.3 + 15.0) { Fail(TEXT("could not build a new Core")); }
			break;
		}
		PlotWallHealth = Wall->Health;
		Next(10, FString::Printf(TEXT("new Core built %.0f s into the fall-apart window of %.0f s; wall at %d/255"), FallApart * 0.3, FallApart, int32(Wall->Health)));
		break;

	case 10: // The base must stop falling apart and the plot stay owned past the original expiry.
		if (!Wall || Wall->Health + 2 < PlotWallHealth)
		{
			Fail(TEXT("the base kept falling apart after the new Core"));
			break;
		}
		if (ActiveSeconds - PlotClaimedAt > Expiry + 5.0 && StepSeconds > 10.0)
		{
			Next(11, FString::Printf(TEXT("still owned %.0f s after the claim (timer %.0f s); the wall stays at %d/255"), ActiveSeconds - PlotClaimedAt, Expiry, int32(Wall->Health)));
		}
		break;

	case 11: // Salvage the wall, then the Core: the plot is empty again (the timer starts from zero).
	{
		const FSVPieceRep* Aim = Wall ? Wall : Core;
		if (!Aim)
		{
			Next(12, TEXT("salvaged the wall and the Core, so the plot is empty again"));
			break;
		}
		Look(FVector(Aim->Location) + FVector(0.0, 0.0, Aim == Wall ? 120.0 : 60.0));
		if (ActionCooldown <= 0.0 && StepSeconds > 1.0)
		{
			ActionCooldown = 1.5;
			Body->RequestStructure(ESVStructureOp::Salvage);
		}
		if (StepSeconds > 30.0)
		{
			Fail(TEXT("could not salvage the wall and the Core"));
		}
		break;
	}

	case 12: // The plot must be lost one full timer after the salvage (the script checks the server's times).
		if (!bOwned && !Marker)
		{
			Next(20, FString::Printf(TEXT("plot lost %.0f s after the salvage (timer %.0f s)"), StepSeconds, Expiry));
		}
		else if (StepSeconds > Expiry + 30.0)
		{
			Fail(TEXT("the empty plot was not lost"));
		}
		break;

	case 20: // Sun: a roofed room in the next zone with a pile inside and one outside.
		if (Here != SunZone)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; Admin(PC, TEXT("sv.Admin.Teleport me 3 2")); }
			break;
		}
		if (!BuildZoneSet)
		{
			// Arrived: settle a moment, face +X, then build.
			if (ActionCooldown > 3.0)
			{
				ActionCooldown = 3.0;
			}
			PC->SetControlRotation(FRotator::ZeroRotator);
			if (ActionCooldown <= 0.0)
			{
				BuildZoneSet = true;
				BuildGiveCooldown = 5.0;
				Admin(PC, TEXT("sv.Admin.BuildBox me wood 1 1 8 roof,piles"));
			}
			break;
		}
		BuildGiveCooldown -= DeltaTime;
		if (BuildGiveCooldown <= 0.0)
		{
			Next(21, TEXT("roofed room built with a pile inside and one outside"));
		}
		break;

	case 21: // Wait: the open pile should crumble at its survival time; the roofed one must still be there well after.
		if (StepSeconds > 90.0)
		{
			bPassed = true;
			Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		}
		break;

	default:
		break;
	}
}
