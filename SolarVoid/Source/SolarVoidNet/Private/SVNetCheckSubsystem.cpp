#include "SVNetCheckSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "SVZoneActor.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"
#include "UnrealClient.h"

bool USVNetCheckSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && FParse::Param(FCommandLine::Get(), TEXT("SVNetCheck"))
		&& Super::ShouldCreateSubsystem(Outer);
}

void USVNetCheckSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const TCHAR* Cmd = FCommandLine::Get();
	FParse::Value(Cmd, TEXT("SVNetCheckRemotes="), ExpectedRemotes);
	FParse::Value(Cmd, TEXT("SVNetCheckLife="), ExpectedLife);
	FParse::Value(Cmd, TEXT("SVNetCheckSeconds="), DurationSeconds);
	FParse::Value(Cmd, TEXT("SVNetCheckTimeout="), TimeoutSeconds);
	FParse::Value(Cmd, TEXT("SVNetCheckMinMoveCm="), MinMoveCm);
	bScreenshot = FParse::Param(Cmd, TEXT("SVNetCheckShot"));
	FParse::Value(Cmd, TEXT("SVNetCheckZones="), ExpectedZones);
	FParse::Value(Cmd, TEXT("SVNetCheckCollapseAt="), CollapseAt);
	bExpectRespawn = FParse::Param(Cmd, TEXT("SVNetCheckExpectRespawn"));
	bLoop = FParse::Param(Cmd, TEXT("SVNetCheckLoop"));
	bLogoutReset = FParse::Param(Cmd, TEXT("SVNetCheckLogoutReset"));
	bExpectLoginDeath = FParse::Param(Cmd, TEXT("SVNetCheckExpectLoginDeath"));
	FParse::Value(Cmd, TEXT("SVNetCheckPvp="), PvpRole);
	bCheat = FParse::Param(Cmd, TEXT("SVNetCheckCheat"));
	FParse::Value(Cmd, TEXT("SVNetCheckRestart="), RestartRole);
	FParse::Value(Cmd, TEXT("SVNetCheckBot="), BotIndex);
	bBuild = FParse::Param(Cmd, TEXT("SVNetCheckBuild"));
	bPlotSun = FParse::Param(Cmd, TEXT("SVNetCheckPlotSun"));
	bStages = FParse::Param(Cmd, TEXT("SVNetCheckStages"));
	bTour = FParse::Param(Cmd, TEXT("SVNetCheckTour"));
	bArsenal = FParse::Param(Cmd, TEXT("SVNetCheckArsenal"));
	bCraft = FParse::Param(Cmd, TEXT("SVNetCheckCraft"));
	bVehicle = FParse::Param(Cmd, TEXT("SVNetCheckVehicle"));
	bSurvivor = FParse::Param(Cmd, TEXT("SVNetCheckSurvivor"));
	bLargeZone = FParse::Param(Cmd, TEXT("SVNetCheckLargeZone"));
	FParse::Value(Cmd, TEXT("SVNetCheckBorder="), BorderRole);
	FParse::Value(Cmd, TEXT("SVNetCheckBorderPortB="), BorderPortB);
	bCues = FParse::Param(Cmd, TEXT("SVNetCheckCues"));
	FParse::Value(Cmd, TEXT("SVNetCheckAnchorWipe="), WipeRole);
	bHashLog = FParse::Param(Cmd, TEXT("SVBlockHashLog"));
}

TStatId USVNetCheckSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USVNetCheckSubsystem, STATGROUP_Tickables);
}

void USVNetCheckSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	UWorld* World = GetWorld();
	if (bFinished || !World)
	{
		return;
	}
	WallSeconds += DeltaTime;
	if (bHashLog && World->GetNetMode() == NM_Client)
	{
		HashWatcher.Tick(*World, DeltaTime, *FString::Printf(TEXT("client%s"), FString(FCommandLine::Get()).Contains(TEXT("netc1")) ? TEXT("B") : TEXT("A")));
	}

	// Only a real network client counts: the point is to prove replication through a dedicated server.
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* LocalPawn = PC ? PC->GetPawn() : nullptr;
	if (World->GetNetMode() == NM_Client && PC && !LocalPawn && (bExpectRespawn || bLoop || BotIndex >= 0 || WipeRole == TEXT("A") || bStages || bTour || bArsenal || bCraft || bVehicle || bSurvivor || bLargeZone || bCues || !BorderRole.IsEmpty()) && WallSeconds >= NextRespawnAsk && (FirstPawn.IsValid() || ActiveSeconds > 0.0))
	{
		// After a collapse death the player chooses when to respawn (M3): ask, as Space would.
		NextRespawnAsk = WallSeconds + 2.0;
		PC->ConsoleCommand(TEXT("SVRespawn"));
	}
	if (WipeRole == TEXT("B") && Step >= 2 && World->GetNetMode() == NM_Client && PC && !LocalPawn && ActiveSeconds > 0.0)
	{
		// The bait has done its part once it dies inside the ring (its body is the Echoes' food).
		bPassed = true;
		Finish(true, TEXT("B died inside the ring as the bait"));
		return;
	}
	if (World->GetNetMode() != NM_Client || !LocalPawn)
	{
		if (WallSeconds > TimeoutSeconds)
		{
			Finish(false, FString::Printf(TEXT("no possessed pawn on a network client after %.0f s (netmode %d)"), WallSeconds, static_cast<int32>(World->GetNetMode())));
		}
		return;
	}

	if (!FirstPawn.IsValid() && !bRespawned && ActiveSeconds == 0.0)
	{
		FirstPawn = LocalPawn;
	}
	if (bLoop || bLogoutReset || bExpectLoginDeath || !PvpRole.IsEmpty() || bCheat || !RestartRole.IsEmpty() || BotIndex >= 0 || bBuild || !WipeRole.IsEmpty() || bPlotSun || bStages || bTour || bArsenal || bCraft || bVehicle || bSurvivor || bLargeZone || bCues || !BorderRole.IsEmpty())
	{
		ActiveSeconds += DeltaTime;
		if (ActiveSeconds > TimeoutSeconds)
		{
			Finish(false, FString::Printf(TEXT("timed out at step %d after %.0f s: %s"), Step, ActiveSeconds, *FString::Join(LoopNotes, TEXT("; "))));
			return;
		}
		ASVCharacter* Body = Cast<ASVCharacter>(LocalPawn);
		if (Body)
		{
			if (BotIndex >= 0) { TickBot(PC, Body, DeltaTime); }
			else if (bBuild) { TickBuild(PC, Body, DeltaTime); }
			else if (bPlotSun) { TickPlotSun(PC, Body, DeltaTime); }
			else if (bStages) { TickStages(PC, Body, DeltaTime); }
			else if (bTour) { TickTour(PC, Body, DeltaTime); }
			else if (bArsenal) { TickArsenal(PC, Body, DeltaTime); }
			else if (bCraft) { TickCraft(PC, Body, DeltaTime); }
			else if (bVehicle) { TickVehicle(PC, Body, DeltaTime); }
			else if (bSurvivor) { TickSurvivor(PC, Body, DeltaTime); }
			else if (bLargeZone) { TickLargeZone(PC, Body, DeltaTime); }
			else if (!BorderRole.IsEmpty()) { TickBorder(PC, Body, DeltaTime); }
			else if (bCues) { TickCues(PC, Body, DeltaTime); }
			else if (!WipeRole.IsEmpty()) { TickAnchorWipe(PC, Body, DeltaTime); }
			else if (!RestartRole.IsEmpty()) { TickRestart(PC, Body, DeltaTime); }
			else if (bCheat) { TickCheat(PC, Body, DeltaTime); }
			else if (!PvpRole.IsEmpty()) { TickPvp(PC, Body, DeltaTime); }
			else if (bLoop) { TickLoop(PC, Body, DeltaTime); }
			else if (bLogoutReset) { TickLogoutReset(PC, Body, DeltaTime); }
			else { TickExpectLoginDeath(PC, Body, DeltaTime); }
		}
		return;
	}
	if (bExpectRespawn && !bRespawned && FirstPawn.Get() != LocalPawn)
	{
		bRespawned = true;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: respawned after the collapse: new character %s at %s"), *LocalPawn->GetName(), *LocalPawn->GetActorLocation().ToCompactString());
	}
	if (CollapseAt >= 0.0 && !bCollapseSent && ActiveSeconds >= CollapseAt && FSVGameData::IsGlobalValid())
	{
		// Through the server's admin command, as a developer would: collapse after a full Fade.
		bCollapseSent = true;
		const FSVGameData& Data = FSVGameData::Get();
		const FZoneCoord Here = FSVZoneGrid::FromSettings(Data.Server).WorldToZone(LocalPawn->GetActorLocation());
		const double FadeSeconds = Data.Server.FadeMinutes * 60.0 / Data.Server.TimeScale;
		const FString Command = FString::Printf(TEXT("SVAdmin sv.Zone.SetCollapseIn %d %d %.1f"), Here.X, Here.Y, FadeSeconds + 1.0);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: %s"), *Command);
		PC->ConsoleCommand(Command);
	}

	if (ActiveSeconds == 0.0)
	{
		LocalStart = LocalPawn->GetActorLocation();
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: connected, local pawn %s; walking for %.0f s"), *LocalPawn->GetName(), DurationSeconds);
	}
	ActiveSeconds += DeltaTime;

	// Walk in a circle using ordinary movement input, so it goes client -> server -> other clients.
	// For a screenshot, stop shortly before it and keep looking at a remote player so the image is sharp.
	const bool bAimingForShot = bScreenshot && bPassed && ActiveSeconds >= DurationSeconds - 6.0;
	const double Angle = ActiveSeconds * 0.6;
	if (!bAimingForShot)
	{
		LocalPawn->AddMovementInput(FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.0), 1.0f);
		PC->SetControlRotation(FRotator(-5.0, FMath::RadiansToDegrees(Angle) + 90.0, 0.0));
	}
	else
	{
		for (const TPair<TWeakObjectPtr<APawn>, FVector>& Pair : RemoteStart)
		{
			if (const APawn* Other = Pair.Key.Get())
			{
				// Back away to a readable distance while facing them.
				const FVector Away = (LocalPawn->GetActorLocation() - Other->GetActorLocation()).GetSafeNormal2D();
				if (FVector::Dist2D(LocalPawn->GetActorLocation(), Other->GetActorLocation()) < 600.0)
				{
					LocalPawn->AddMovementInput(Away, 1.0f);
				}
				PC->SetControlRotation((Other->GetActorLocation() - LocalPawn->GetPawnViewLocation()).Rotation());
				break;
			}
		}
	}
	LocalMaxMoved = FMath::Max(LocalMaxMoved, FVector::Dist2D(LocalStart, LocalPawn->GetActorLocation()));

	// Watch every other player's character.
	for (TActorIterator<ASVCharacter> It(World); It; ++It)
	{
		ASVCharacter* Other = *It;
		if (Other == LocalPawn || Other->IsLocallyControlled())
		{
			continue;
		}
		const FVector Location = Other->GetActorLocation();
		const FVector& Start = RemoteStart.FindOrAdd(Other, Location);
		double& Moved = RemoteMaxMoved.FindOrAdd(Other, 0.0);
		Moved = FMath::Max(Moved, FVector::Dist2D(Start, Location));
	}

	int32 SeenMoving = 0;
	for (const TPair<TWeakObjectPtr<APawn>, double>& Pair : RemoteMaxMoved)
	{
		SeenMoving += Pair.Value >= MinMoveCm ? 1 : 0;
	}
	CountZones();
	WatchLife();
	const bool bZonesOk = ZonesVerified >= ExpectedZones && ZonesMismatched == 0;
	const bool bLifeOk = ExpectedLife <= 0 || (LifeStart.Num() >= ExpectedLife && LifeMovingCount() > 0);
	if (!bPassed && SeenMoving >= ExpectedRemotes && bZonesOk && bLifeOk)
	{
		bPassed = true;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: saw %d remote player(s) move at least %.0f cm after %.1f s"), SeenMoving, MinMoveCm, ActiveSeconds);
	}

	if (ActiveSeconds >= NextReport)
	{
		NextReport = ActiveSeconds + 5.0;
		FString Remotes;
		for (const TPair<TWeakObjectPtr<APawn>, double>& Pair : RemoteMaxMoved)
		{
			Remotes += FString::Printf(TEXT(" %s=%.0fcm"), Pair.Key.IsValid() ? *Cast<ASVCharacter>(Pair.Key.Get())->GetLabelText() : TEXT("(gone)"), Pair.Value);
		}
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: t=%.0fs local moved %.0fcm; remote players %d:%s; zones verified %d/%d, mismatched %d; life actors now %d, seen %d, moving %d, Echoes seen %d"),
			ActiveSeconds, LocalMaxMoved, RemoteMaxMoved.Num(), *Remotes, ZonesVerified, ExpectedZones, ZonesMismatched, LifeNow, LifeStart.Num(), LifeMovingCount(), LifeEchoIds.Num());
	}

	// Screenshot near the end, after a few seconds of standing still facing the other player.
	if (bScreenshot && !bScreenshotTaken && bPassed && ActiveSeconds >= DurationSeconds - 3.0)
	{
		bScreenshotTaken = true;
		const FString Name = FString::Printf(TEXT("SVNetCheck_%u"), FPlatformProcess::GetCurrentProcessId());
		FScreenshotRequest::RequestScreenshot(Name, false, false);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: screenshot requested: %s.png"), *Name);
	}

	if (ActiveSeconds >= DurationSeconds)
	{
		// At the end every zone must again match the server (collapsed zones rebuilt), and any expected respawn must have happened.
		const bool bEndOk = ZonesVerified >= ExpectedZones && ZonesMismatched == 0 && (!bExpectRespawn || bRespawned);
		if (bPassed && !bEndOk)
		{
			Finish(false, FString::Printf(TEXT("at the end: zones verified %d of %d, mismatched %d, respawned %s"), ZonesVerified, ExpectedZones, ZonesMismatched, bRespawned ? TEXT("yes") : TEXT("no")));
			return;
		}
		Finish(bPassed, bPassed
			? FString::Printf(TEXT("saw %d remote player(s) move; local moved %.0f cm; %d zones match the server; %d people, animals and Echoes seen (%d moving, %d Echoes)"),
				SeenMoving, LocalMaxMoved, ZonesVerified, LifeStart.Num(), LifeMovingCount(), LifeEchoIds.Num())
			: FString::Printf(TEXT("saw %d of %d remote player(s) move %.0f cm (local moved %.0f cm); zones verified %d of %d, mismatched %d; life actors seen %d of %d, moving %d"),
				SeenMoving, ExpectedRemotes, MinMoveCm, LocalMaxMoved, ZonesVerified, ExpectedZones, ZonesMismatched, LifeStart.Num(), ExpectedLife, LifeMovingCount()));
	}
}

