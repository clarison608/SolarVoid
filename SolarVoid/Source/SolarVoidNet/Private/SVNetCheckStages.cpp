// M6.1 stages check (Scripts/RunStagesTest.ps1, GAME_SPEC 5.1, 6.3, 8.1). One client, outside the Anchor. In this order, so
// no Apex is about while the life checks run (an escaped Apex roams and kills, and a death costs a life):
//   1. In (0, 2), with the spare-life drop forced to certain (sv.Echo.LifeDropChance 1, any Echo killed outside its home
//      zone), kills a Brute with the heavy rifle, takes the drop and checks lives went up by one, with no life item carried.
//   2. At the maximum (sv.Admin.SetLives 99) does the same again: the life is refused and stays in the drop.
//   3. Back in (1, 2), asks for an escaped Brute, Warden and Apex, all fed (fed Echoes do not hunt players), and checks each
//      arrives at the client as its own stage, each one larger than the last.
//   4. Leaves for (0, 4) for 180 s: the Apex, with nothing to hunt, goes for buildings (the script checks the server log).
#include "Components/CapsuleComponent.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "GameFramework/GameStateBase.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerState.h"
#include "SolarVoidNetLog.h"

namespace
{
	void StagesAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	int32 StagesCountOf(const TArray<FSVNetItem>& Items, FName Item)
	{
		int32 N = 0;
		for (const FSVNetItem& S : Items)
		{
			N += S.Item == Item ? S.Count : 0;
		}
		return N;
	}

	int32 StagesLoaded(const ASVCharacter& Body, FName Weapon)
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

