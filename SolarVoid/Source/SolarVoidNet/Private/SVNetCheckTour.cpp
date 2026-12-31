// M6.2 zone tour (Scripts/RunTourTest.ps1, GAME_SPEC 3.2). One client visits a zone of each type added in M6.2 (and an
// Industrial one for its tanks). At each it waits until the zone's world is built on the client, checks the type matches
// zone_profiles.json and that the type's features (zones.json "features") are there, stays 10 s, then moves on. The script
// reads the frame-time lines (SVClientSoak, SVSoak, SVHitch) for the cost of building the denser zones.

#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVNetCheckSubsystem.h"
#include "SVZoneActor.h"
#include "SVZoneLayout.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	struct FTourStop
	{
		FZoneCoord Coord;
		const TCHAR* Type;
	};
	const FTourStop TourStops[] = { { {1, 1}, TEXT("city") }, { {2, 1}, TEXT("rural") }, { {4, 3}, TEXT("rural") }, { {4, 4}, TEXT("military") }, { {3, 4}, TEXT("industrial") } };
}

void USVNetCheckSubsystem::TickTour(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	StepSeconds += DeltaTime;
	if (Body->IsDead() || Body->GetVitals().MaxHealth <= 0.0f || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const int32 Stops = UE_ARRAY_COUNT(TourStops);
	if (Step == Stops)
	{
		// Last: collapse the City from next door (watched, so the client plays the whole fall) and wait for its rebuild.
		const FZoneCoord City(1, 1);
		if (!bTourAsked)
		{
			bTourAsked = true;
			PC->ConsoleCommand(TEXT("SVAdmin sv.Admin.Teleport me 2 1"));
			TourSeenAt = -1.0;
		}
		const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
		const ASVZoneActor* Zone = Zones ? Zones->FindZoneActor(City) : nullptr;
		if (TourSeenAt < 0.0 && StepSeconds > 5.0)
		{
			TourSeenAt = StepSeconds;
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck tour: collapsing the City (1, 1)"));
			PC->ConsoleCommand(TEXT("SVAdmin sv.Zone.Collapse 1 1"));
		}
		if (TourSeenAt >= 0.0 && Zone && Zone->GetPublicState().Generation >= 2 && Zone->HasWorld())
		{
			LoopNotes.Add(FString::Printf(TEXT("the City collapsed and was rebuilt (generation %d) %.0f s later"), Zone->GetPublicState().Generation, StepSeconds - TourSeenAt));
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck tour: %s"), *LoopNotes.Last());
			Step += 1;
			StepSeconds = 0.0;
		}
		else if (StepSeconds > 240.0)
		{
			Finish(false, TEXT("the City was not rebuilt within 240 s of its collapse"));
		}
		return;
	}
	if (Step > Stops)
	{
		bPassed = true;
		Finish(true, TEXT("toured every new zone type and rebuilt the City: ") + FString::Join(LoopNotes, TEXT("; ")));
		return;
	}
	const FTourStop& Stop = TourStops[Step];
	if (StepSeconds < 1.0 && !bTourAsked)
	{
		bTourAsked = true;
		// Out of the way of anything that would chase: health topped up as needed.
		PC->ConsoleCommand(FString::Printf(TEXT("SVAdmin sv.Admin.Teleport me %d %d"), Stop.Coord.X, Stop.Coord.Y));
		PC->ConsoleCommand(TEXT("SVAdmin sv.Admin.SetStat me health 100"));
	}
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const ASVZoneActor* Zone = Zones ? Zones->FindZoneActor(Stop.Coord) : nullptr;
	const TSharedPtr<const FSVZoneLayout> Layout = Zone ? Zone->GetLayout() : nullptr;
	if (!Zone || !Zone->HasWorld() || !Layout.IsValid())
	{
		if (StepSeconds > 60.0)
		{
			Finish(false, FString::Printf(TEXT("zone %s was not built on the client within 60 s (%s)"), *Stop.Coord.ToString(), *FString::Join(LoopNotes, TEXT("; "))));
		}
		return;
	}
	if (TourSeenAt < 0.0)
	{
		TourSeenAt = StepSeconds;
		const FName Type = Zone->GetPublicState().ProfileType;
		const FSVZoneTypeDef* Def = FSVGameData::Get().Zones.FindType(Type);
		TMap<FName, int32> Props;
		for (const FSVBox& Box : Layout->Props)
		{
			Props.FindOrAdd(Box.Visual) += 1;
		}
		int32 Cells = 0;
		int32 Floors = 0;
		for (const FSVBuilding& B : Layout->Buildings)
		{
			Cells += B.Cells.Num();
			Floors = FMath::Max(Floors, B.Floors);
		}
		const FString Note = FString::Printf(TEXT("%s is %s (built %.1f s after asking): %d buildings, %d cells, up to %d floors, %d vehicles, %d fields, %d tanks, %d fence pieces%s"),
			*Stop.Coord.ToString(), *Type.ToString(), StepSeconds, Layout->Buildings.Num(), Cells, Floors, Props.FindRef(TEXT("prop_vehicle")), Props.FindRef(TEXT("prop_field")),
			Props.FindRef(TEXT("prop_tank")), Props.FindRef(TEXT("prop_fence")), Layout->DeadZone != EDeadZone::None ? TEXT(" (DEAD ZONE)") : TEXT(""));
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck tour: %s"), *Note);
		LoopNotes.Add(Note);
		if (Type != FName(Stop.Type))
		{
			Finish(false, FString::Printf(TEXT("zone %s is %s, expected %s"), *Stop.Coord.ToString(), *Type.ToString(), Stop.Type));
			return;
		}
		if (Def && Layout->DeadZone == EDeadZone::None
			&& ((Def->Gen.Fields.Min > 0 && Props.FindRef(TEXT("prop_field")) == 0) || (Def->Gen.Tanks.Min > 0 && Props.FindRef(TEXT("prop_tank")) == 0)
				|| (Def->Gen.bPerimeterFence && Props.FindRef(TEXT("prop_fence")) == 0)))
		{
			Finish(false, TEXT("a feature is missing: ") + Note);
			return;
		}
	}
	if (StepSeconds - TourSeenAt > 10.0)
	{
		Step += 1;
		StepSeconds = 0.0;
		TourSeenAt = -1.0;
		bTourAsked = false;
	}
}
