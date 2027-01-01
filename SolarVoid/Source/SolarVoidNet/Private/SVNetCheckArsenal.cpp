// M6.3 arsenal check (Scripts/RunArsenalTest.ps1, GAME_SPEC 7.3, 7.4, 8). One client outside the Anchor:
//   1-3  kills a Faint Echo with the bow, the pistol and the shotgun; each use wears the weapon;
//   4    Firearms grew from those hits; a pistol worn out does not fire ("broken");
//   5-10 the six M6.3 abilities: Blink moves the body, Brace cuts an admin hit, Pulse marks an Echo behind, Shove pushes
//        an Echo away, Overclock shortens a reload, Farsight moves the view while the body stays;
//   11   searching a loot box for the first time trains Scavenging.

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	const TCHAR* const ArsenalWeapons[] = { TEXT("bow"), TEXT("pistol"), TEXT("shotgun") };

	void ArsenalAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	double ArsenalNow(const UWorld* World)
	{
		const AGameStateBase* GS = World->GetGameState();
		return GS ? GS->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
	}

	const FSVNetItem* Carried(const ASVCharacter& Body, FName Item)
	{
		return Body.GetInventory().FindByPredicate([Item](const FSVNetItem& S) { return S.Item == Item; });
	}

	int32 CountOf(const ASVCharacter& Body, FName Item)
	{
		int32 N = 0;
		for (const FSVNetItem& S : Body.GetInventory())
		{
			N += S.Item == Item ? S.Count : 0;
		}
		return N;
	}

	double SkillOf(const ASVCharacter& Body, FName Skill)
	{
		const int32 I = FSVGameData::Get().Progression.Skills.Index(Skill);
		return Body.GetSkills().IsValidIndex(I) ? Body.GetSkills()[I] : 0.0;
	}

	int32 SlotOf(const ASVCharacter& Body, FName Ability)
	{
		return Body.GetAbilities().IndexOfByPredicate([Ability](const FSVNetAbility& A) { return A.Id == Ability; });
	}

	ASVLifeCharacter* NearestEcho(UWorld* World, const FVector& From, double MaxCm)
	{
		ASVLifeCharacter* Best = nullptr;
		double BestD = MaxCm;
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			const double D = FVector::Dist2D(It->GetActorLocation(), From);
			if (It->GetRecordId() != 0 && It->GetLook().Kind == uint8(ESVLifeKind::Echo) && D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}
}

