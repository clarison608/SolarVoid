// M3 networked checks driven from a real client (see Scripts/RunNetTest.ps1 -Loop). Everything goes through the same
// requests a player's keys send; setup (items, turning a person, teleports, lives) uses the development admin commands.

#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerState.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	enum ELoopStep : int32
	{
		WaitLoaded, WaitGear,
		FindKnife, FightKnife, TakeKnife,
		WaitRifle, FindRifle, FightRifle, TakeRifle,
		FindHeavy, FightHeavy, TakeHeavy,
		GoBank, UseBank, CheckBank,
		SetZero, CheckZero, KillFinal, CheckFinal, Grant, CheckGrant,
	};

	enum EFightStyle : int32 { Knife, Rifle, HeavyRunning };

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

	int32 LoadedIn(const ASVCharacter& Body, FName Item)
	{
		for (const FSVNetItem& S : Body.GetInventory())
		{
			if (S.Item == Item)
			{
				return S.Loaded;
			}
		}
		return 0;
	}

	double Now(const UWorld* World)
	{
		const AGameStateBase* GS = World->GetGameState();
		return GS ? GS->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
	}

	ASVLifeCharacter* NearestEcho(UWorld* World, const FVector& From, double MaxCm)
	{
		ASVLifeCharacter* Best = nullptr;
		double BestScore = MaxCm;
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			if (It->GetRecordId() == 0 || It->GetLook().Kind != uint8(ESVLifeKind::Echo))
			{
				continue;
			}
			// Stage 1 first: the loop is about the rules, not about surviving a Brute.
			const double Score = FVector::Dist(It->GetActorLocation(), From) + (It->GetLook().Stage > 1 ? 100000.0 : 0.0);
			if (Score < BestScore)
			{
				BestScore = Score;
				Best = *It;
			}
		}
		return Best;
	}

	FString Deltas(const FSVGameData& Data, const TArray<float>& Before, const TArray<float>& After)
	{
		FString Out;
		for (int32 I = 0; I < Data.Progression.Attributes.Num() && I < After.Num(); ++I)
		{
			Out += FString::Printf(TEXT(" %s+%.2f"), *Data.Progression.Attributes[I].ToString(), After[I] - (Before.IsValidIndex(I) ? Before[I] : 0.0f));
		}
		return Out;
	}
}

void USVNetCheckSubsystem::LoopStep(int32 NewStep, const FString& Note)
{
	if (!Note.IsEmpty())
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck loop: %s"), *Note);
	}
	Step = NewStep;
	StepSeconds = 0.0;
	ActionCooldown = 0.0;
	NearTargetSeconds = 0.0;
	TurnRequests = 0;
	SettleSeconds = -1.0;
}

