// M6.7 large zone check (Scripts/RunLargeZoneTest.ps1, owner rulings in docs/DECISIONS.md). One client, in a Region of
// 1,000 m zones:
//   0  every zone's layout matches the server's hash, but only the zones near the player have shapes here;
//   1  teleported to the far side of the Region: the zone there is built at once and the player stands on it;
//   2  the zone the player left loses its shapes after the drop delay (its layout stays);
//   3  at a border crossing the player walks over into the neighbouring zone without falling.
#include "EngineUtils.h"
#include "Engine/World.h"
#include "CollisionQueryParams.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVNetCheckSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "SVPlayerController.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	void LargeAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	/** Centimetres from the ground under the point (the zone's layout), or a huge value if that zone has no layout here. */
	double AboveGround(const USVZoneManagerSubsystem& Zones, const FVector& At)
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

void USVNetCheckSubsystem::TickLargeZone(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	ASVPlayerController* SVPC = Cast<ASVPlayerController>(PC);
	USVZoneManagerSubsystem* Zones = World ? World->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
	auto Fail = [&](const FString& Why)
	{
		if (SVPC) { SVPC->SetTestInput(false); }
		Finish(false, FString::Printf(TEXT("large zone step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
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
	const FSVGenerationSettings& G = Data.Zones.Generation;
	const double SizeM = Data.Server.ZoneSizeMeters;
	const double HalfHeight = Data.Player.CapsuleHalfHeightCm;
	const FVector Here = Body->GetActorLocation();
	const FZoneCoord In = Zones->ZoneAt(Here);
	auto Next = [&](const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: large zone step %d done: %s"), Step, *Note);
		Step += 1;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		ArsenalValue = 0.0;
		ArsenalSkill = 0.0;
		ArsenalMark = FVector::ZeroVector;
		SVPC->SetTestInput(false);
	};
	auto ZoneActor = [&](const FZoneCoord& C) { return Zones->FindZoneActor(C); };
	auto Distance2D = [&](const ASVZoneActor& Z, const FVector& P)
	{
		const FVector O = Z.GetActorLocation();
		const double S = SizeM * 100.0;
		const double DX = FMath::Max3(O.X - P.X, 0.0, P.X - (O.X + S));
		const double DY = FMath::Max3(O.Y - P.Y, 0.0, P.Y - (O.Y + S));
		return FMath::Sqrt(DX * DX + DY * DY) / 100.0;
	};

	switch (Step)
	{
	case 0: // Every layout checked; shapes only near the player.
	{
		int32 Verified = 0;
		int32 Total = 0;
		int32 Shown = 0;
		double FarthestShownM = 0.0;
		for (TActorIterator<ASVZoneActor> It(World); It; ++It)
		{
			if (It->GetPublicState().Generation <= 0)
			{
				continue;
			}
			++Total;
			Verified += It->IsBuiltAndVerified() ? 1 : 0;
			if (It->HasOrBuildsContent())
			{
				++Shown;
				FarthestShownM = FMath::Max(FarthestShownM, Distance2D(**It, Here));
			}
		}
		const ASVZoneActor* Under = ZoneActor(In);
		if (Total < 25 || Verified < Total || !Under || !Under->HasWorld() || StepSeconds < 8.0)
		{
			if (StepSeconds > 120.0)
			{
				Fail(FString::Printf(TEXT("after 120 s: %d of %d layouts verified, own zone built %s"), Verified, Total, Under && Under->HasWorld() ? TEXT("yes") : TEXT("no")));
			}
			break;
		}
		if (SizeM < 900.0)
		{
			Fail(FString::Printf(TEXT("zones are %.0f m; this check needs the 1,000 m data"), SizeM));
			return;
		}
		if (Shown < 1 || Shown > 9 || FarthestShownM > G.StreamRadiusM + G.StreamDropExtraM + 1.0)
		{
			Fail(FString::Printf(TEXT("%d zones have shapes here (want 1-9), the farthest %.0f m away"), Shown, FarthestShownM));
			return;
		}
		ArsenalMark = FVector(In.X, In.Y, 0.0);
		Next(FString::Printf(TEXT("all %d layouts match the server; shapes only in %d zone(s) near the player (farthest %.0f m), in zone %s"), Verified, Shown, FarthestShownM, *In.ToString()));
		break;
	}

	case 1: // Teleported to the far side of the Region: built at once, the player stands on it.
	{
		const FZoneCoord Start(int32(LargeMark.X), int32(LargeMark.Y));
		if (ArsenalValue == 0.0)
		{
			// The far corner of the Region (5 x 5 from (0, 0)) from where the player is.
			const FZoneCoord Was = Zones->ZoneAt(Here);
			const FZoneCoord Far(Was.X <= 2 ? 4 : 0, Was.Y <= 2 ? 4 : 0);
			LargeMark = FVector(Was.X, Was.Y, 0.0);
			ArsenalMark = FVector(Far.X, Far.Y, 0.0);
			ArsenalSkill = Zones->NumUrgentBuilds();
			ArsenalValue = 1.0;
			LargeAdmin(PC, FString::Printf(TEXT("sv.Admin.Teleport me %d %d"), Far.X, Far.Y));
			break;
		}
		const FZoneCoord Far(int32(ArsenalMark.X), int32(ArsenalMark.Y));
		if (In != Far)
		{
			if (StepSeconds > 20.0)
			{
				Fail(FString::Printf(TEXT("not moved to %s (in %s)"), *Far.ToString(), *In.ToString()));
			}
			break;
		}
		if (ArsenalValue == 1.0)
		{
			ArsenalValue = 2.0;
			ActionCooldown = 3.0;
			break;
		}
		if (ActionCooldown > 0.0)
		{
			break;
		}
		const ASVZoneActor* Zone = ZoneActor(Far);
		const double Above = AboveGround(*Zones, Here) - HalfHeight;
		if (!Zone || !Zone->HasWorld() || FMath::Abs(Above) > 150.0 || Body->GetVelocity().Z < -200.0)
		{
			Fail(FString::Printf(TEXT("after the teleport to %s: zone built %s, %.0f cm above the ground, falling at %.0f cm/s"),
				*Far.ToString(), Zone && Zone->HasWorld() ? TEXT("yes") : TEXT("no"), Above, -Body->GetVelocity().Z));
			return;
		}
		Next(FString::Printf(TEXT("teleported from %s to %s: that zone built at once here (%d urgent build(s)), standing %.0f cm off the ground"),
			*Start.ToString(), *Far.ToString(), Zones->NumUrgentBuilds() - int32(ArsenalSkill), Above));
		break;
	}

	case 2: // The zone left behind loses its shapes after the drop delay; its layout stays.
	{
		const FZoneCoord Left(int32(LargeMark.X), int32(LargeMark.Y));
		const ASVZoneActor* Zone = ZoneActor(Left);
		if (!Zone)
		{
			Fail(FString::Printf(TEXT("zone %s not found"), *Left.ToString()));
			return;
		}
		if (Zone->HasOrBuildsContent())
		{
			if (StepSeconds > G.StreamDropDelayS + 30.0)
			{
				Fail(FString::Printf(TEXT("zone %s still has its shapes %.0f s after the player left"), *Left.ToString(), StepSeconds));
			}
			break;
		}
		if (!Zone->IsBuiltAndVerified())
		{
			Fail(FString::Printf(TEXT("zone %s lost its layout too"), *Left.ToString()));
			return;
		}
		Next(FString::Printf(TEXT("zone %s dropped its shapes %.0f s after the player left (layout kept); %d zone(s) with shapes now"), *Left.ToString(), StepSeconds, Zones->NumZonesShown()));
		break;
	}

	case 3: // Walk over a border crossing into the neighbour.
	{
		if (ArsenalValue == 0.0)
		{
			// An edge whose neighbour is in the Region.
			const TCHAR* Edge = In.X > 0 ? TEXT("w") : TEXT("e");
			const FZoneCoord Neighbour(In.X > 0 ? In.X - 1 : In.X + 1, In.Y);
			LargeMark = FVector(Neighbour.X, Neighbour.Y, Neighbour.X < In.X ? 180.0 : 0.0); // Z: the walking yaw, fixed before the border
			ArsenalMark = Here;
			ArsenalValue = 1.0;
			ArsenalSkill = 1.0e9;
			LargeAdmin(PC, FString::Printf(TEXT("sv.Admin.GoToCrossing me %s 10"), Edge));
			break;
		}
		const FZoneCoord Neighbour(int32(LargeMark.X), int32(LargeMark.Y));
		if (ArsenalValue == 1.0)
		{
			if (FVector::Dist2D(Here, ArsenalMark) < 1000.0)
			{
				if (StepSeconds > 15.0)
				{
					Fail(TEXT("not moved to the crossing"));
				}
				break;
			}
			ArsenalValue = 2.0;
			ActionCooldown = 2.0;
			break;
		}
		if (ActionCooldown > 0.0)
		{
			break;
		}
		const double Yaw = LargeMark.Z; // not from the zone the body is in: that flips once it crosses
		const bool bStalled = (ArsenalValue == 2.0 && In != Neighbour && StepSeconds > 25.0) || (ArsenalValue == 3.0 && StepSeconds > 45.0 && FVector::Dist2D(Here, ArsenalMark) < 300.0);
		if (bStalled && !bLargeProbed)
		{
			// Ask the server what its copy of the body hits, then report a second later (the answer is in the server log).
			LargeAdmin(PC, FString::Printf(TEXT("sv.Admin.Probe me %.0f"), Yaw));
			bLargeProbed = true;
			ActionCooldown = 1.0;
			break;
		}
		if (bStalled)
		{
			// What is in the way: a trace ahead at knee and chest height.
			FString Hits;
			for (const double Up : { -40.0, 0.0, 60.0 })
			{
				FHitResult Hit;
				const FVector From = Here + FVector(0.0, 0.0, Up);
				const FVector To = From + FRotator(0.0, Yaw, 0.0).Vector() * 150.0;
				FCollisionQueryParams Q(SCENE_QUERY_STAT(SVLargeZoneBlock), false, Body);
				if (World->LineTraceSingleByChannel(Hit, From, To, ECC_Pawn, Q))
				{
					Hits += FString::Printf(TEXT(" [%+.0f cm: %s.%s at %.0f cm, normal %s]"), Up, Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("?"),
						Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("?"), Hit.Distance, *Hit.ImpactNormal.ToCompactString());
				}
			}
			// The body's own capsule swept ahead (what the movement actually hits), lifted 2 cm off the floor.
			if (const UCapsuleComponent* Capsule = Body->GetCapsuleComponent())
			{
				FHitResult Hit;
				FCollisionQueryParams Q(SCENE_QUERY_STAT(SVLargeZoneSweep), false, Body);
				const FVector From = Here + FVector(0.0, 0.0, 2.0);
				const FVector To = From + FRotator(0.0, Yaw, 0.0).Vector() * 60.0;
				if (World->SweepSingleByChannel(Hit, From, To, FQuat::Identity, Capsule->GetCollisionObjectType(), Capsule->GetCollisionShape(), Q))
				{
					Hits += FString::Printf(TEXT(" [capsule: %s.%s at %.0f cm, impact %s normal %s, start penetrating %s]"), Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("?"),
						Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("?"), Hit.Distance, *Hit.ImpactPoint.ToCompactString(), *Hit.ImpactNormal.ToCompactString(),
						Hit.bStartPenetrating ? TEXT("yes") : TEXT("no"));
				}
				else
				{
					Hits += TEXT(" [capsule sweep: clear]");
				}
			}
			const ASVZoneActor* NZ = ZoneActor(Neighbour);
			Fail(FString::Printf(TEXT("stopped at the border: at %s, speed %.0f cm/s, neighbour %s built here %s, %.0f cm above its ground;%s"),
				*Here.ToCompactString(), Body->GetVelocity().Size2D(), *Neighbour.ToString(), NZ && NZ->HasWorld() ? TEXT("yes") : TEXT("no"),
				AboveGround(*Zones, Here + FRotator(0.0, Yaw, 0.0).Vector() * 100.0) - HalfHeight, Hits.IsEmpty() ? TEXT(" nothing ahead") : *Hits));
			return;
		}
		if (ArsenalValue == 2.0 && In != Neighbour)
		{
			PC->SetControlRotation(FRotator(0.0, Yaw, 0.0));
			SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			ArsenalSkill = FMath::Min(ArsenalSkill, AboveGround(*Zones, Here) - HalfHeight);
			if (Body->GetVelocity().Z < -800.0)
			{
				Fail(FString::Printf(TEXT("falling at the border (%.0f cm/s)"), -Body->GetVelocity().Z));
				return;
			}
			if (StepSeconds > 40.0)
			{
				Fail(FString::Printf(TEXT("did not reach %s (in %s at %s, speed %.0f cm/s)"), *Neighbour.ToString(), *In.ToString(), *Here.ToCompactString(), Body->GetVelocity().Size2D()));
			}
			break;
		}
		if (ArsenalValue == 2.0)
		{
			ArsenalValue = 3.0;
			ArsenalMark = Here;
		}
		// Keep walking 15 m into the neighbour.
		if (FVector::Dist2D(Here, ArsenalMark) < 1500.0)
		{
			PC->SetControlRotation(FRotator(0.0, Yaw, 0.0));
			SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			ArsenalSkill = FMath::Min(ArsenalSkill, AboveGround(*Zones, Here) - HalfHeight);
			if (StepSeconds > 60.0)
			{
				Fail(FString::Printf(TEXT("stuck just over the border: %.1f m past it at %s, speed %.0f cm/s, %.0f cm off the ground"),
					FVector::Dist2D(Here, ArsenalMark) / 100.0, *Here.ToCompactString(), Body->GetVelocity().Size2D(), AboveGround(*Zones, Here) - HalfHeight));
			}
			break;
		}
		SVPC->SetTestInput(false);
		const ASVZoneActor* Zone = ZoneActor(Neighbour);
		if (!Zone || !Zone->HasWorld() || ArsenalSkill < -150.0)
		{
			Fail(FString::Printf(TEXT("over the border: zone %s built %s, lowest %.0f cm against the ground"), *Neighbour.ToString(), Zone && Zone->HasWorld() ? TEXT("yes") : TEXT("no"), ArsenalSkill));
			return;
		}
		Next(FString::Printf(TEXT("walked over the border crossing into %s (never more than %.0f cm below the ground line)"), *Neighbour.ToString(), FMath::Max(0.0, -ArsenalSkill)));
		Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		break;
	}

	default:
		break;
	}
}
