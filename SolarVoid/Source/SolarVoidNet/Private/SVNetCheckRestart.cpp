// M4 restart check (Scripts/RunRestartTest.ps1). Two clients, A (netc0) and B (netc1), across three server runs:
//   setup  : A carries a knife and 1 Catalyst, banks 2, has alignment 120, groups with B and flags B with a hit in the Anchor;
//            then asks for a clean shutdown (sv.Admin.Shutdown).
//   verify : after the clean restart everything must be back; A then changes carried items and alignment and stays connected
//            until the server is killed (after an autosave).
//   final  : after the forced kill the changed state must be back (it was autosaved), with the bank, group and flag.

#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	const FString NameA = TEXT("netc0");
	const FString NameB = TEXT("netc1");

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

	bool HasFlagWith(const ASVCharacter& Body, const FString& Other)
	{
		return Body.GetPvpFlags().ContainsByPredicate([&](const FSVNetPvpFlag& F) { return F.Other == Other; });
	}
}

void USVNetCheckSubsystem::TickRestart(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	const FSVGameData& Data = FSVGameData::Get();
	const FName Catalyst = Data.Items.CatalystItem;
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	const bool bA = Body->GetCharacterName() == NameA;
	ASVCharacter* Other = Remote(World, Body, bA ? NameB : NameA);
	const FString OtherName = bA ? NameB : NameA;
	const FSVNetVitals& V = Body->GetVitals();
	if (V.MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty())
	{
		return;
	}
	const FString State = FString::Printf(TEXT("carried %d Catalyst, knife %d, bank %d Catalyst, alignment %.0f, group of %d, flag with %s: %s"),
		CountOf(Body->GetInventory(), Catalyst), CountOf(Body->GetInventory(), TEXT("knife")), CountOf(Body->GetBank(), Catalyst),
		Body->GetAlignment(), Body->GetGroup().Num(), *OtherName, HasFlagWith(*Body, OtherName) ? TEXT("yes") : TEXT("no"));
	auto Expect = [&](int32 Carried, int32 Banked, double Alignment) -> bool
	{
		return CountOf(Body->GetInventory(), Catalyst) == Carried && CountOf(Body->GetInventory(), TEXT("knife")) == 1 && CountOf(Body->GetBank(), Catalyst) == Banked
			&& FMath::Abs(Body->GetAlignment() - Alignment) < 0.5 && Body->GetGroup().Num() == 2 && HasFlagWith(*Body, OtherName);
	};

	if (RestartRole == TEXT("setup"))
	{
		if (!bA)
		{
			// B: into the Anchor, accept A's invite, stand still for the hit.
			if (Step == 0)
			{
				Admin(PC, TEXT("sv.Admin.Give me knife 1"));
				Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
				LoopStep(1, FString());
			}
			else if (Step == 1 && !Body->GetInvites().IsEmpty() && ActionCooldown <= 0.0)
			{
				ActionCooldown = 2.0;
				PC->ConsoleCommand(TEXT("SVAccept"));
			}
			if (Step == 1 && Body->GetGroup().Num() == 2 && HasFlagWith(*Body, NameA))
			{
				LoopStep(2, FString::Printf(TEXT("grouped with A and flagged by A: %s"), *State));
			}
			else if (Step == 2 && StepSeconds > 0.5) // before A's clean shutdown (3 s after A is done) disconnects B
			{
				Finish(true, FString::Join(LoopNotes, TEXT("; ")));
			}
			return;
		}
		switch (Step)
		{
		case 0:
			Admin(PC, TEXT("sv.Admin.Give me knife 1"));
			Admin(PC, FString::Printf(TEXT("sv.Admin.Give me %s 3"), *Catalyst.ToString()));
			Admin(PC, TEXT("sv.Admin.SetAlignment me 120"));
			Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
			// M5: Banks exist only where built. 12 m off, so it never stands between A and B (A's knife would hit it).
			Admin(PC, TEXT("sv.Admin.Place me bank 12 once"));
			LoopStep(1, FString());
			return;
		case 1: // Invite B by name once B is here.
			if (Other && StepSeconds > 4.0 && ActionCooldown <= 0.0)
			{
				ActionCooldown = 3.0;
				PC->ConsoleCommand(FString::Printf(TEXT("SVInvite %s"), *NameB));
			}
			if (Body->GetGroup().Num() == 2)
			{
				LoopStep(2, TEXT("grouped with B"));
			}
			return;
		case 2: // One knife hit on B in the Anchor: a flag, no damage.
			if (Body->GetEquipped() != TEXT("knife"))
			{
				if (ActionCooldown <= 0.0) { ActionCooldown = 1.0; Body->RequestEquip(TEXT("knife")); }
				return;
			}
			if (HasFlagWith(*Body, NameB))
			{
				LoopStep(3, TEXT("flagged to B"));
				return;
			}
			if (Other)
			{
				ActionCooldown += DeltaTime; // SwingAt counts its own cooldown down
				SwingAt(PC, Body, Other, DeltaTime);
			}
			return;
		case 3: // Bank 2 of the 3 Catalyst.
		{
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
			if (!Body->IsBankOpen())
			{
				if (ActionCooldown <= 0.0) { ActionCooldown = 1.0; Body->RequestInteract(); }
				return;
			}
			if (CheatIndex == 0)
			{
				CheatIndex = 1;
				Body->RequestBank(ESVBankOp::Deposit, Catalyst, 2);
			}
			if (CountOf(Body->GetBank(), Catalyst) == 2)
			{
				Body->CloseBank();
				LoopStep(4, FString::Printf(TEXT("banked 2 Catalyst; %s"), *State));
			}
			return;
		}
		case 4:
			if (StepSeconds < 0.1)
			{
				// Echo kills on the way add a little alignment: set it back to the exact value the restart must keep.
				Admin(PC, TEXT("sv.Admin.SetAlignment me 120"));
			}
			if (Expect(1, 2, 120.0))
			{
				Admin(PC, TEXT("sv.Admin.Shutdown 3"));
				Finish(true, FString::Printf(TEXT("%s; asked for a clean shutdown"), *FString::Join(LoopNotes, TEXT("; "))));
			}
			else if (StepSeconds > 10.0)
			{
				Finish(false, FString::Printf(TEXT("setup incomplete: %s"), *State));
			}
			return;
		default:
			return;
		}
	}

	// verify / final: wait for both players and the replicated state, then compare.
	const bool bFinal = RestartRole == TEXT("final");
	if (Step == 0)
	{
		if (!Other || StepSeconds < 6.0)
		{
			if (StepSeconds > 60.0) { Finish(false, FString::Printf(TEXT("the other player never appeared; %s"), *State)); }
			return;
		}
		const bool bOk = bA ? Expect(bFinal ? 5 : 1, 2, bFinal ? -300.0 : 120.0) : (Body->GetGroup().Num() == 2 && HasFlagWith(*Body, NameA));
		if (!bOk)
		{
			if (StepSeconds > 20.0)
			{
				Finish(false, FString::Printf(TEXT("after the %s restart: %s"), bFinal ? TEXT("forced") : TEXT("clean"), *State));
			}
			return;
		}
		LoopStep(1, FString::Printf(TEXT("after the %s restart: %s"), bFinal ? TEXT("forced") : TEXT("clean"), *State));
		if (bA)
		{
			Admin(PC, FString::Printf(TEXT("sv.Admin.Snapshot %s"), bFinal ? TEXT("after_kill") : TEXT("after_clean")));
		}
		return;
	}
	if (!bA || bFinal)
	{
		if (Step == 1 && StepSeconds > 3.0)
		{
			if (bFinal || !bA)
			{
				// B stays online in "verify" so the flag keeps both players online until the kill.
				if (bFinal)
				{
					Finish(true, FString::Join(LoopNotes, TEXT("; ")));
				}
				else
				{
					LoopStep(2, FString());
				}
			}
		}
		return;
	}
	// A in "verify": change the state, then stay connected; the script kills the server after the next autosave.
	if (Step == 1 && StepSeconds > 2.0)
	{
		Admin(PC, FString::Printf(TEXT("sv.Admin.Give me %s 4"), *Catalyst.ToString()));
		Admin(PC, TEXT("sv.Admin.SetAlignment me -300"));
		LoopStep(2, FString());
	}
	else if (Step == 2 && CountOf(Body->GetInventory(), Catalyst) == 5 && FMath::Abs(Body->GetAlignment() + 300.0) < 0.5)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: changes made, waiting for the server to be killed: %s"), *State);
		LoopStep(3, FString());
	}
}
