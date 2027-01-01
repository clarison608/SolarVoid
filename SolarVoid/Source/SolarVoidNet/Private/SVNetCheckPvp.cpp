// M4 networked check of the Anchor PvP rules (GAME_SPEC 10.1), driven from three real clients (Scripts/RunNetTest.ps1 -Pvp).
// Roles: A (netc0) attacks B (netc1) and later C (netc2); B answers A and kills A; C attacks B once and is never in a fight.
// Every attack is a real knife swing through the request the left mouse button sends. The script checks the server log too.

#include "SVCueSubsystem.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerState.h"
#include "SolarVoidNetLog.h"

namespace
{
	/** M6.8: how often this client heard the pvp_on cue; -1 once PvP has been on for 5 s without it. */
	int32 PvpCueHeard(UWorld* World, double& SeenAt)
	{
		const USVCueSubsystem* Cues = World->GetSubsystem<USVCueSubsystem>();
		const int32 Heard = Cues ? Cues->TimesPlayed(SolarVoid::Cues::PvpOn) : 0;
		const double Now = World->GetTimeSeconds();
		if (SeenAt < 0.0)
		{
			SeenAt = Now;
		}
		return Heard > 0 ? Heard : (Now - SeenAt > 5.0 ? -1 : 0);
	}
	const FString NameA = TEXT("netc0");
	const FString NameB = TEXT("netc1");
	const FString NameC = TEXT("netc2");

	void Admin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	const FSVNetPvpFlag* FlagWith(const ASVCharacter& Body, const FString& Other)
	{
		return Body.GetPvpFlags().FindByPredicate([&](const FSVNetPvpFlag& F) { return F.Other == Other; });
	}

	ASVCharacter* Remote(UWorld* World, const ASVCharacter* Me, const FString& Name)
	{
		for (TActorIterator<ASVCharacter> It(World); It; ++It)
		{
			if (*It != Me && It->GetCharacterName() == Name && !It->IsDead())
			{
				return *It;
			}
		}
		return nullptr;
	}
}