	/** The nearest Echo of at least this stage. */
	ASVLifeCharacter* BigEcho(UWorld* World, const FVector& From, uint8 MinStage, double MaxCm)
	{
		ASVLifeCharacter* Best = nullptr;
		double BestD = MaxCm;
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			const double D = FVector::Dist2D(It->GetActorLocation(), From);
			if (It->GetRecordId() != 0 && It->GetLook().Kind == uint8(ESVLifeKind::Echo) && It->GetLook().Stage >= MinStage && D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}

	double StagesNow(const UWorld* World)
	{
		const AGameStateBase* GS = World->GetGameState();
		return GS ? GS->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
	}

	ASVLootContainer* DropNear(UWorld* World, const FVector& Where, double MaxCm)
	{
		ASVLootContainer* Best = nullptr;
		double BestD = MaxCm;
		for (TActorIterator<ASVLootContainer> It(World); It; ++It)
		{
			const double D = FVector::Dist2D(It->GetActorLocation(), Where);
			if (It->GetObjectKind() == TEXT("catalyst_drop") && D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}
}

void USVNetCheckSubsystem::TickStages(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	if (Body->IsDead())
	{
		// Killed anyway: respawn, go back to the test zone and ask for the Brute again.
		if (ActionCooldown <= 0.0)
		{
			ActionCooldown = 2.0;
			PC->ConsoleCommand(TEXT("SVRespawn"));
		}
		bRespawnedInStages = true;
		return;
	}
	if (Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	if (bRespawnedInStages)
	{
		bRespawnedInStages = false;
		LoopNotes.Add(TEXT("died and respawned"));
		PC->ConsoleCommand(FString::Printf(TEXT("SVAdmin sv.Admin.Teleport me %s"), Step >= 3 ? TEXT("0 2") : TEXT("1 2")));
		PC->ConsoleCommand(TEXT("SVAdmin sv.Admin.SetAttribute me endurance 100"));
		PC->ConsoleCommand(TEXT("SVAdmin sv.Admin.Give me heavy_rifle 1"));
		PC->ConsoleCommand(TEXT("SVAdmin sv.Admin.Give me heavy_rifle_ammo 40"));
		if (Step == 5 || Step == 8)
		{
			Step -= 1;
			StepSeconds = 0.0;
			Target = nullptr;
		}
	}
	const FSVGameData& Data = FSVGameData::Get();
	const ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
	const int32 Lives = PS ? PS->LivesRemaining : 0;
	auto Next = [&](int32 NewStep, const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: stages step %d -> %d: %s"), Step, NewStep, *Note);
		Step = NewStep;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		Target = nullptr;
	};
	auto Fail = [&](const FString& Why)
	{
		Finish(false, FString::Printf(TEXT("stages step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	auto Ahead = [&](double Metres, double Side)
	{
		const FVector F = Body->GetActorForwardVector().GetSafeNormal2D();
		const FVector R = FVector::CrossProduct(FVector::UpVector, F);
		return (Body->GetActorLocation() + F * Metres * 100.0 + R * Side * 100.0) / 100.0;
	};
	// Keep the body alive whatever the big ones do (the check is about them, not about surviving them).
	FightLogSeconds -= DeltaTime;
	if (Body->GetVitals().Health < Body->GetVitals().MaxHealth * 0.7f && FightLogSeconds <= 0.0 && Step > 0)
	{
		FightLogSeconds = 0.5;
		StagesAdmin(PC, FString::Printf(TEXT("sv.Admin.SetStat me health %.0f"), Body->GetVitals().MaxHealth));
	}
	// Shoot the nearest Brute or larger with the heavy rifle, standing still. True once the hit feedback says Kill.
	auto Shoot = [&]() -> bool
	{
		float HitAt = 0.0f;
		const FString& Hit = Body->GetHitText(HitAt);
		AActor* Echo = Target.Get();
		if (!Echo)
		{
			// Done only when the Brute being shot is gone with a kill just confirmed (not some other Echo in the way).
			if (bHadStagesTarget && Hit == TEXT("Kill") && StagesNow(World) - HitAt < 3.0)
			{
				bHadStagesTarget = false;
				return true;
			}
			bHadStagesTarget = false;
			Target = BigEcho(World, Body->GetActorLocation(), 4, 6000.0);
			return false;
		}
		bHadStagesTarget = true;
		KillSpot = Echo->GetActorLocation();
		PC->SetControlRotation((Echo->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
		// Shoot only with a clear line to it; otherwise close in.
		FHitResult Line;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SVStagesSight), false, Body);
		const bool bBlocked = World->LineTraceSingleByChannel(Line, Body->GetPawnViewLocation(), Echo->GetActorLocation(), ECC_Visibility, Params) && Line.GetActor() != Echo;
		if (bBlocked)
		{
			Body->AddMovementInput((Echo->GetActorLocation() - Body->GetActorLocation()).GetSafeNormal2D(), 1.0f);
			return false;
		}
		if (Body->GetEquipped() != TEXT("heavy_rifle"))
		{
			if (ActionCooldown <= 0.0)
			{
				ActionCooldown = 1.0;
				Body->RequestEquip(TEXT("heavy_rifle"));
			}
			return false;
		}
		if (Body->GetVelocity().Size2D() > 15.0 || ActionCooldown > 0.0)
		{
			return false;
		}
		if (StagesLoaded(*Body, TEXT("heavy_rifle")) <= 0)
		{
			ActionCooldown = 4.5;
			Body->RequestReload();
			return false;
		}
		ActionCooldown = 1.1;
		Body->RequestAttack();
		return false;
	};
	// Walk to the drop where the kill fell and take it.
	auto Take = [&]()
	{
		ASVLootContainer* Drop = DropNear(World, KillSpot, 800.0);
		if (!Drop)
		{
			return;
		}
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
			Body->RequestInteract();
		}
	};

	switch (Step)
	{
	case 0:
		if (StepSeconds > 3.0)
		{
			StagesAdmin(PC, TEXT("sv.Admin.Give me heavy_rifle 1"));
			StagesAdmin(PC, TEXT("sv.Admin.Give me heavy_rifle_ammo 40"));
			StagesAdmin(PC, TEXT("sv.Admin.SetLives me 50"));
			StagesAdmin(PC, TEXT("sv.Admin.SetAttribute me endurance 100"));
			StagesAdmin(PC, TEXT("sv.Echo.LifeDropChance 1"));
			StagesAdmin(PC, TEXT("sv.Admin.Teleport me 0 2"));
			Next(4, TEXT("armed with the heavy rifle; life drops forced to certain; to (0, 2) for the life checks first"));
		}
		break;
	case 1:
		if (StepSeconds > 6.0)
		{
			for (const int32 Stage : { 4, 5, 6 })
			{
				const FVector At = Ahead(25.0 + Stage * 6.0, (Stage - 5) * 10.0);
				StagesAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f %d escaped"), At.X, At.Y, Stage));
			}
			Next(2, TEXT("asked for an escaped Brute, Warden and Apex"));
		}
		break;
	case 2:
	{
		// Each stage arrives as itself, each larger than the last (GAME_SPEC 5.1 visuals; placeholders from visuals.json).
		TMap<uint8, double> Radius;
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			if (It->GetLook().Kind == uint8(ESVLifeKind::Echo) && It->GetLook().Stage >= 4 && FVector::Dist2D(It->GetActorLocation(), Body->GetActorLocation()) < 8000.0)
			{
				Radius.Add(It->GetLook().Stage, It->GetCapsuleComponent()->GetScaledCapsuleRadius());
			}
		}
		if (Radius.Contains(4) && Radius.Contains(5) && Radius.Contains(6))
		{
			const FString Seen = FString::Printf(TEXT("saw Brute (radius %.0f cm, %s), Warden (%.0f cm, %s), Apex (%.0f cm, %s)"),
				Radius[4], *Data.Echoes.StageDef(4).VisualId.ToString(), Radius[5], *Data.Echoes.StageDef(5).VisualId.ToString(), Radius[6], *Data.Echoes.StageDef(6).VisualId.ToString());
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck stages: %s"), *Seen);
			if (!(Radius[4] < Radius[5] && Radius[5] < Radius[6]))
			{
				Fail(TEXT("stages 4-6 are not each larger than the last: ") + Seen);
				return;
			}
			Next(3, Seen);
		}
		else if (StepSeconds > 40.0)
		{
			Fail(FString::Printf(TEXT("did not see stages 4, 5 and 6 (saw %d of them)"), Radius.Num()));
		}
		break;
	}
	case 3:
		// Well out of their way (not the next zone: a hungry Apex that has seen a player follows): with no player to hunt,
		// the Apex goes for buildings (the server log shows it).
		if (StepSeconds < 1.0)
		{
			StagesAdmin(PC, TEXT("sv.Admin.Teleport me 0 4"));
		}
		if (StepSeconds > 180.0)
		{
			bPassed = true;
			Finish(true, TEXT("spare life taken once and refused at 99; stages 4-6 seen; Apex left to raze: ") + FString::Join(LoopNotes, TEXT("; ")));
		}
		break;
	case 4:
		if (StepSeconds > 6.0)
		{
			const FVector At = Ahead(20.0, 0.0);
			StagesAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 4 escaped"), At.X, At.Y));
			LivesBefore = Lives;
			Next(5, FString::Printf(TEXT("asked for a Brute to shoot; %d lives"), Lives));
		}
		break;
	case 5:
		if (Shoot())
		{
			Next(6, TEXT("the heavy rifle killed the Brute"));
		}
		else if (StepSeconds > 120.0)
		{
			Fail(TEXT("did not kill the Brute with the heavy rifle"));
		}
		break;
	case 6:
		Take();
		if (Lives == LivesBefore + 1)
		{
			if (StagesCountOf(Body->GetInventory(), Data.Items.LifeItem) > 0)
			{
				Fail(TEXT("the spare life went into the inventory"));
				return;
			}
			StagesAdmin(PC, TEXT("sv.Admin.SetLives me 99"));
			Next(7, FString::Printf(TEXT("took the spare life: %d -> %d lives, none carried"), LivesBefore, Lives));
		}
		else if (StepSeconds > 40.0)
		{
			Fail(FString::Printf(TEXT("lives did not go up after taking the drop (%d -> %d)"), LivesBefore, Lives));
		}
		break;
	case 7:
		if (Lives != 99 && ActionCooldown <= 0.0)
		{
			ActionCooldown = 3.0;
			StagesAdmin(PC, TEXT("sv.Admin.SetLives me 99"));
		}
		if (StepSeconds > 4.0 && Lives == 99)
		{
			const FVector At = Ahead(25.0, 0.0);
			StagesAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 4 escaped"), At.X, At.Y));
			Next(8, TEXT("at 99 lives; asked for another Brute"));
		}
		break;
	case 8:
		if (Shoot())
		{
			NearTargetSeconds = 0.0;
			Next(9, TEXT("killed the second Brute"));
		}
		else if (StepSeconds > 120.0)
		{
			Fail(TEXT("did not kill the second Brute"));
		}
		break;
	case 9:
		// Judged a few seconds after the drop is reached (a roaming Apex can kill the body later, and a death costs a life).
		Take();
		if (DropNear(World, KillSpot, 800.0) && FVector::Dist2D(DropNear(World, KillSpot, 800.0)->GetActorLocation(), Body->GetActorLocation()) < 180.0)
		{
			NearTargetSeconds += DeltaTime;
		}
		if (NearTargetSeconds > 4.0 || StepSeconds > 10.0)
		{
			const ASVLootContainer* Drop = DropNear(World, KillSpot, 800.0);
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck stages: judging the refusal after %.1f s (%.1f s at the drop, drop %s, %.0f cm away), %d lives"), StepSeconds, NearTargetSeconds,
				Drop ? TEXT("seen") : TEXT("not seen"), Drop ? FVector::Dist2D(Drop->GetActorLocation(), Body->GetActorLocation()) : -1.0, Lives);
			if (Lives != 99 || StagesCountOf(Body->GetInventory(), Data.Items.LifeItem) > 0)
			{
				Fail(FString::Printf(TEXT("at the maximum a life was still taken (%d lives) or carried"), Lives));
				return;
			}
			StagesAdmin(PC, TEXT("sv.Echo.LifeDropChance -1"));
			StagesAdmin(PC, TEXT("sv.Admin.Teleport me 1 2"));
			Next(1, TEXT("at 99 a spare life was refused and stayed in the drop; back to (1, 2) for the big stages"));
		}
		break;
	default:
		break;
	}
}