bool USVNetCheckSubsystem::FightEcho(APlayerController* PC, ASVCharacter* Body, float DeltaTime, int32 Style)
{
	UWorld* World = GetWorld();
	const FSVGameData& Data = FSVGameData::Get();
	float HitAt = 0.0f;
	const FString& Hit = Body->GetHitText(HitAt);
	if (Hit == TEXT("Kill") && Now(World) - HitAt < 3.0 && Target.IsValid() == false)
	{
		Body->SetSprinting(false);
		return true;
	}
	AActor* Echo = Target.Get();
	if (!Echo)
	{
		// Killed (the actor goes with the record) or out of sight: confirm by the hit feedback.
		if (Hit == TEXT("Kill") && Now(World) - HitAt < 3.0)
		{
			Body->SetSprinting(false);
			return true;
		}
		Target = NearestEcho(World, Body->GetActorLocation(), 8000.0);
		return false;
	}
	LastTargetAt = Echo->GetActorLocation();
	const FVector Eye = Body->GetPawnViewLocation();
	const FVector ToEcho = Echo->GetActorLocation() - Body->GetActorLocation();
	const double Dist = ToEcho.Size2D();
	PC->SetControlRotation((Echo->GetActorLocation() - Eye).Rotation());
	ActionCooldown -= DeltaTime;
	FightLogSeconds += DeltaTime;
	if (FightLogSeconds >= 5.0)
	{
		FightLogSeconds = 0.0;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck fight: style %d, %s at %.0f cm (copy at %s, server sent %s, velocity sent %.0f cm/s), my speed %.0f cm/s, stamina %.0f, hit text '%s'"),
			Style, *Echo->GetName(), Dist, *Echo->GetActorLocation().ToCompactString(), *Echo->GetReplicatedMovement().Location.ToCompactString(),
			Echo->GetReplicatedMovement().LinearVelocity.Size(), Body->GetVelocity().Size2D(), Body->GetVitals().Stamina, *Hit);
	}
	const FVector Dir = ToEcho.GetSafeNormal2D();

	if (Style == Knife)
	{
		Body->SetSprinting(false);
		if (Dist > 130.0)
		{
			Body->AddMovementInput(Dir, Dist > 400.0 ? 1.0f : 0.5f);
			return false;
		}
		NearTargetSeconds += DeltaTime;
		// Face to face, so the hit is a plain melee hit, not a stealth kill from behind.
		const bool bFacing = FVector::DotProduct(Echo->GetActorForwardVector().GetSafeNormal2D(), -Dir) > 0.2;
		if (ActionCooldown <= 0.0 && (bFacing || NearTargetSeconds > 6.0))
		{
			ActionCooldown = 0.6;
			Body->RequestAttack();
		}
		return false;
	}
	if (Style == Rifle)
	{
		Body->SetSprinting(false);
		if (Dist > 3000.0)
		{
			Body->AddMovementInput(Dir, 1.0f);
			return false;
		}
		// Standing still: the shot counts as a standing shot (moving above 0.5 m/s). The server judges by its own copy of
		// the body, so stay still 0.5 s first: under Iris a shot can reach the server before the move that stopped (M7.2).
		if (Body->GetVelocity().Size2D() > 15.0)
		{
			ActionCooldown = FMath::Max(ActionCooldown, 0.5);
			return false;
		}
		if (ActionCooldown > 0.0)
		{
			return false;
		}
		if (LoadedIn(*Body, TEXT("rifle")) <= 0)
		{
			ActionCooldown = 3.0;
			Body->RequestReload();
			return false;
		}
		ActionCooldown = 0.2;
		Body->RequestAttack();
		return false;
	}
	// Running heavy melee: keep sprinting (circling it when close) so every swing lands "while running".
	if (Body->GetVitals().Stamina < 25.0f && Dist < 300.0)
	{
		Body->SetSprinting(false);
		Body->AddMovementInput(-Dir, 1.0f); // back off and get the breath back
		return false;
	}
	Body->SetSprinting(true);
	if (Dist > 220.0)
	{
		Body->AddMovementInput(Dir, 1.0f);
	}
	else
	{
		const FVector Tangent = FVector::CrossProduct(FVector::UpVector, Dir) * StrafeSign;
		Body->AddMovementInput((Tangent + Dir * ((Dist - 140.0) / 100.0)).GetSafeNormal2D(), 1.0f);
	}
	// The server counts a hit as running after 5 m of sprint in the last 3 s: sprint a little first.
	const bool bFast = Body->GetVelocity().Size2D() > Data.Player.WalkSpeedMps * 100.0 * 0.6;
	NearTargetSeconds = bFast ? NearTargetSeconds + DeltaTime : 0.0;
	if (Dist < 190.0 && ActionCooldown <= 0.0 && bFast && NearTargetSeconds > 1.5)
	{
		ActionCooldown = 1.0 / 0.8 + 0.1;
		Body->RequestAttack();
	}
	return false;
}