bool USVNetCheckSubsystem::SwingAt(APlayerController* PC, ASVCharacter* Body, ASVCharacter* Other, float DeltaTime)
{
	if (!Other)
	{
		return false;
	}
	const FVector To = Other->GetActorLocation() - Body->GetActorLocation();
	PC->SetControlRotation((Other->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
	Body->SetSprinting(false);
	if (To.Size2D() > 95.0)
	{
		// Close in, so nothing wandering past (people, Echoes) fits between the knife and the target.
		Body->AddMovementInput(To.GetSafeNormal2D(), To.Size2D() > 400.0 ? 1.0f : 0.4f);
		return false;
	}
	if (To.Size2D() < 60.0 || FMath::Abs(To.Z) > 80.0)
	{
		// Standing on (or under) the other player after a teleport to the same spot: step aside first.
		Body->AddMovementInput(To.Size2D() > 1.0 ? -To.GetSafeNormal2D() : FVector(1.0, 0.0, 0.0), 0.6f);
		return false;
	}
	// A third player in the knife's path (within 60 degrees of the target and no farther than it) would take the swing:
	// the known PvP failure (KNOWN_ISSUES #2) was C's swing at B landing on A, standing 68 cm away beside B. Step away first.
	for (TActorIterator<ASVCharacter> It(GetWorld()); It; ++It)
	{
		if (*It == Body || *It == Other || It->IsDead())
		{
			continue;
		}
		const FVector ToBystander = It->GetActorLocation() - Body->GetActorLocation();
		if (ToBystander.Size2D() < To.Size2D() + 60.0 && FVector::DotProduct(ToBystander.GetSafeNormal2D(), To.GetSafeNormal2D()) > 0.5)
		{
			const FVector Side = FVector::CrossProduct(To.GetSafeNormal2D(), FVector::UpVector);
			Body->AddMovementInput(FVector::DotProduct(Side, ToBystander) > 0.0 ? -Side : Side, 0.6f);
			return false;
		}
	}
	SwingLog -= DeltaTime;
	if (SwingLog <= 0.0)
	{
		SwingLog = 5.0;
		FString All;
		for (TActorIterator<ASVCharacter> It(GetWorld()); It; ++It)
		{
			const APlayerState* OtherPS = It->GetPlayerState();
			const UObject* OtherBase = It->GetMovementBaseObject();
			All += FString::Printf(TEXT(" [%s ps=%s name=%s at %s role=%d dead=%d on %s rep %s]"), *It->GetName(), OtherPS ? *OtherPS->GetName() : TEXT("none"),
				*It->GetCharacterName(), *It->GetActorLocation().ToCompactString(), int32(It->GetLocalRole()), It->IsDead() ? 1 : 0,
				OtherBase ? *OtherBase->GetFullName() : TEXT("nothing"), *It->GetReplicatedMovement().Location.ToCompactString());
		}
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: swinging at %s (%s) from %.0f cm (height difference %.0f cm); me %s at %s; characters:%s"), *Other->GetCharacterName(),
			*Other->GetName(), To.Size2D(), To.Z, *Body->GetName(), *Body->GetActorLocation().ToCompactString(), *All);
	}
	if (SidestepSeconds > 0.0)
	{
		// Something static may block the knife (it stops at the first wall or crate): circle the target to find a clear line.
		SidestepSeconds -= DeltaTime;
		Body->AddMovementInput(FVector::CrossProduct(FVector::UpVector, To.GetSafeNormal2D()), 0.6f);
		return false;
	}
	ActionCooldown -= DeltaTime;
	if (ActionCooldown <= 0.0)
	{
		ActionCooldown = 0.8;
		Body->RequestAttack();
		if (++SwingsSinceSidestep >= 4)
		{
			SwingsSinceSidestep = 0;
			SidestepSeconds = 1.2;
		}
		return true;
	}
	return false;
}

void USVNetCheckSubsystem::TickPvp(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	const FSVNetVitals& V = Body->GetVitals();
	ASVCharacter* A = Remote(World, Body, NameA);
	ASVCharacter* B = Remote(World, Body, NameB);
	ASVCharacter* C = Remote(World, Body, NameC);
	auto Fail = [&](const FString& Why) { Finish(false, FString::Printf(TEXT("%s (role %s): %s"), *Why, *PvpRole, *FString::Join(LoopNotes, TEXT("; ")))); };
	auto FullHealth = [&]() { return V.MaxHealth > 0.0f && V.Health >= V.MaxHealth - 0.5f; };

	// Setup, the same for every role: a knife in hand, in the Anchor, full health.
	if (Step == 0)
	{
		if (V.MaxHealth <= 0.0f)
		{
			return;
		}
		Admin(PC, TEXT("sv.Admin.Give me knife 1"));
		Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
		LoopStep(1, TEXT("in the Anchor with a knife"));
		return;
	}
	if (Step == 1)
	{
		if (StepSeconds > 1.0 && Body->GetEquipped() != TEXT("knife"))
		{
			Body->RequestEquip(TEXT("knife"));
		}
		const bool bAllHere = (PvpRole == TEXT("A") || A) && (PvpRole == TEXT("B") || B) && (PvpRole == TEXT("C") || C);
		if (bAllHere && Body->GetEquipped() == TEXT("knife") && StepSeconds > 6.0)
		{
			Admin(PC, TEXT("sv.Admin.SetStat me health 100"));
			LoopStep(2, TEXT("all three players in the Anchor"));
		}
		return;
	}

	if (PvpRole == TEXT("A"))
	{
		switch (Step)
		{
		case 2: // 1. A attacks B: no damage, A is flagged to B.
			SwingAt(PC, Body, B, DeltaTime);
			if (const FSVNetPvpFlag* F = FlagWith(*Body, NameB); F && F->bOutgoing && !F->bCombat)
			{
				LoopStep(3, FString::Printf(TEXT("hit B: flagged to B (%.0f s), no fight"), F->SecondsLeft));
			}
			break;
		case 3: // 4. A cannot force the fight: more hits only restart the timer.
			SwingAt(PC, Body, B, DeltaTime);
			if (const FSVNetPvpFlag* F = FlagWith(*Body, NameB); F && F->bCombat)
			{
				Fail(TEXT("A's own hits started a fight"));
			}
			else if (StepSeconds > 5.0)
			{
				LoopStep(4, TEXT("5 s of further hits on B started nothing"));
			}
			break;
		case 4: // 3. B answers: PvP on between A and B.
			if (const FSVNetPvpFlag* F = FlagWith(*Body, NameB); F && F->bCombat)
			{
				const int32 Heard = PvpCueHeard(World, PvpOnSeenAt);
				if (Heard > 0) { LoopStep(5, FString::Printf(TEXT("B answered: PvP ON with B (and the PvP alarm cue heard %d time(s))"), Heard)); }
				else if (Heard < 0) { Fail(TEXT("PvP turned on but the pvp_on cue never arrived (GAME_SPEC 10.1: tell them by sound too)")); }
			}
			break;
		case 5: // A third player is never affected: A's hit on C only flags A to C.
			SwingAt(PC, Body, C, DeltaTime);
			if (const FSVNetPvpFlag* F = FlagWith(*Body, NameC); F && F->bOutgoing && !F->bCombat)
			{
				LoopStep(6, TEXT("hit C: flagged to C, no fight with C"));
			}
			break;
		case 6: // 5. Step away from C, then stand still; B kills A. The death ends every flag.
			if (C && !Body->IsDead() && FVector::Dist2D(C->GetActorLocation(), Body->GetActorLocation()) < 800.0)
			{
				Body->AddMovementInput((Body->GetActorLocation() - C->GetActorLocation()).GetSafeNormal2D(), 1.0f);
			}
			if (Body->IsDead())
			{
				const ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
				const FString Cause = PS && PS->LastDeath.bValid ? PS->LastDeath.Cause : FString();
				if (Cause.IsEmpty() && SettleSeconds < 5.0)
				{
					// The death report replicates a little after the body dies.
					SettleSeconds = FMath::Max(SettleSeconds, 0.0) + DeltaTime;
					return;
				}
				if (!Cause.Contains(NameB))
				{
					Fail(FString::Printf(TEXT("death report does not name B: '%s'"), *Cause));
					return;
				}
				LoopStep(7, FString::Printf(TEXT("killed by B in the fight (%s)"), *Cause));
				PC->ConsoleCommand(TEXT("SVRespawn"));
			}
			else if (StepSeconds > 90.0)
			{
				Fail(TEXT("B never killed A"));
			}
			break;
		case 7: // Respawned: no flag survived the death.
			if (!Body->IsDead() && V.MaxHealth > 0.0f && StepSeconds > 3.0)
			{
				if (!Body->GetPvpFlags().IsEmpty())
				{
					Fail(TEXT("flags survived the death of A"));
					return;
				}
				Finish(true, FString::Printf(TEXT("%s; respawned with no flags"), *FString::Join(LoopNotes, TEXT("; "))));
			}
			else if (Body->IsDead() && StepSeconds > 4.0)
			{
				StepSeconds = 0.0;
				PC->ConsoleCommand(TEXT("SVRespawn"));
			}
			break;
		default:
			break;
		}
		return;
	}

	if (PvpRole == TEXT("B"))
	{
		switch (Step)
		{
		case 2: // A's attack flags A to B and does no damage.
			if (const FSVNetPvpFlag* F = FlagWith(*Body, NameA); F && !F->bOutgoing && !F->bCombat)
			{
				LoopStep(3, TEXT("A attacked: A is flagged to B"));
			}
			break;
		case 3: // Let A keep swinging for a while: still no damage, no fight.
			if (!FullHealth())
			{
				Fail(FString::Printf(TEXT("A's hits hurt B before any fight (health %.1f)"), V.Health));
			}
			else if (StepSeconds > 6.0)
			{
				LoopStep(4, TEXT("6 s of A's hits: no damage to B, no fight"));
			}
			break;
		case 4: // 3. B answers A: that hit does no damage; PvP turns on.
			SwingAt(PC, Body, A, DeltaTime);
			if (const FSVNetPvpFlag* F = FlagWith(*Body, NameA); F && F->bCombat)
			{
				const int32 Heard = PvpCueHeard(World, PvpOnSeenAt);
				if (Heard > 0) { LoopStep(5, FString::Printf(TEXT("answered A: PvP ON with A (and the PvP alarm cue heard %d time(s))"), Heard)); }
				else if (Heard < 0) { Fail(TEXT("PvP turned on but the pvp_on cue never arrived (GAME_SPEC 10.1: tell them by sound too)")); }
			}
			break;
		case 5: // Later hits do damage: B kills A.
			if (!A)
			{
				LoopStep(6, TEXT("killed A with later hits"));
			}
			else if (StepSeconds > 8.0 && (!C || FVector::Dist2D(C->GetActorLocation(), A->GetActorLocation()) > 500.0))
			{
				// Let A hit C first, and never swing while C is close to A (a knife hits whoever is in front).
				SwingAt(PC, Body, A, DeltaTime);
			}
			break;
		case 6: // The death ended the flag with A.
			if (!FlagWith(*Body, NameA))
			{
				LoopStep(7, TEXT("A's death ended the flag"));
			}
			else if (StepSeconds > 5.0)
			{
				Fail(TEXT("the flag with A outlived A's death"));
			}
			break;
		case 7: // C's flag on B ends after pvp_flag_seconds (scaled); B never answered C.
			if (FlagWith(*Body, NameC))
			{
				bSawFlagFromC = true;
			}
			else if (bSawFlagFromC)
			{
				Finish(true, FString::Printf(TEXT("%s; C's flag on B ended by time"), *FString::Join(LoopNotes, TEXT("; "))));
			}
			else if (StepSeconds > 30.0)
			{
				Fail(TEXT("never saw C's flag on B"));
			}
			break;
		default:
			break;
		}
		return;
	}

	// C: attacks B once (flagged, no fight), is hit by A (flagged, no damage), never fights anyone.
	if (FlagWith(*Body, NameA) && FlagWith(*Body, NameA)->bCombat || FlagWith(*Body, NameB) && FlagWith(*Body, NameB)->bCombat)
	{
		Fail(TEXT("C ended up in a fight"));
		return;
	}
	switch (Step)
	{
	case 2:
		if (StepSeconds < 3.0)
		{
			return;
		}
		SwingAt(PC, Body, B, DeltaTime);
		if (const FSVNetPvpFlag* F = FlagWith(*Body, NameB); F && F->bOutgoing)
		{
			LoopStep(3, TEXT("hit B: flagged to B, no damage, no fight"));
		}
		break;
	case 3: // Step well away from B (so B's swings at A cannot catch C) and wait for A's hit.
		if (B && FVector::Dist2D(B->GetActorLocation(), Body->GetActorLocation()) < 800.0)
		{
			Body->AddMovementInput((Body->GetActorLocation() - B->GetActorLocation()).GetSafeNormal2D(), 1.0f);
		}
		if (const FSVNetPvpFlag* F = FlagWith(*Body, NameA); F && !F->bOutgoing)
		{
			LoopStep(4, TEXT("A hit C: A flagged to C"));
		}
		break;
	case 4:
		if (!FullHealth())
		{
			Fail(FString::Printf(TEXT("C was hurt (health %.1f)"), V.Health));
		}
		else if (!FlagWith(*Body, NameA))
		{
			LoopStep(5, TEXT("A's death ended A's flag on C"));
		}
		break;
	case 5:
		if (!FlagWith(*Body, NameB))
		{
			Finish(true, FString::Printf(TEXT("%s; C's flag on B ended by time; C was never hurt and never in a fight"), *FString::Join(LoopNotes, TEXT("; "))));
		}
		break;
	default:
		break;
	}
}