void USVNetCheckSubsystem::TickArsenal(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	auto Fail = [&](const FString& Why)
	{
		Finish(false, FString::Printf(TEXT("arsenal step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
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
	const double Now = ArsenalNow(World);
	auto Next = [&](const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: arsenal step %d done: %s"), Step, *Note);
		Step += 1;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		Target = nullptr;
		ArsenalValue = 0.0;
		ArsenalSkill = 0.0;
		bHadStagesTarget = false;
	};
	auto Ahead = [&](double Metres)
	{
		const FVector F = Body->GetActorForwardVector().GetSafeNormal2D();
		return (Body->GetActorLocation() + F * Metres * 100.0) / 100.0;
	};
	auto Use = [&](const TCHAR* Ability)
	{
		const int32 Slot = SlotOf(*Body, Ability);
		if (Slot == INDEX_NONE)
		{
			Fail(FString::Printf(TEXT("no %s slot"), Ability));
			return;
		}
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: arsenal uses %s (slot %d)"), Ability, Slot);
		Body->RequestAbility(Slot);
	};
	// Stay alive and able: the check is about the tools, not about the fight.
	FightLogSeconds -= DeltaTime;
	if (Step > 0 && Step != 6 && FightLogSeconds <= 0.0 && (Body->GetVitals().Health < Body->GetVitals().MaxHealth * 0.6f || Body->GetVitals().Stability < 40.0f))
	{
		FightLogSeconds = 1.0;
		ArsenalAdmin(PC, FString::Printf(TEXT("sv.Admin.SetStat me health %.0f"), Body->GetVitals().MaxHealth));
		ArsenalAdmin(PC, TEXT("sv.Admin.SetStat me stability 100"));
	}
	if (StepSeconds > 90.0)
	{
		Fail(TEXT("took longer than 90 s"));
		return;
	}

	if (Step == 0)
	{
		if (StepSeconds > 3.0 && ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			for (const TCHAR* Give : { TEXT("bow 1"), TEXT("arrow 30"), TEXT("pistol 1"), TEXT("pistol_ammo 60"), TEXT("shotgun 1"), TEXT("shotgun_shells 20") })
			{
				ArsenalAdmin(PC, FString::Printf(TEXT("sv.Admin.Give me %s"), Give));
			}
			ArsenalAdmin(PC, TEXT("sv.Admin.SetAttribute me endurance 100"));
			for (const TCHAR* Ability : { TEXT("blink"), TEXT("brace"), TEXT("pulse"), TEXT("shove"), TEXT("overclock"), TEXT("farsight") })
			{
				ArsenalAdmin(PC, FString::Printf(TEXT("sv.Admin.GrantAbility me %s 1"), Ability));
			}
			ArsenalAdmin(PC, TEXT("sv.Admin.SetStat me stability 100"));
		}
		if (StepSeconds > 6.0)
		{
			if (Body->GetAbilities().Num() < 6 || !Carried(*Body, TEXT("shotgun")))
			{
				Fail(TEXT("the weapons or abilities never arrived"));
				return;
			}
			Next(TEXT("armed with a bow, a pistol and a shotgun; six abilities"));
		}
		return;
	}

	// 1-3: a kill with each new weapon.
	if (Step >= 1 && Step <= 3)
	{
		const FName Weapon = ArsenalWeapons[Step - 1];
		const FSVWeaponDef* Def = Data.Weapons.Find(Data.Items.Find(Weapon)->Weapon);
		if (ArsenalValue == 0.0 && StepSeconds > 0.5)
		{
			ArsenalValue = 1.0;
			Body->RequestEquip(Weapon);
			const FVector At = Ahead(9.0);
			ArsenalAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 1"), At.X, At.Y));
		}
		if (StepSeconds < 2.0)
		{
			return;
		}
		float HitAt = 0.0f;
		const FString& Hit = Body->GetHitText(HitAt);
		AActor* Echo = Target.Get();
		if (FMath::FloorToInt(StepSeconds / 5.0) != FMath::FloorToInt((StepSeconds - DeltaTime) / 5.0))
		{
			// Progress line every 5 s, so a stalled step says where it stalls.
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: arsenal step %d at %.0f s: target %s at %.1f m, equipped %s, speed %.0f, last hit '%s'"),
				Step, StepSeconds, Echo ? *Echo->GetName() : TEXT("none"), Echo ? FVector::Dist2D(Echo->GetActorLocation(), Body->GetActorLocation()) / 100.0 : -1.0,
				*Body->GetEquipped().ToString(), Body->GetVelocity().Size2D(), *Hit);
		}
		if (!Echo)
		{
			if (bHadStagesTarget && Hit == TEXT("Kill") && Now - HitAt < 3.0)
			{
				const FSVNetItem* Item = Carried(*Body, Weapon);
				if ((!Item || Item->Wear <= 0) && Now - HitAt < 2.5)
				{
					return; // the kill confirmation can arrive before the inventory that carries the wear
				}
				if (!Item || Item->MaxUses <= 0 || Item->Wear <= 0)
				{
					Fail(FString::Printf(TEXT("%s did not wear (wear %d of %d)"), *Weapon.ToString(), Item ? Item->Wear : -1, Item ? Item->MaxUses : -1));
					return;
				}
				Next(FString::Printf(TEXT("killed an Echo with the %s (wear %d of %d uses)"), *Weapon.ToString(), Item->Wear, Item->MaxUses));
				return;
			}
			bHadStagesTarget = false;
			Target = NearestEcho(World, Body->GetActorLocation(), 2500.0);
			return;
		}
		bHadStagesTarget = true;
		PC->SetControlRotation((Echo->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
		FHitResult Line;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SVArsenalSight), false, Body);
		if (World->LineTraceSingleByChannel(Line, Body->GetPawnViewLocation(), Echo->GetActorLocation(), ECC_Visibility, Params) && Line.GetActor() != Echo)
		{
			Body->AddMovementInput((Echo->GetActorLocation() - Body->GetActorLocation()).GetSafeNormal2D(), 1.0f);
			return;
		}
		if (FVector::Dist2D(Echo->GetActorLocation(), Body->GetActorLocation()) > Def->RangeM * 80.0)
		{
			Body->AddMovementInput((Echo->GetActorLocation() - Body->GetActorLocation()).GetSafeNormal2D(), 1.0f);
			return;
		}
		if (Body->GetEquipped() != Weapon)
		{
			if (ActionCooldown <= 0.0)
			{
				ActionCooldown = 1.0;
				Body->RequestEquip(Weapon);
			}
			return;
		}
		if (ActionCooldown > 0.0 || Body->GetVelocity().Size2D() > 15.0)
		{
			return;
		}
		const FSVNetItem* Item = Carried(*Body, Weapon);
		if (Def->Kind == ESVWeaponKind::Firearm && Item && Item->Loaded <= 0)
		{
			ActionCooldown = Def->ReloadS + 0.5;
			Body->RequestReload();
			return;
		}
		ActionCooldown = 1.0 / Def->RatePerS + 0.15;
		Body->RequestAttack();
		return;
	}

	switch (Step)
	{
	case 4:
	{
		// Skill from use, then a pistol worn out does not fire.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			const double Firearms = SkillOf(*Body, TEXT("firearms"));
			if (Firearms <= 0.0)
			{
				Fail(TEXT("Firearms did not grow from the bow, pistol and shotgun hits"));
				return;
			}
			LoopNotes.Add(FString::Printf(TEXT("Firearms %.2f after the kills"), Firearms));
			ArsenalAdmin(PC, TEXT("sv.Admin.SetWear me pistol 100000"));
			Body->RequestEquip(TEXT("pistol"));
		}
		const FSVNetItem* Pistol = Carried(*Body, TEXT("pistol"));
		if (StepSeconds > 1.5 && StepSeconds < 3.5 && ActionCooldown <= 0.0 && Pistol && Pistol->Wear >= Pistol->MaxUses)
		{
			if (ArsenalSkill == 0.0)
			{
				ArsenalSkill = Pistol->Loaded + 1.0;
			}
			ActionCooldown = 0.5;
			Body->RequestAttack();
		}
		if (StepSeconds > 4.5)
		{
			float HitAt = 0.0f;
			const FString& Notice = Body->GetHitText(HitAt);
			const int32 Before = int32(ArsenalSkill) - 1;
			if (!Pistol || Before < 0 || Pistol->Loaded != Before || !Notice.Contains(TEXT("broken")))
			{
				Fail(FString::Printf(TEXT("a broken pistol: rounds %d -> %d, notice '%s'"), Before, Pistol ? Pistol->Loaded : -1, *Notice));
				return;
			}
			ArsenalAdmin(PC, TEXT("sv.Admin.SetWear me pistol 0"));
			ArsenalSkill = 0.0;
			Next(FString::Printf(TEXT("a broken pistol does not fire (%d rounds kept, '%s')"), Before, *Notice));
		}
		break;
	}
	case 5:
	{
		// Blink: aim along an open line and go.
		if (ArsenalValue == 0.0 && StepSeconds > 1.0)
		{
			for (int32 Yaw = 0; Yaw < 360; Yaw += 30)
			{
				const FVector Dir = FRotator(0.0, Yaw, 0.0).Vector();
				FHitResult Hit;
				FCollisionQueryParams Params(SCENE_QUERY_STAT(SVArsenalBlink), false, Body);
				const FVector From = Body->GetActorLocation();
				if (!World->SweepSingleByChannel(Hit, From, From + Dir * 1400.0, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeSphere(45.0f), Params))
				{
					ArsenalValue = 1.0;
					PC->SetControlRotation(FRotator(0.0, Yaw, 0.0));
					ArsenalMark = From;
					break;
				}
			}
			if (ArsenalValue == 0.0)
			{
				ArsenalAdmin(PC, TEXT("sv.Admin.Teleport me 1 2"));
				StepSeconds = 0.0;
			}
		}
		if (ArsenalValue == 1.0 && StepSeconds > 1.5)
		{
			ArsenalValue = 2.0;
			Use(TEXT("blink"));
		}
		if (ArsenalValue == 2.0 && StepSeconds > 3.5)
		{
			const double Moved = FVector::Dist2D(Body->GetActorLocation(), ArsenalMark) / 100.0;
			if (Moved < 5.0)
			{
				Fail(FString::Printf(TEXT("Blink moved the body only %.1f m"), Moved));
				return;
			}
			Next(FString::Printf(TEXT("Blink moved the body %.1f m"), Moved));
		}
		break;
	}
	case 6:
	{
		// Brace: a 50 hit braced, then a 20 hit after it ends.
		const double Health = Body->GetVitals().Health;
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ArsenalAdmin(PC, FString::Printf(TEXT("sv.Admin.SetStat me health %.0f"), Body->GetVitals().MaxHealth));
			ArsenalAdmin(PC, TEXT("sv.Admin.SetStat me stability 100"));
		}
		if (ArsenalValue == 1.0 && StepSeconds > 1.0)
		{
			ArsenalValue = 2.0;
			Use(TEXT("brace"));
		}
		if (ArsenalValue == 2.0 && StepSeconds > 1.8)
		{
			ArsenalValue = 3.0;
			ArsenalSkill = Health;
			ArsenalAdmin(PC, TEXT("sv.Admin.Hurt me 50"));
		}
		if (ArsenalValue == 3.0 && StepSeconds > 2.8)
		{
			ArsenalValue = 4.0;
			const double Taken = ArsenalSkill - Health;
			if (Taken > 50.0 * (1.0 - 0.6) + 2.0 || Taken < 5.0)
			{
				Fail(FString::Printf(TEXT("braced, a 50 hit took %.1f Health (expected 10-22)"), Taken));
				return;
			}
			LoopNotes.Add(FString::Printf(TEXT("braced: a 50 hit took %.1f"), Taken));
		}
		if (ArsenalValue == 4.0 && StepSeconds > 9.0)
		{
			ArsenalValue = 5.0;
			ArsenalSkill = Health;
			ArsenalAdmin(PC, TEXT("sv.Admin.Hurt me 20"));
		}
		if (ArsenalValue == 5.0 && StepSeconds > 10.0)
		{
			const double Taken = ArsenalSkill - Health;
			if (Taken < 18.0)
			{
				Fail(FString::Printf(TEXT("after Brace ended a 20 hit took only %.1f"), Taken));
				return;
			}
			ArsenalAdmin(PC, FString::Printf(TEXT("sv.Admin.SetStat me health %.0f"), Body->GetVitals().MaxHealth));
			Next(FString::Printf(TEXT("after Brace a 20 hit took %.1f"), Taken));
		}
		break;
	}
	case 7:
	{
		// Pulse: an Echo 25 m behind is marked.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			const FVector At = Ahead(-25.0);
			ArsenalAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 1"), At.X, At.Y));
		}
		if (ArsenalValue == 1.0 && StepSeconds > 2.5)
		{
			ArsenalValue = 2.0;
			Use(TEXT("pulse"));
		}
		double Until = 0.0;
		const TArray<FVector_NetQuantize>& Marks = Body->GetPulseMarks(Until);
		if (ArsenalValue == 2.0 && Now < Until && !Marks.IsEmpty())
		{
			Next(FString::Printf(TEXT("Pulse marked %d Echo(es)"), Marks.Num()));
		}
		else if (StepSeconds > 8.0)
		{
			Fail(TEXT("Pulse marked nothing"));
		}
		break;
	}
	case 8:
	{
		// Shove: an Echo 2.5 m ahead is pushed away.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			const FVector At = Ahead(2.5);
			ArsenalAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 1"), At.X, At.Y));
		}
		AActor* Echo = Target.Get();
		if (!Echo && StepSeconds > 1.5)
		{
			Target = NearestEcho(World, Body->GetActorLocation(), 1200.0);
			Echo = Target.Get();
			ActionCooldown = 0.6;
		}
		if (!Echo)
		{
			if (StepSeconds > 10.0)
			{
				Fail(TEXT("no Echo close enough to shove"));
			}
			return;
		}
		const double Dist = FVector::Dist2D(Echo->GetActorLocation(), Body->GetActorLocation()) / 100.0;
		if (ArsenalValue == 1.0)
		{
			PC->SetControlRotation((Echo->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
			if (Dist > 2.5)
			{
				ActionCooldown = 0.4;
				return; // a Faint walks to the player; Shove reaches 4 m, so wait until it is well inside that
			}
			if (ActionCooldown > 0.0)
			{
				return; // the aim reaches the server with the moves, which can trail the ability request: hold it a moment first
			}
			ArsenalValue = 2.0;
			ArsenalMark = FVector(Dist, StepSeconds, 0.0);
			Use(TEXT("shove"));
			return;
		}
		// A body pooled away and reused elsewhere is not a push: only distances a push could reach count.
		if (Dist < 15.0)
		{
			ArsenalSkill = FMath::Max(ArsenalSkill, Dist);
		}
		if (StepSeconds - ArsenalMark.Y > 1.5)
		{
			const double Gained = ArsenalSkill - ArsenalMark.X;
			ArsenalSkill = 0.0;
			if (Gained < 1.5)
			{
				Fail(FString::Printf(TEXT("Shove moved the Echo only %.1f m away (from %.1f m)"), Gained, ArsenalMark.X));
				return;
			}
			Next(FString::Printf(TEXT("Shove pushed an Echo from %.1f m to %.1f m"), ArsenalMark.X, ArsenalMark.X + Gained));
		}
		break;
	}
	case 9:
	{
		// Overclock: a pistol reload is faster (pistol reload_s with the Firearms skill, divided by 1 + 40%).
		const FSVNetItem* Pistol = Carried(*Body, TEXT("pistol"));
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			Body->RequestEquip(TEXT("pistol"));
		}
		if (ArsenalValue == 1.0 && StepSeconds > 1.0)
		{
			ArsenalValue = 2.0;
			Body->RequestReload();
		}
		if (ArsenalValue == 2.0 && StepSeconds > 4.0)
		{
			ArsenalValue = 3.0;
			PC->SetControlRotation(FRotator(-30.0, PC->GetControlRotation().Yaw, 0.0));
			Body->RequestAttack();
		}
		if (ArsenalValue == 3.0 && StepSeconds > 4.8)
		{
			ArsenalValue = 4.0;
			Use(TEXT("overclock"));
		}
		if (ArsenalValue == 4.0 && StepSeconds > 5.6)
		{
			ArsenalValue = 5.0;
			ArsenalSkill = Now;
			Body->RequestReload();
		}
		if (ArsenalValue == 5.0 && Body->GetReloadUntil() > ArsenalSkill)
		{
			const double Took = Body->GetReloadUntil() - ArsenalSkill;
			const double Plain = Data.Weapons.Find(TEXT("pistol"))->ReloadS;
			ArsenalSkill = 0.0;
			if (Took > Plain / 1.3 || Took < 0.2)
			{
				Fail(FString::Printf(TEXT("an Overclocked pistol reload took %.2f s (plain %.2f s)"), Took, Plain));
				return;
			}
			Next(FString::Printf(TEXT("Overclock: a pistol reload took %.2f s (plain %.1f s)"), Took, Plain));
		}
		else if (ArsenalValue == 5.0 && StepSeconds > 9.0)
		{
			Fail(FString::Printf(TEXT("the Overclocked reload never started (rounds %d)"), Pistol ? Pistol->Loaded : -1));
		}
		break;
	}
	case 10:
	{
		// Farsight: the view goes ahead while the body stays; afterwards the body walks again.
		// First the body walks a little (so a stuck body is not blamed on Farsight).
		// The gunfire so far draws Echoes in, and a pack around the body hems it in: go to the next zone first.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 0.5;
			ArsenalAdmin(PC, TEXT("sv.Admin.Teleport me 0 2"));
		}
		if (ArsenalValue == 0.5 && StepSeconds > 3.0)
		{
			ArsenalValue = 0.6;
			ArsenalMark = Body->GetActorLocation();
		}
		if (ArsenalValue == 0.6 && StepSeconds < 4.5)
		{
			Body->AddMovementInput(Body->GetActorForwardVector(), 1.0f);
		}
		if (ArsenalValue == 0.6 && StepSeconds > 5.0)
		{
			const double Walked = FVector::Dist2D(Body->GetActorLocation(), ArsenalMark) / 100.0;
			if (Walked < 0.5)
			{
				Fail(FString::Printf(TEXT("before Farsight the body could not walk (%.2f m)"), Walked));
				return;
			}
			LoopNotes.Add(FString::Printf(TEXT("before Farsight the body walked %.1f m"), Walked));
			ArsenalValue = 1.0;
			ArsenalMark = Body->GetActorLocation();
			PC->SetControlRotation(FRotator(0.0, PC->GetControlRotation().Yaw, 0.0));
			Use(TEXT("farsight"));
		}
		if (ArsenalValue == 1.0 && Body->IsFarsightActive())
		{
			Body->AddMovementInput(Body->GetActorForwardVector(), 1.0f);
			if (StepSeconds > 8.5)
			{
				ArsenalValue = 2.0;
				const double View = FVector::Dist(Body->GetFarsightView(), Body->GetPawnViewLocation()) / 100.0;
				const double Moved = FVector::Dist2D(Body->GetActorLocation(), ArsenalMark) / 100.0;
				if (View < 5.0 || Moved > 0.5)
				{
					Fail(FString::Printf(TEXT("Farsight: view %.1f m from the body, body moved %.1f m"), View, Moved));
					return;
				}
				LoopNotes.Add(FString::Printf(TEXT("Farsight: the view went %.1f m, the body moved %.2f m"), View, Moved));
			}
		}
		else if (ArsenalValue == 1.0 && StepSeconds > 7.0)
		{
			Fail(TEXT("Farsight never started"));
			return;
		}
		// The client's estimate of server time can run a little ahead: start walking a second after Farsight ends here.
		if (ArsenalValue == 2.0 && !Body->IsFarsightActive())
		{
			ArsenalValue = 3.0;
			ArsenalSkill = StepSeconds;
		}
		if (ArsenalValue == 3.0 && StepSeconds - ArsenalSkill > 1.0)
		{
			ArsenalValue = 4.0;
			ArsenalMark = Body->GetActorLocation();
			ArsenalSkill = StepSeconds;
			// Walk where the body has room (a low prop can block the body where the view went over it).
			for (int32 Yaw = 0; Yaw < 360; Yaw += 30)
			{
				const FVector Dir = FRotator(0.0, Yaw, 0.0).Vector();
				FHitResult Hit;
				FCollisionQueryParams Params(SCENE_QUERY_STAT(SVArsenalWalk), false, Body);
				const FVector From = Body->GetActorLocation() + FVector(0.0, 0.0, 50.0);
				if (!World->SweepSingleByChannel(Hit, From, From + Dir * 400.0, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeSphere(45.0f), Params))
				{
					ArsenalWalkDir = Dir;
					break;
				}
			}
		}
		if (ArsenalValue == 4.0)
		{
			Body->AddMovementInput(ArsenalWalkDir, 1.0f);
			if (StepSeconds - ArsenalSkill > 2.0)
			{
				const double Moved = FVector::Dist2D(Body->GetActorLocation(), ArsenalMark) / 100.0;
				ArsenalSkill = 0.0;
				if (Moved < 0.5)
				{
					const UCharacterMovementComponent* Move = Body->GetCharacterMovement();
					Fail(FString::Printf(TEXT("after Farsight the body cannot move (%.2f m; speed %.0f, max %.0f, mode %d, input %s, farsight %d)"), Moved, Body->GetVelocity().Size(),
						Move->MaxWalkSpeed, int32(Move->MovementMode), *Move->GetLastInputVector().ToCompactString(), Body->IsFarsightActive() ? 1 : 0));
					return;
				}
				Next(FString::Printf(TEXT("after Farsight the body walks again (%.1f m)"), Moved));
			}
		}
		break;
	}
	case 11:
	{
		// Scavenging: walk to the nearest loot box and search it (the first search of a box trains Scavenging).
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ArsenalSkill = SkillOf(*Body, TEXT("scavenging"));
			ArsenalAdmin(PC, TEXT("sv.Admin.GoToLoot me"));
		}
		if (ArsenalValue == 1.0 && StepSeconds > 2.0)
		{
			ASVLootContainer* Box = Cast<ASVLootContainer>(Target.Get());
			if (!Box)
			{
				double BestD = 6000.0;
				for (TActorIterator<ASVLootContainer> It(World); It; ++It)
				{
					const double D = FVector::Dist(It->GetActorLocation(), Body->GetActorLocation());
					if (It->GetObjectKind() == TEXT("loot_box") && D < BestD)
					{
						BestD = D;
						Box = *It;
					}
				}
				Target = Box;
				if (!Box)
				{
					Fail(FString::Printf(TEXT("no loot box within 60 m of the client (body %s)"), *(Body->GetActorLocation() / 100.0).ToCompactString()));
					return;
				}
			}
			const FVector Aim = Box->GetActorLocation() + FVector(0.0, 0.0, 12.0);
			const FVector To = Aim - Body->GetActorLocation();
			PC->SetControlRotation((Aim - Body->GetPawnViewLocation()).Rotation());
			if (To.Size2D() > 110.0)
			{
				Body->AddMovementInput(To.GetSafeNormal2D(), 0.6f);
			}
			else if (Body->GetVelocity().Size2D() < 15.0)
			{
				ArsenalValue = 2.0;
				ArsenalMark = FVector(StepSeconds, 0.0, 0.0);
				Body->ServerInteract(Box);
			}
		}
		if (ArsenalValue == 2.0 && StepSeconds - ArsenalMark.X > 2.5)
		{
			const double After = SkillOf(*Body, TEXT("scavenging"));
			if (After <= ArsenalSkill)
			{
				Fail(FString::Printf(TEXT("Scavenging did not grow (%.2f -> %.2f)"), ArsenalSkill, After));
				return;
			}
			Next(FString::Printf(TEXT("searching a loot box raised Scavenging %.2f -> %.2f"), ArsenalSkill, After));
		}
		break;
	}
	default:
		bPassed = true;
		Finish(true, TEXT("weapons, durability, abilities and skills: ") + FString::Join(LoopNotes, TEXT("; ")));
		break;
	}
}