void USVNetCheckSubsystem::Finish(bool bInPassed, const FString& Reason)
{
	bFinished = true;
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck RESULT: %s - %s"), bInPassed ? TEXT("PASS") : TEXT("FAIL"), *Reason);
	GLog->Flush();
	FPlatformMisc::RequestExitWithStatus(false, bInPassed ? 0 : 1);
}

void USVNetCheckSubsystem::CountZones()
{
	ZonesVerified = 0;
	ZonesMismatched = 0;
	for (TActorIterator<ASVZoneActor> It(GetWorld()); It; ++It)
	{
		const TSharedPtr<const FSVZoneLayout> Layout = It->GetLayout();
		if (!Layout.IsValid())
		{
			continue;
		}
		if (It->IsBuiltAndVerified())
		{
			++ZonesVerified;
		}
		else if (Layout->Generation == It->GetPublicState().Generation && int64(Layout->VisualHash) != It->GetPublicState().LayoutHash)
		{
			++ZonesMismatched;
		}
	}
}
void USVNetCheckSubsystem::WatchLife()
{
	LifeNow = 0;
	for (TActorIterator<ASVLifeCharacter> It(GetWorld()); It; ++It)
	{
		const int64 Id = It->GetRecordId();
		if (Id == 0)
		{
			continue; // look not replicated yet
		}
		++LifeNow;
		const FVector Location = It->GetActorLocation();
		const FVector& Start = LifeStart.FindOrAdd(Id, Location);
		double& Moved = LifeMoved.FindOrAdd(Id, 0.0);
		Moved = FMath::Max(Moved, FVector::Dist2D(Start, Location));
		if (It->GetLook().Kind == uint8(ESVLifeKind::Echo))
		{
			LifeEchoIds.Add(Id);
		}
	}
}

int32 USVNetCheckSubsystem::LifeMovingCount() const
{
	int32 Count = 0;
	for (const TPair<int64, double>& Pair : LifeMoved)
	{
		Count += Pair.Value >= 100.0 ? 1 : 0;
	}
	return Count;
}