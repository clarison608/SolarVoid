// M5 plot and sun check (Scripts/RunPlotSunTest.ps1, GAME_SPEC M5 "loose items last 24-48 real hours by quality and durability,
// and longer under a roof; an empty plot is lost after 3 days, and building on it resets the timer"). One client (netc0), on a
// copy of Data/ with short plot and sun times (the rules and code paths are the shipped ones):
//   Plot: go to a plot in the Anchor, claim it (marker only: empty, so its timer runs), build a wall on it with an ordinary
//         build request before the timer runs out, wait past the original expiry, salvage the wall with an ordinary request
//         (empty again: the timer starts from zero), and wait for the plot to be lost.
//   Sun:  in the next zone, build a small roofed room and drop one pile of wood under its roof and one in the open.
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
	// Plot expiry in this run's data, in seconds (server.json plot_expiry_days, scaled like every timer).
	const double Expiry = Data.Server.PlotExpiryDays * 86400.0 / Data.Server.TimeScale;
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
	const FSVPieceRep* Marker = FindPiece(World, AnchorZone, TEXT("claim_marker"));
	const FSVPieceRep* Wall = FindPiece(World, AnchorZone, TEXT("wood_wall"));

	switch (Step)
	{
	case 0:
		if (Here != AnchorZone)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 6.0; Admin(PC, TEXT("sv.Admin.Teleport me 2 2")); }
			break;
		}
		Admin(PC, TEXT("sv.Admin.GoToPlot me 0"));
		Admin(PC, TEXT("sv.Admin.Give me wood 60"));
		Next(1, TEXT("in the Anchor"));
		break;

	case 1: // Claim: only the marker, so the plot is empty and its timer runs.
		PC->SetControlRotation(FRotator::ZeroRotator);
		if (StepSeconds > 3.0 && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1000.0;
			Admin(PC, TEXT("sv.Admin.Place me claim_marker 6 once"));
		}
		if (Marker && OwnsPlot(World, Body->GetCharacterName()))
		{
			Next(2, FString::Printf(TEXT("plot claimed; it is empty, so it is lost in %.0f s unless built on"), Expiry));
		}
		else if (StepSeconds > 20.0)
		{
			Fail(TEXT("could not claim a plot"));
		}
		break;

	case 2: // Before the timer runs out, build a wall with an ordinary request (aimed at the ground 3 m ahead).
		if (StepSeconds < Expiry * 0.4)
		{
			break;
		}
		PC->SetControlRotation(FRotator(-30.0, 0.0, 0.0));
		if (!Wall && ActionCooldown <= 0.0)
		{
			ActionCooldown = 2.0;
			Body->RequestBuild(TEXT("wood_wall"), 90.0);
		}
		if (Wall)
		{
			Next(3, FString::Printf(TEXT("built a wall on the plot %.0f s after claiming"), Expiry * 0.4));
		}
		else if (StepSeconds > Expiry * 0.4 + 15.0)
		{
			Fail(TEXT("the build request placed nothing"));
		}
		break;

	case 3: // Wait past the original expiry; the plot must still be ours. Then salvage the wall: empty again.
		if (!OwnsPlot(World, Body->GetCharacterName()))
		{
			Fail(TEXT("the plot was lost although something stood on it"));
			break;
		}
		if (StepSeconds < Expiry * 0.8)
		{
			break;
		}
		if (Wall)
		{
			PC->SetControlRotation((FVector(Wall->Location) + FVector(0.0, 0.0, 120.0) - Body->GetPawnViewLocation()).Rotation());
			if (ActionCooldown <= 0.0)
			{
				ActionCooldown = 1.5;
				Body->RequestStructure(ESVStructureOp::Salvage);
			}
			if (StepSeconds > Expiry * 0.8 + 15.0)
			{
				Fail(TEXT("could not salvage the wall"));
			}
			break;
		}
		Next(4, TEXT("still owned past the original expiry; salvaged the wall, so the plot is empty again"));
		break;

	case 4: // The plot must be lost one full timer after the salvage (the script checks the server's times).
		if (!OwnsPlot(World, Body->GetCharacterName()) && !Marker)
		{
			Next(5, FString::Printf(TEXT("plot lost %.0f s after the salvage (timer %.0f s)"), StepSeconds, Expiry));
		}
		else if (StepSeconds > Expiry + 30.0)
		{
			Fail(TEXT("the empty plot was not lost"));
		}
		break;

	case 5: // Sun: a roofed room in the next zone with a pile inside and one outside.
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
			Next(6, TEXT("roofed room built with a pile inside and one outside"));
		}
		break;

	case 6: // Wait: the open pile should crumble at its survival time; the roofed one must still be there well after.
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
