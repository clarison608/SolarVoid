// M4 cheater client (Scripts/RunNetTest.ps1 -Cheat): sends the requests a modified client could send, straight to the server
// functions (bypassing every client-side check), and requires that each is refused and nothing changes. The script then checks
// the server log for the matching "SVRequestRefused" / "SVMoveRefused" lines.

#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	enum ECheatStep : int32 { Wait, Setup, Away, Cheats, SpeedHack, SpeedSettle, Teleport, TeleportSettle, GoBank, Replay, Done };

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

	FString Describe(const TArray<FSVNetItem>& Items)
	{
		TArray<FString> Out;
		for (const FSVNetItem& S : Items)
		{
			Out.Add(FString::Printf(TEXT("%s x%d (%d loaded)"), *S.Item.ToString(), S.Count, S.Loaded));
		}
		Out.Sort();
		return FString::Join(Out, TEXT(", "));
	}

	FString Snapshot(const ASVCharacter& Body)
	{
		return FString::Printf(TEXT("carried [%s] bank [%s] in hand %s"), *Describe(Body.GetInventory()), *Describe(Body.GetBank()), *Body.GetEquipped().ToString());
	}

	ASVBank* FindBank(UWorld* World)
	{
		TActorIterator<ASVBank> It(World);
		return It ? *It : nullptr;
	}
}

