// M4 bot player for the long multiplayer test (Scripts/RunNetTest.ps1 -Players 8 -Lag 100 -Minutes 120). Plays for the
// whole duration through the same requests as the keys: hunts Echoes in Towns (knife or rifle), takes their Catalyst, wanders,
// banks in the Anchor, groups with its partner (index xor 1), places markers and spars with the partner in the Anchor (PvP flags).
// Development admin commands only keep it playing: teleports between activities, heals, refills lives. It passes if it stays
// connected and playing for the whole run; it logs an "SVBot:" line every minute.

#include "Engine/NetConnection.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLootContainer.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerState.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	enum EBotActivity : int32 { Start, Hunt, Collect, Wander, BankTrip, Social, Spar, NumActivities };
	const TCHAR* ActivityName(int32 A)
	{
		static const TCHAR* Names[] = { TEXT("start"), TEXT("hunt"), TEXT("collect"), TEXT("wander"), TEXT("bank"), TEXT("social"), TEXT("spar") };
		return A >= 0 && A < NumActivities ? Names[A] : TEXT("?");
	}
	// Towns of the prototype region (zone_profiles.json): people turn into Echoes there.
	const FZoneCoord Towns[] = { {1, 2}, {4, 2}, {2, 3}, {3, 3}, {1, 1}, {3, 1}, {0, 3}, {2, 0} };

	void Admin(APlayerController* PC, const FString& Command)
	{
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
}

void USVNetCheckSubsystem::BotActivity(int32 Next)
{
	BotState = Next;
	StepSeconds = 0.0;
	ActionCooldown = 0.0;
	NearTargetSeconds = 0.0;
	SettleSeconds = -1.0;
	Target.Reset();
	BotCounts.FindOrAdd(FString(ActivityName(Next))) += 1;
}

