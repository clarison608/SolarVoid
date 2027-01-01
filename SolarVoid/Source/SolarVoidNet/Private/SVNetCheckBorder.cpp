// M7.4 region border check (Scripts/RunBorderTest.ps1, owner ruling "our own ghosts" in docs/DECISIONS.md). Two Region
// servers side by side (A: Prototype, zones x 0-4; B: Borderland, zones x 5-9) and two clients:
//   cross (-SVNetCheckBorder=cross, starts on A in zone (4, 2)):
//     visit 0 on A: the neighbour's zone (5, 2) is a ghost here, built with the owner's layout hash; goes to the east
//                   crossing, hits the nearest ghost Echo (admin, the owner applies it), then walks east over the line,
//                   standing on the ghost ground, until A hands it to B (the client travels);
//     visit 1 on B: wakes just past the line, on the ground; walks back west until B hands it to A;
//     visit 2 on A: wakes just inside A's side of the line: PASS.
//   watch (-SVNetCheckBorder=watch, on B at the west crossing of (5, 2)): sees the crosser as a ghost moving on A's side,
//     then as a real player on B, then as a ghost again once it is back on A: PASS.
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Components/CapsuleComponent.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerController.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	/** Visits of this client process to a server (the check restarts in each new world; this survives the travel). */
	int32 GBorderVisits = 0;

	void BorderAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	double BorderAboveGround(const USVZoneManagerSubsystem& Zones, const FVector& At)
	{
		const ASVZoneActor* Zone = Zones.FindZoneActor(Zones.ZoneAt(At));
		const TSharedPtr<const FSVZoneLayout> Layout = Zone ? Zone->GetLayout() : nullptr;
		if (!Layout.IsValid())
		{
			return 1.0e9;
		}
		const FVector Local = (At - Zone->GetActorLocation()) / 100.0;
		return At.Z - Layout->HeightAt(Local.X, Local.Y) * 100.0;
	}
}