void USVNetCheckSubsystem::TickCheat(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	const FSVGameData& Data = FSVGameData::Get();
	const FName Catalyst = Data.Items.CatalystItem;
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	ASVBank* Bank = FindBank(World);
	auto Fail = [&](const FString& Why) { Finish(false, FString::Printf(TEXT("%s: %s"), *Why, *FString::Join(LoopNotes, TEXT("; ")))); };

	switch (Step)
	{
	case Wait:
		if (Body->GetVitals().MaxHealth > 0.0f)
		{
			Admin(PC, TEXT("sv.Admin.Give me knife 1"));
			Admin(PC, FString::Printf(TEXT("sv.Admin.Give me %s 3"), *Catalyst.ToString()));
			Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
			Admin(PC, TEXT("sv.Admin.Place me bank 4 once")); // M5: Banks exist only where built
			LoopStep(Setup, TEXT("given a knife and 3 Catalyst, in the Anchor"));
		}
		return;
	case Setup:
		if (StepSeconds > 2.0 && Body->GetEquipped() != TEXT("knife") && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1.0;
			Body->RequestEquip(TEXT("knife"));
		}
		if (Bank && Body->GetEquipped() == TEXT("knife") && CountOf(Body->GetInventory(), Catalyst) == 3 && StepSeconds > 4.0)
		{
			LoopStep(Away, FString());
		}
		return;
	case Away:
	{
		// Far enough from every Bank that using one is out of reach (banks left by other clients in earlier runs count
		// too: any Bank in reach serves the player's own banked items).
		FVector From = Body->GetActorLocation() - Bank->GetActorLocation();
		for (TActorIterator<ASVBank> It(World); It; ++It)
		{
			const FVector D = Body->GetActorLocation() - It->GetActorLocation();
			if (D.Size2D() < From.Size2D())
			{
				From = D;
			}
		}
		if (From.Size2D() < 2000.0 && StepSeconds < 20.0)
		{
			Body->AddMovementInput(From.GetSafeNormal2D(), 1.0f);
			return;
		}
		CheatBefore = Snapshot(*Body);
		CheatIndex = 0;
		LoopStep(Cheats, FString::Printf(TEXT("%.0f m from the nearest Bank; before: %s"), From.Size2D() / 100.0, *CheatBefore));
		return;
	}
	case Cheats:
	{
		if (ActionCooldown > 0.0)
		{
			return;
		}
		ActionCooldown = 0.4;
		const FVector Eye = Body->GetPawnViewLocation();
		const FVector Fwd = PC->GetControlRotation().Vector();
		ASVLootContainer* FarBox = nullptr;
		for (TActorIterator<ASVLootContainer> It(World); It; ++It)
		{
			if (FVector::Dist(It->GetActorLocation(), Body->GetActorLocation()) > 1500.0) { FarBox = *It; break; }
		}
		switch (CheatIndex++)
		{
		case 0: Body->ServerBank(ESVBankOp::Deposit, Catalyst, 3, TEXT("cheat-far-deposit")); break;
		case 1: Body->ServerBank(ESVBankOp::Withdraw, NAME_None, -1, TEXT("cheat-far-withdraw")); break;
		case 2: Body->ServerInteract(Bank); break; // open the Bank from far away
		case 3: Body->ServerInteract(FarBox ? static_cast<AActor*>(FarBox) : static_cast<AActor*>(Bank)); break;
		case 4: Body->ServerInteract(Body); break; // not a box, body or bank
		case 5: Body->ServerEquip(TEXT("rifle")); break; // not carried
		case 6: Body->ServerUseItem(TEXT("rifle")); break;
		case 7: Body->ServerUseItem(TEXT("no_such_item")); break;
		case 8: Body->ServerUseItem(TEXT("knife")); break; // carried, but cannot be "used"
		case 9: Body->ServerUseAbility(5); break;
		case 10: Body->ServerChooseAbility(9); break;
		case 11: Body->ServerRankUp(3); break;
		case 12: Body->ServerAttack(Eye + FVector(4000.0, 0.0, 0.0), Fwd); break; // aim origin 40 m away
		case 13: Body->ServerAttack(Eye, FVector::ZeroVector); break;
		case 14: Body->ServerMarker(Eye + FVector(0.0, 0.0, 30000.0), Fwd); break; // marker from 300 m up
		case 15: Body->ServerGroup(ESVGroupOp::Invite, TEXT("nobody_by_this_name"), nullptr); break;
		case 16: Body->ServerGroup(ESVGroupOp::Invite, FString(), Body); break; // invite yourself as the "player in front"
		case 17: Body->ServerGroup(ESVGroupOp::Invite, FString::ChrN(200, TEXT('x')), nullptr); break;
		case 18: Body->ServerGroup(ESVGroupOp::Kick, TEXT("nobody_by_this_name"), nullptr); break;
		case 19: Body->ServerBank(static_cast<ESVBankOp>(7), Catalyst, 1, TEXT("cheat-bad-op")); break;
		case 20:
			// A burst of requests in one frame: the rate limit refuses the extra ones.
			for (int32 I = 0; I < 100; ++I) // more than the burst allowance (player.json requests.burst)
			{
				Body->ServerEquip(TEXT("knife"));
			}
			break;
		case 21:
			ActionCooldown = 2.5; // let everything arrive and replicate back
			break;
		default:
		{
			const FString After = Snapshot(*Body);
			if (After != CheatBefore)
			{
				Fail(FString::Printf(TEXT("state changed after the cheats: %s"), *After));
				return;
			}
			LoopStep(SpeedHack, FString::Printf(TEXT("%d malformed requests sent; nothing changed"), CheatIndex - 2));
			StepStart = Body->GetActorLocation();
			// Run the local clock 3x fast: the classic speed hack (moves claim three times the real time).
			Body->CustomTimeDilation = 3.0f;
			break;
		}
		}
		return;
	}
	case SpeedHack:
		Body->AddMovementInput(FVector(1.0, 0.0, 0.0), 1.0f);
		if (StepSeconds >= 4.0)
		{
			Body->CustomTimeDilation = 1.0f;
			LoopStep(SpeedSettle, FString());
		}
		return;
	case SpeedSettle:
		if (StepSeconds >= 3.0)
		{
			const double Moved = FVector::Dist2D(Body->GetActorLocation(), StepStart);
			const double Honest = Data.Player.WalkSpeedMps * 100.0 * 4.0;
			if (Moved > Honest * 1.35 + 150.0)
			{
				Fail(FString::Printf(TEXT("speed hack worked: moved %.1f m in 4 s (honest walk %.1f m)"), Moved / 100.0, Honest / 100.0));
				return;
			}
			LoopStep(Teleport, FString::Printf(TEXT("speed hack (3x clock) moved %.1f m in 4 s; honest walk is %.1f m"), Moved / 100.0, Honest / 100.0));
			StepStart = Body->GetActorLocation();
			// Teleport hack: move the body on this client only and keep sending moves from there.
			Body->SetActorLocation(StepStart + FVector(0.0, 3000.0, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
		}
		return;
	case Teleport:
		Body->AddMovementInput(FVector(0.0, 1.0, 0.0), 0.2f); // keep sending moves
		if (StepSeconds >= 3.0)
		{
			const double Off = FVector::Dist2D(Body->GetActorLocation(), StepStart);
			if (Off > 600.0)
			{
				Fail(FString::Printf(TEXT("teleport hack stuck: %.1f m from where the server had the body"), Off / 100.0));
				return;
			}
			LoopStep(GoBank, FString::Printf(TEXT("teleport hack (30 m) corrected back to %.1f m from the start"), Off / 100.0));
		}
		return;
	case GoBank:
	{
		// An honest deposit through the real Bank, so the replay below has something to duplicate.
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
			if (ActionCooldown <= 0.0)
			{
				ActionCooldown = 1.0;
				Body->RequestInteract();
			}
			return;
		}
		if (CheatIndex >= 0)
		{
			CheatIndex = -1;
			Body->ServerBank(ESVBankOp::Deposit, Catalyst, 3, TEXT("cheat-replay-id"));
		}
		if (CountOf(Body->GetBank(), Catalyst) == 3 && CountOf(Body->GetInventory(), Catalyst) == 0)
		{
			LoopStep(Replay, TEXT("deposited 3 Catalyst honestly"));
			CheatIndex = 0;
		}
		return;
	}
	case Replay:
		if (ActionCooldown > 0.0)
		{
			return;
		}
		ActionCooldown = 1.5;
		switch (CheatIndex++)
		{
		case 0: Body->ServerBank(ESVBankOp::Deposit, Catalyst, 3, TEXT("cheat-replay-id")); break; // the same transfer again
		case 1: Body->ServerBank(ESVBankOp::Withdraw, Catalyst, 3, TEXT("cheat-replay-id")); break; // its id reused
		case 2: Body->ServerBank(ESVBankOp::Deposit, TEXT("no_such_item"), 5, TEXT("cheat-fake-item")); break;
		case 3:
			if (CountOf(Body->GetBank(), Catalyst) != 3 || CountOf(Body->GetInventory(), Catalyst) != 0)
			{
				Fail(FString::Printf(TEXT("replayed transfers changed the bank: %s"), *Snapshot(*Body)));
				return;
			}
			Body->ServerBank(ESVBankOp::Withdraw, Catalyst, 999, TEXT("cheat-take-999"));
			break;
		case 4: Body->ServerBank(ESVBankOp::Withdraw, Catalyst, 999, TEXT("cheat-take-more")); break;
		default:
		{
			const int32 Carried = CountOf(Body->GetInventory(), Catalyst);
			const int32 Banked = CountOf(Body->GetBank(), Catalyst);
			if (Carried != 3 || Banked != 0)
			{
				Fail(FString::Printf(TEXT("after withdrawing 999 twice: carried %d, banked %d (expected 3 and 0)"), Carried, Banked));
				return;
			}
			Finish(true, FString::Printf(TEXT("%s; replayed and fake bank transfers refused; withdrawing 999 twice gave back exactly the 3 deposited"),
				*FString::Join(LoopNotes, TEXT("; "))));
			break;
		}
		}
		return;
	default:
		return;
	}
}