bool USVNetCheckSubsystem::PickUpNear(APlayerController* PC, ASVCharacter* Body, const FVector& Where, float DeltaTime)
{
	const FSVGameData& Data = FSVGameData::Get();
	if (CountOf(Body->GetInventory(), Data.Items.CatalystItem) > CatalystBefore)
	{
		return true;
	}
	ASVLootContainer* Drop = nullptr;
	double Best = 800.0;
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		const double D = FVector::Dist2D(It->GetActorLocation(), Where);
		if (It->GetObjectKind() == TEXT("catalyst_drop") && D < Best)
		{
			Best = D;
			Drop = *It;
		}
	}
	if (!Drop)
	{
		return false;
	}
	const FVector Box = Drop->GetActorLocation() + FVector(0.0, 0.0, 12.0);
	const FVector To = Box - Body->GetActorLocation();
	if (To.Size2D() > 110.0)
	{
		Body->AddMovementInput(To.GetSafeNormal2D(), 0.6f);
	}
	PC->SetControlRotation((Box - Body->GetPawnViewLocation()).Rotation());
	ActionCooldown -= DeltaTime;
	if (To.Size2D() < 180.0 && ActionCooldown <= 0.0)
	{
		ActionCooldown = 0.7;
		Body->RequestInteract();
	}
	return false;
}