void USVNetCheckSubsystem::TickBot(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	const FSVGameData& Data = FSVGameData::Get();
	const FName Catalyst = Data.Items.CatalystItem;
	const ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
	const FSVNetVitals& V = Body->GetVitals();
	if (V.MaxHealth <= 0.0f || !PS)
	{
		return;
	}
	if (Body->IsDead())
	{
		// Killed by an Echo or a player: the body stays possessed until the player asks (Space), so ask every 2 s.
		if (WallSeconds >= NextRespawnAsk)
		{
			NextRespawnAsk = WallSeconds + 2.0;
			PC->ConsoleCommand(TEXT("SVRespawn"));
		}
		return;
	}
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	BotUpkeep -= DeltaTime;
	BotReport -= DeltaTime;
	if (const UNetConnection* Conn = PC->GetNetConnection())
	{
		BotKbpsSum += Conn->InBytesPerSecond * 8.0 / 1000.0 * DeltaTime;
		BotKbpsSamples += DeltaTime;
	}

	if (BotBody.Get() != Body)
	{
		// First body, or a new one after a death: arm it again.
		if (BotBody.IsValid() || BotState != Start)
		{
			BotCounts.FindOrAdd(TEXT("respawns")) += 1;
		}
		BotBody = Body;
		// Eight headless clients and the server share one machine: 30 frames a second is plenty for a bot.
		PC->ConsoleCommand(TEXT("t.MaxFPS 30"));
		Admin(PC, TEXT("sv.Admin.Give me knife 1"));
		Admin(PC, TEXT("sv.Admin.Give me rifle 1"));
		Admin(PC, TEXT("sv.Admin.Give me rifle_ammo 60"));
		BotActivity(Start);
		return;
	}
	if (BotUpkeep <= 0.0)
	{
		// Keep it playing: the test is about the network, not about this bot's survival skills.
		BotUpkeep = 3.0;
		if (V.Health < V.MaxHealth * 0.4f) { Admin(PC, FString::Printf(TEXT("sv.Admin.SetStat me health %.0f"), V.MaxHealth)); BotCounts.FindOrAdd(TEXT("heals")) += 1; }
		if (V.Stability < 40.0f) { Admin(PC, TEXT("sv.Admin.SetStat me stability 100")); }
		if (PS->LivesRemaining < 50) { Admin(PC, TEXT("sv.Admin.SetLives me 99")); }
		if (CountOf(Body->GetInventory(), TEXT("rifle_ammo")) < 10 && CountOf(Body->GetInventory(), TEXT("rifle")) > 0) { Admin(PC, TEXT("sv.Admin.Give me rifle_ammo 60")); }
	}
	if (BotReport <= 0.0)
	{
		BotReport = 60.0;
		TArray<FString> Parts;
		for (const TPair<FString, int32>& P : BotCounts) { Parts.Add(FString::Printf(TEXT("%s=%d"), *P.Key, P.Value)); }
		Parts.Sort();
		// M7: what this player downloads (GAME_SPEC 11.5: under 256 kbps average), averaged over the last report.
		const double InKbps = BotKbpsSamples > 0 ? BotKbpsSum / BotKbpsSamples : 0.0;
		BotKbpsSum = 0.0;
		BotKbpsSamples = 0;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVBot: %s t=%.0fs doing=%s lives=%d health=%.0f catalyst=%d bank=%d group=%d flags=%d in_kbps=%.1f %s"),
			*Body->GetCharacterName(), ActiveSeconds, ActivityName(BotState), PS->LivesRemaining, V.Health, CountOf(Body->GetInventory(), Catalyst),
			CountOf(Body->GetBank(), Catalyst), Body->GetGroup().Num(), Body->GetPvpFlags().Num(), InKbps, *FString::Join(Parts, TEXT(" ")));
	}
	if (ActiveSeconds >= DurationSeconds)
	{
		TArray<FString> Parts;
		for (const TPair<FString, int32>& P : BotCounts) { Parts.Add(FString::Printf(TEXT("%s=%d"), *P.Key, P.Value)); }
		Parts.Sort();
		Finish(true, FString::Printf(TEXT("played %.0f min connected: %s"), ActiveSeconds / 60.0, *FString::Join(Parts, TEXT(" "))));
		return;
	}
	// Accept any invite at once (Y).
	if (!Body->GetInvites().IsEmpty() && Body->GetGroup().Num() < 2 && BotAcceptCooldown <= 0.0)
	{
		BotAcceptCooldown = 3.0;
		PC->ConsoleCommand(TEXT("SVAccept"));
		BotCounts.FindOrAdd(TEXT("accepts")) += 1;
	}
	BotAcceptCooldown -= DeltaTime;

	const FString Partner = FString::Printf(TEXT("netc%d"), BotIndex ^ 1);
	switch (BotState)
	{
	case Start:
		if (StepSeconds > 3.0)
		{
			BotCycle += 1;
			const FZoneCoord Town = Towns[(BotIndex + BotCycle) % UE_ARRAY_COUNT(Towns)];
			Admin(PC, FString::Printf(TEXT("sv.Admin.Teleport me %d %d"), Town.X, Town.Y));
			BotWeapon = (BotIndex + BotCycle) % 2 == 0 ? FName(TEXT("knife")) : FName(TEXT("rifle"));
			BotActivity(Hunt);
		}
		return;
	case Hunt:
	{
		if (Body->GetEquipped() != BotWeapon && ActionCooldown <= 0.0)
		{
			ActionCooldown = 1.0;
			Body->RequestEquip(BotWeapon);
			return;
		}
		if (StepSeconds < 2.0)
		{
			CatalystBefore = CountOf(Body->GetInventory(), Catalyst);
			return;
		}
		if (FightEcho(PC, Body, DeltaTime, BotWeapon == TEXT("knife") ? 0 : 1))
		{
			BotCounts.FindOrAdd(TEXT("kills")) += 1;
			const FVector Where = LastTargetAt;
			BotActivity(Collect);
			LastTargetAt = Where;
			return;
		}
		if (StepSeconds > 75.0)
		{
			Body->SetSprinting(false);
			BotActivity(Wander);
		}
		return;
	}
	case Collect:
		if (PickUpNear(PC, Body, LastTargetAt, DeltaTime))
		{
			BotCounts.FindOrAdd(TEXT("pickups")) += 1;
			BotActivity(Wander);
		}
		else if (StepSeconds > 15.0)
		{
			BotActivity(Wander);
		}
		return;
	case Wander:
	{
		// Walk (sometimes sprint) in a direction that turns slowly.
		const double Angle = BotIndex * 0.8 + ActiveSeconds * 0.15;
		Body->SetSprinting(FMath::Fmod(ActiveSeconds, 20.0) < 5.0);
		Body->AddMovementInput(FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.0), 1.0f);
		if (StepSeconds > 20.0)
		{
			Body->SetSprinting(false);
			Admin(PC, TEXT("sv.Admin.Teleport me 2 2"));
			Admin(PC, TEXT("sv.Admin.Place me bank 4 once")); // M5: Banks exist only where built
			BotActivity(BotCycle % 2 == 0 ? BankTrip : Social);
		}
		return;
	}
	case BankTrip:
	{
		if (StepSeconds < 3.0)
		{
			return;
		}
		TActorIterator<ASVBank> It(World);
		ASVBank* Bank = It ? *It : nullptr;
		if (!Bank || StepSeconds > 60.0)
		{
			Body->CloseBank();
			BotActivity(Social);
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
		if (CountOf(Body->GetInventory(), Catalyst) > 0)
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 2.0; Body->RequestBank(ESVBankOp::Deposit, Catalyst, -1); BotCounts.FindOrAdd(TEXT("deposits")) += 1; }
			return;
		}
		Body->CloseBank();
		BotActivity(Social);
		return;
	}
	case Social:
		if (StepSeconds > 3.0 && ActionCooldown <= 0.0 && BotSocialStep == 0)
		{
			BotSocialStep = 1;
			if (Body->GetGroup().Num() < 2 && (BotIndex % 2) == 0)
			{
				PC->ConsoleCommand(FString::Printf(TEXT("SVInvite %s"), *Partner));
				BotCounts.FindOrAdd(TEXT("invites")) += 1;
			}
			else if (Body->GetGroup().Num() >= 2 && BotCycle % 4 == 3)
			{
				PC->ConsoleCommand(TEXT("SVLeave"));
				BotCounts.FindOrAdd(TEXT("leaves")) += 1;
			}
		}
		if (StepSeconds > 6.0 && BotSocialStep == 1)
		{
			BotSocialStep = 2;
			Body->RequestMarker();
			BotCounts.FindOrAdd(TEXT("markers")) += 1;
		}
		if (StepSeconds > 10.0)
		{
			BotSocialStep = 0;
			BotActivity(BotCycle % 3 == 0 ? Spar : Start);
		}
		return;
	case Spar:
	{
		// A few knife swings at the partner if it is close: in the Anchor that flags, and an answer starts a fight.
		ASVCharacter* Other = nullptr;
		for (TActorIterator<ASVCharacter> It(World); It; ++It)
		{
			if (*It != Body && It->GetCharacterName() == Partner && !It->IsDead()) { Other = *It; }
		}
		if (Body->GetEquipped() != TEXT("knife"))
		{
			if (ActionCooldown <= 0.0) { ActionCooldown = 1.0; Body->RequestEquip(TEXT("knife")); }
		}
		else if (Other && FVector::Dist(Other->GetActorLocation(), Body->GetActorLocation()) < 20000.0 && BotSwings < 3)
		{
			ActionCooldown += DeltaTime; // SwingAt counts its own cooldown down
			if (SwingAt(PC, Body, Other, DeltaTime))
			{
				BotSwings += 1;
				BotCounts.FindOrAdd(TEXT("player_swings")) += 1;
			}
		}
		if (StepSeconds > 40.0 || BotSwings >= 3)
		{
			BotSwings = 0;
			BotActivity(Start);
		}
		return;
	}
	default:
		BotActivity(Start);
		return;
	}
}