void USVNetCheckSubsystem::TickBorder(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	ASVPlayerController* SVPC = Cast<ASVPlayerController>(PC);
	USVZoneManagerSubsystem* Zones = World ? World->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
	const bool bOnB = World && World->URL.Port == BorderPortB;
	const bool bCross = BorderRole.Equals(TEXT("cross"), ESearchCase::IgnoreCase);
	if (!bBorderCounted)
	{
		bBorderCounted = true;
		BorderVisit = bCross ? GBorderVisits++ : 0;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: border %s, visit %d, on server %s (port %d)"), *BorderRole, BorderVisit, bOnB ? TEXT("B") : TEXT("A"), World ? World->URL.Port : 0);
	}
	auto Fail = [&](const FString& Why)
	{
		if (SVPC) { SVPC->SetTestInput(false); }
		Finish(false, FString::Printf(TEXT("border %s visit %d step %d: %s (%s)"), *BorderRole, BorderVisit, Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	if (Body->IsDead())
	{
		Fail(TEXT("the client died"));
		return;
	}
	if (!SVPC || !Zones || Body->GetVitals().MaxHealth <= 0.0f || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const double SizeCm = Data.Server.ZoneSizeMeters * 100.0;
	const double HalfHeight = Data.Player.CapsuleHalfHeightCm;
	const FVector Here = Body->GetActorLocation();
	const FZoneCoord In = Zones->ZoneAt(Here);
	const double LineX = 5.0 * SizeCm; // the border between x 4 (A) and x 5 (B)
	auto Next = [&](const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: border %s visit %d step %d done: %s"), *BorderRole, BorderVisit, Step, *Note);
		Step += 1;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		ArsenalValue = 0.0;
		ArsenalMark = FVector::ZeroVector;
		SVPC->SetTestInput(false);
	};
	auto Walk = [&](double Yaw)
	{
		PC->SetControlRotation(FRotator(0.0, Yaw, 0.0));
		SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
		if (Body->GetVelocity().Z < -800.0)
		{
			Fail(FString::Printf(TEXT("falling at %s (%.0f cm/s)"), *Here.ToCompactString(), -Body->GetVelocity().Z));
			return false;
		}
		if (StepSeconds > 90.0)
		{
			Fail(FString::Printf(TEXT("not handed over after 90 s of walking; at %s, %.1f m from the line"), *Here.ToCompactString(), (Here.X - LineX) / 100.0));
			return false;
		}
		return true;
	};

	if (!bCross)
	{
		// ---- watch (on B) ----
		const FString Other = TEXT("bord0");
		ASVLifeCharacter* Ghost = nullptr;
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			if (It->GetLook().bPlayer && It->GetLook().Name.Equals(Other, ESearchCase::IgnoreCase))
			{
				Ghost = *It;
			}
		}
		ASVCharacter* Real = nullptr;
		for (TActorIterator<ASVCharacter> It(World); It; ++It)
		{
			const APlayerState* OtherPS = It->GetPlayerState();
			if (*It != Body && OtherPS && OtherPS->GetPlayerName().Equals(Other, ESearchCase::IgnoreCase))
			{
				Real = *It;
			}
		}
		switch (Step)
		{
		case 0:
		{
			const ASVZoneActor* Own = Zones->FindZoneActor(In);
			if (ArsenalValue == 0.0)
			{
				if (!Own || !Own->HasWorld() || StepSeconds < 5.0)
				{
					break;
				}
				ArsenalMark = Here;
				ArsenalValue = 1.0;
				BorderAdmin(PC, TEXT("sv.Admin.GoToCrossing me w 10"));
				break;
			}
			if (FVector::Dist2D(Here, ArsenalMark) < 1000.0)
			{
				if (StepSeconds > 20.0)
				{
					Fail(TEXT("not moved to the west crossing"));
				}
				break;
			}
			Next(FString::Printf(TEXT("watching at the west crossing of %s, %.1f m from the line"), *In.ToString(), (Here.X - LineX) / 100.0));
			break;
		}
		case 1: // the crosser as a ghost, moving on A's side
		case 3: // and again once it is back on A
			if (Ghost)
			{
				const FVector P = Ghost->GetActorLocation();
				if (BorderGhostLast != FVector::ZeroVector)
				{
					BorderGhostMovedCm += FVector::Dist2D(P, BorderGhostLast);
				}
				BorderGhostLast = P;
				if (BorderGhostMovedCm >= 300.0 || (Step == 3 && StepSeconds > 2.0))
				{
					if (Step == 3)
					{
						bPassed = true;
						Finish(true, FString::Printf(TEXT("saw %s as a ghost on A's side, then as a player here, then as a ghost again at %s (%.1f m from the line); %s"),
							*Other, *P.ToCompactString(), (P.X - LineX) / 100.0, *FString::Join(LoopNotes, TEXT("; "))));
						return;
					}
					Next(FString::Printf(TEXT("saw %s as a ghost moving %.0f m on A's side (at %.1f m from the line)"), *Other, BorderGhostMovedCm / 100.0, (P.X - LineX) / 100.0));
					BorderGhostMovedCm = 0.0;
					BorderGhostLast = FVector::ZeroVector;
				}
			}
			break;
		case 2: // it arrives here as a real player
			if (Real)
			{
				Next(FString::Printf(TEXT("%s arrived here as a player at %s (%.1f m past the line)"), *Other, *Real->GetActorLocation().ToCompactString(), (Real->GetActorLocation().X - LineX) / 100.0));
			}
			break;
		default:
			break;
		}
		return;
	}

	// ---- cross ----
	const bool bWantB = BorderVisit == 1;
	if (bOnB != bWantB)
	{
		Fail(FString::Printf(TEXT("on server %s, expected %s"), bOnB ? TEXT("B") : TEXT("A"), bWantB ? TEXT("B") : TEXT("A")));
		return;
	}
	if (BorderVisit == 0)
	{
		switch (Step)
		{
		case 0: // the neighbour's zone is here as a ghost, built with the owner's layout
		{
			const ASVZoneActor* Own = Zones->FindZoneActor(In);
			const ASVZoneActor* Ghost = Zones->FindZoneActor(FZoneCoord(In.X + 1, In.Y));
			if (In.X != 4 || !Own || !Own->HasWorld() || !Ghost || !Ghost->IsBuiltAndVerified() || StepSeconds < 5.0)
			{
				if (StepSeconds > 120.0)
				{
					Fail(FString::Printf(TEXT("after 120 s in %s: own zone built %s, ghost zone (%d, %d) verified %s"), *In.ToString(),
						Own && Own->HasWorld() ? TEXT("yes") : TEXT("no"), In.X + 1, In.Y, Ghost && Ghost->IsBuiltAndVerified() ? TEXT("yes") : TEXT("no")));
				}
				break;
			}
			Next(FString::Printf(TEXT("in %s; the neighbour's zone (%d, %d) is here with its owner's layout (hash %016llx)"), *In.ToString(), In.X + 1, In.Y, uint64(Ghost->GetPublicState().LayoutHash)));
			break;
		}
		case 1: // to the east crossing
			if (ArsenalValue == 0.0)
			{
				ArsenalMark = Here;
				ArsenalValue = 1.0;
				BorderAdmin(PC, TEXT("sv.Admin.GoToCrossing me e 10"));
				break;
			}
			if (ArsenalValue == 1.0)
			{
				if (FVector::Dist2D(Here, ArsenalMark) < 1000.0)
				{
					if (StepSeconds > 20.0)
					{
						Fail(TEXT("not moved to the east crossing"));
					}
					break;
				}
				ArsenalValue = 2.0;
				ActionCooldown = 2.0;
				break;
			}
			if (ActionCooldown <= 0.0)
			{
				Next(FString::Printf(TEXT("at the east crossing, %.1f m from the line"), (LineX - Here.X) / 100.0));
			}
			break;
		case 2: // a hit on a ghost Echo goes to its owner (the script checks both servers' logs)
			if (ArsenalValue == 0.0)
			{
				ArsenalValue = 1.0;
				ActionCooldown = 2.0;
				BorderAdmin(PC, TEXT("sv.Admin.HitGhost me 25"));
				break;
			}
			if (ActionCooldown <= 0.0)
			{
				Next(TEXT("hit the nearest ghost"));
			}
			break;
		case 3: // walk over the line until handed to B
			if (In.X >= 5 && ArsenalValue == 0.0)
			{
				ArsenalValue = 1.0;
				LoopNotes.Add(FString::Printf(TEXT("over the line on the ghost ground, %.0f cm above it"), BorderAboveGround(*Zones, Here) - HalfHeight));
				UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: border over the line at %s, %.0f cm above the ghost ground"), *Here.ToCompactString(), BorderAboveGround(*Zones, Here) - HalfHeight);
			}
			Walk(0.0);
			break;
		default:
			break;
		}
		return;
	}
	if (BorderVisit == 1)
	{
		switch (Step)
		{
		case 0: // woke on B just past the line, on the ground
		{
			if (StepSeconds < 3.0)
			{
				break;
			}
			const double PastM = (Here.X - LineX) / 100.0;
			const double Above = BorderAboveGround(*Zones, Here) - HalfHeight;
			if (In.X != 5 || PastM < 0.0 || PastM > 30.0 || FMath::Abs(Above) > 150.0 || Body->GetVelocity().Z < -200.0)
			{
				Fail(FString::Printf(TEXT("woke on B in %s, %.1f m past the line, %.0f cm above the ground"), *In.ToString(), PastM, Above));
				return;
			}
			Next(FString::Printf(TEXT("woke on B in %s, %.1f m past the line, %.0f cm above the ground"), *In.ToString(), PastM, Above));
			break;
		}
		case 1: // walk back west until handed to A
			Walk(180.0);
			break;
		default:
			break;
		}
		return;
	}
	// Visit 2: back on A.
	if (StepSeconds < 3.0)
	{
		return;
	}
	const double InsideM = (LineX - Here.X) / 100.0;
	const double Above = BorderAboveGround(*Zones, Here) - HalfHeight;
	if (In.X != 4 || InsideM < 0.0 || InsideM > 30.0 || FMath::Abs(Above) > 150.0)
	{
		Fail(FString::Printf(TEXT("back on A in %s, %.1f m inside the line, %.0f cm above the ground"), *In.ToString(), InsideM, Above));
		return;
	}
	bPassed = true;
	Finish(true, FString::Printf(TEXT("crossed A to B and back: woke on A in %s, %.1f m inside the line, %.0f cm above the ground"), *In.ToString(), InsideM, Above));
}