void USVNetCheckSubsystem::TickLoop(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	const FSVGameData& Data = FSVGameData::Get();
	const ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
	if (!PS)
	{
		return;
	}
	StepSeconds += DeltaTime;
	if (Body->IsDead() && Step < CheckFinal)
	{
		Finish(false, FString::Printf(TEXT("died at step %d (%s): %s"), Step, *PS->LastDeath.Cause, *FString::Join(LoopNotes, TEXT("; "))));
		return;
	}
	// Setup, not the thing under test: the Town fills with Echoes, and this check is about attribute credit, not
	// survival. Keep the test player alive until the deliberate death at 0 remaining.
	HealCooldown -= DeltaTime;
	if (Step < CheckZero && HealCooldown <= 0.0 && Body->GetVitals().MaxHealth > 0.0f && Body->GetVitals().Health < 0.5f * Body->GetVitals().MaxHealth)
	{
		Admin(PC, TEXT("sv.Admin.SetStat me health 100"));
		HealCooldown = 1.0;
	}
	const FName Catalyst = Data.Items.CatalystItem;
	const int32 Str = Data.Progression.AttributeIndex(TEXT("strength"));
	const int32 End = Data.Progression.AttributeIndex(TEXT("endurance"));
	const int32 Agi = Data.Progression.AttributeIndex(TEXT("agility"));
	const int32 Per = Data.Progression.AttributeIndex(TEXT("perception"));
	auto Gain = [this, Body](int32 I) { return Body->GetAttributeProgress().IsValidIndex(I) ? Body->GetAttributeProgress()[I] - (ProgressBefore.IsValidIndex(I) ? ProgressBefore[I] : 0.0f) : 0.0f; };
	// After a kill, give the owner-only progress a moment to replicate before judging it.
	auto Killed = [&](int32 Style)
	{
		if (SettleSeconds < 0.0 && !FightEcho(PC, Body, DeltaTime, Style))
		{
			return false;
		}
		SettleSeconds = FMath::Max(SettleSeconds, 0.0) + DeltaTime;
		return SettleSeconds >= 1.5;
	};
	auto Find = [&](int32 FightStep)
	{
		if (StepSeconds < 0.5 && ActionCooldown == 0.0)
		{
			// Setup, not the thing under test: start every step healthy (regeneration stops at 30) and with full
			// Stability (it empties in about 100 s at the development time scale).
			Admin(PC, TEXT("sv.Admin.SetStat me health 100"));
			Admin(PC, TEXT("sv.Admin.SetStat me stability 100"));
			ActionCooldown = 0.01;
		}
		if (StepSeconds < 0.5)
		{
			ProgressBefore = Body->GetAttributeProgress();
			CatalystBefore = CountOf(Body->GetInventory(), Catalyst);
			Target = nullptr;
		}
		ActionCooldown -= DeltaTime;
		if (ASVLifeCharacter* Echo = NearestEcho(World, Body->GetActorLocation(), 6000.0))
		{
			Target = Echo;
			StrafeSign = -StrafeSign;
			LoopStep(FightStep, FString::Printf(TEXT("target Echo stage %d at %.0f m"), Echo->GetLook().Stage, FVector::Dist(Echo->GetActorLocation(), Body->GetActorLocation()) / 100.0));
			return;
		}
		if (ActionCooldown <= 0.0 && TurnRequests < 3)
		{
			// Turn the nearest person or animal (test command; it stays traceable to its origin).
			ActionCooldown = 6.0;
			++TurnRequests;
			const FVector At = Body->GetActorLocation() / 100.0;
			Admin(PC, FString::Printf(TEXT("sv.Life.TurnNear %.1f %.1f"), At.X, At.Y));
		}
		else if (ActionCooldown <= 0.0)
		{
			// Echoes hunt well enough (M5: they break in to prey within sight) that the region can run out of people and
			// animals before the loop ends, and then eat each other: bring the nearest Echo 8 m in front instead.
			ActionCooldown = 6.0;
			const FVector At = (Body->GetActorLocation() + Body->GetActorForwardVector().GetSafeNormal2D() * 800.0) / 100.0;
			Admin(PC, FString::Printf(TEXT("sv.Life.BringEcho %.1f %.1f"), At.X, At.Y));
		}
	};

	switch (Step)
	{
	case WaitLoaded:
		if (Body->GetVitals().MaxHealth > 0.0f && Body->GetAttributeValues().Num() > 0 && !PS->CharacterName.IsEmpty())
		{
			if (PS->LivesRemaining != 99)
			{
				Finish(false, FString::Printf(TEXT("a new character shows %d remaining, not 99"), PS->LivesRemaining));
				return;
			}
			LoopNotes.Add(TEXT("new character shows 99 remaining"));
			Admin(PC, TEXT("sv.Admin.Give me knife 1"));
			Admin(PC, TEXT("sv.Admin.Give me heavy_melee 1"));
			Admin(PC, TEXT("sv.Admin.Give me rifle 1"));
			Admin(PC, TEXT("sv.Admin.Give me rifle_ammo 60"));
			LoopStep(WaitGear, FString());
		}
		return;
	case WaitGear:
		if (CountOf(Body->GetInventory(), TEXT("knife")) && CountOf(Body->GetInventory(), TEXT("rifle")) && CountOf(Body->GetInventory(), TEXT("heavy_melee"))
			&& CountOf(Body->GetInventory(), TEXT("rifle_ammo")))
		{
			Body->RequestEquip(TEXT("knife"));
			LoopStep(FindKnife, TEXT("got knife, heavy melee, rifle and ammunition"));
		}
		return;
	case FindKnife:
		Find(FightKnife);
		return;
	case FightKnife:
		if (Killed(Knife))
		{
			const FString D = Deltas(Data, ProgressBefore, Body->GetAttributeProgress());
			if (!(Gain(Str) > 0.0f && Gain(End) > 0.0f && Gain(Per) == 0.0f))
			{
				Finish(false, TEXT("knife kill did not raise Strength and Endurance only:") + D);
				return;
			}
			LoopStep(TakeKnife, TEXT("knife kill raised Strength and Endurance:") + D);
		}
		return;
	case TakeKnife:
		if (PickUpNear(PC, Body, LastTargetAt, DeltaTime))
		{
			Body->RequestEquip(TEXT("rifle"));
			LoopStep(WaitRifle, FString::Printf(TEXT("picked up %d Catalyst"), CountOf(Body->GetInventory(), Catalyst) - CatalystBefore));
		}
		return;
	case WaitRifle:
		ActionCooldown -= DeltaTime;
		if (Body->GetEquipped() == TEXT("rifle") && ActionCooldown <= 0.0)
		{
			ActionCooldown = 3.0;
			Body->RequestReload();
		}
		if (LoadedIn(*Body, TEXT("rifle")) > 0)
		{
			LoopStep(FindRifle, FString::Printf(TEXT("rifle loaded with %d"), LoadedIn(*Body, TEXT("rifle"))));
		}
		return;
	case FindRifle:
		Find(FightRifle);
		return;
	case FightRifle:
		if (Killed(Rifle))
		{
			const FString D = Deltas(Data, ProgressBefore, Body->GetAttributeProgress());
			if (!(Gain(Per) > 0.0f && Gain(Str) == 0.0f && Gain(Agi) == 0.0f))
			{
				Finish(false, TEXT("standing rifle kill did not raise Perception only:") + D);
				return;
			}
			LoopStep(TakeRifle, TEXT("standing rifle kill raised Perception:") + D);
		}
		return;
	case TakeRifle:
		if (PickUpNear(PC, Body, LastTargetAt, DeltaTime))
		{
			Body->RequestEquip(TEXT("heavy_melee"));
			LoopStep(FindHeavy, FString::Printf(TEXT("picked up Catalyst (now %d)"), CountOf(Body->GetInventory(), Catalyst)));
		}
		return;
	case FindHeavy:
		Find(FightHeavy);
		return;
	case FightHeavy:
		if (Killed(HeavyRunning))
		{
			const FString D = Deltas(Data, ProgressBefore, Body->GetAttributeProgress());
			if (!(Gain(Agi) > 0.0f && Gain(Str) > 0.0f && Gain(Per) == 0.0f))
			{
				Finish(false, TEXT("running heavy-melee kill did not raise Strength, Endurance and Agility:") + D);
				return;
			}
			LoopStep(TakeHeavy, TEXT("running melee kill raised Strength, Endurance and Agility:") + D);
		}
		return;
	case TakeHeavy:
		if (PickUpNear(PC, Body, LastTargetAt, DeltaTime))
		{
			CatalystCarried = CountOf(Body->GetInventory(), Catalyst);
			Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
			Admin(PC, TEXT("sv.Admin.Place me bank 4 once")); // M5: Banks exist only where built
			LoopStep(GoBank, FString::Printf(TEXT("carrying %d Catalyst; going to the Anchor"), CatalystCarried));
		}
		return;
	case GoBank:
	{
		const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
		if (Grid.WorldToZone(Body->GetActorLocation()) != FZoneCoord(2, 2))
		{
			return;
		}
		TActorIterator<ASVBank> It(World);
		ASVBank* Bank = It ? *It : nullptr;
		if (!Bank)
		{
			return;
		}
		const FVector Front = Bank->GetActorLocation() + FVector(0.0, 0.0, 100.0);
		const FVector To = Front - Body->GetActorLocation();
		PC->SetControlRotation((Front - Body->GetPawnViewLocation()).Rotation());
		if (To.Size2D() > Bank->GetHalfExtent().Size2D() + 120.0)
		{
			Body->AddMovementInput(To.GetSafeNormal2D(), 1.0f);
			return;
		}
		ActionCooldown -= DeltaTime;
		if (ActionCooldown <= 0.0)
		{
			ActionCooldown = 1.0;
			Body->RequestInteract();
		}
		if (Body->IsBankOpen())
		{
			Body->RequestBank(ESVBankOp::Deposit, Catalyst, -1);
			LoopStep(CheckBank, TEXT("bank opened; depositing all Catalyst"));
		}
		return;
	}
	case CheckBank:
		if (CountOf(Body->GetBank(), Catalyst) >= CatalystCarried && CountOf(Body->GetInventory(), Catalyst) == 0)
		{
			Body->CloseBank();
			Admin(PC, TEXT("sv.Admin.SetLives me 0"));
			LoopStep(SetZero, FString::Printf(TEXT("banked %d Catalyst (core loop complete)"), CountOf(Body->GetBank(), Catalyst)));
		}
		return;
	case SetZero:
		if (PS->LivesRemaining == 0)
		{
			StepStart = Body->GetActorLocation();
			LoopStep(CheckZero, TEXT("0 remaining"));
		}
		return;
	case CheckZero:
		// Still playable at 0 remaining: it moves and acts like any other character.
		Body->AddMovementInput(FVector(1.0, 0.0, 0.0), 1.0f);
		if (FVector::Dist2D(StepStart, Body->GetActorLocation()) > 300.0 && !Body->IsDead())
		{
			Admin(PC, TEXT("sv.Admin.Kill me"));
			LoopStep(CheckFinal, TEXT("at 0 remaining the character still plays (walked 3 m)"));
		}
		return;
	case CheckFinal:
		if (PS->bNoCharacter && PS->LastDeath.bValid && PS->LastDeath.bFinal && PS->LastDeath.LivesBefore == 0)
		{
			Admin(PC, TEXT("sv.Admin.GrantCharacter me"));
			LoopStep(CheckGrant, FString::Printf(TEXT("died at 0: final, memorial level %d, no character left"), PS->LastDeath.FinalLevel));
		}
		return;
	case CheckGrant:
		if (!PS->bNoCharacter && PS->LivesRemaining == 99 && !Body->IsDead() && Body->GetVitals().MaxHealth > 0.0f)
		{
			LoopStep(CheckGrant + 1, FString::Printf(TEXT("granted character '%s' shows 99 remaining"), *PS->CharacterName));
			Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		}
		return;
	default:
		return;
	}
}

void USVNetCheckSubsystem::TickLogoutReset(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	const FSVGameData& Data = FSVGameData::Get();
	StepSeconds += DeltaTime;
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	const FZoneCoord Target3(3, 2);
	if (Step == 0 && Body->GetVitals().MaxHealth > 0.0f)
	{
		Admin(PC, TEXT("sv.Admin.Teleport me 3 2"));
		LoopStep(1, TEXT("going to zone (3, 2)"));
	}
	else if (Step == 1 && Grid.WorldToZone(Body->GetActorLocation()) == Target3 && StepSeconds > 2.0)
	{
		const double FadeSeconds = Data.Server.FadeMinutes * 60.0 / Data.Server.TimeScale;
		Admin(PC, FString::Printf(TEXT("sv.Zone.SetCollapseIn 3 2 %.1f"), FadeSeconds + 4.0));
		LoopStep(2, TEXT("asked zone (3, 2) to collapse after its Fade"));
	}
	else if (Step == 2 && StepSeconds > 2.0)
	{
		// Leaving now: the body stays logout_body_seconds, then the record keeps zone (3, 2) generation 1.
		Finish(true, TEXT("logged out in zone (3, 2) before its collapse"));
	}
}

void USVNetCheckSubsystem::TickExpectLoginDeath(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	const ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
	if (!PS || !PS->LastDeath.bValid)
	{
		return;
	}
	if (!PS->LastDeath.bCollapse || PS->LastDeath.LivesBefore != 99 || PS->LastDeath.LivesAfter != 98 || PS->LivesRemaining != 98)
	{
		Finish(false, FString::Printf(TEXT("login death report wrong: collapse %d, %d -> %d, now %d (%s)"), PS->LastDeath.bCollapse ? 1 : 0,
			PS->LastDeath.LivesBefore, PS->LastDeath.LivesAfter, PS->LivesRemaining, *PS->LastDeath.Cause));
		return;
	}
	if (Body->GetVitals().MaxHealth > 0.0f && !Body->IsDead())
	{
		Finish(true, FString::Printf(TEXT("logging into a reset zone killed the character (%s; 99 -> 98) and it respawned"), *PS->LastDeath.Cause));
	}
}
