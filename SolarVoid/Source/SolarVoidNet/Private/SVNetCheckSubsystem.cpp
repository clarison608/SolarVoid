#include "SVNetCheckSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "SVCharacter.h"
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
	FParse::Value(Cmd, TEXT("SVNetCheckSeconds="), DurationSeconds);
	FParse::Value(Cmd, TEXT("SVNetCheckTimeout="), TimeoutSeconds);
	FParse::Value(Cmd, TEXT("SVNetCheckMinMoveCm="), MinMoveCm);
	bScreenshot = FParse::Param(Cmd, TEXT("SVNetCheckShot"));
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

	// Only a real network client counts: the point is to prove replication through a dedicated server.
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* LocalPawn = PC ? PC->GetPawn() : nullptr;
	if (World->GetNetMode() != NM_Client || !LocalPawn)
	{
		if (WallSeconds > TimeoutSeconds)
		{
			Finish(false, FString::Printf(TEXT("no possessed pawn on a network client after %.0f s (netmode %d)"), WallSeconds, static_cast<int32>(World->GetNetMode())));
		}
		return;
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
	if (!bPassed && SeenMoving >= ExpectedRemotes)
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
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: t=%.0fs local moved %.0fcm; remote players %d:%s"), ActiveSeconds, LocalMaxMoved, RemoteMaxMoved.Num(), *Remotes);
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
		Finish(bPassed, bPassed
			? FString::Printf(TEXT("saw %d remote player(s) move; local moved %.0f cm"), SeenMoving, LocalMaxMoved)
			: FString::Printf(TEXT("saw %d of %d remote player(s) move %.0f cm (local moved %.0f cm)"), SeenMoving, ExpectedRemotes, MinMoveCm, LocalMaxMoved));
	}
}

void USVNetCheckSubsystem::Finish(bool bInPassed, const FString& Reason)
{
	bFinished = true;
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck RESULT: %s - %s"), bInPassed ? TEXT("PASS") : TEXT("FAIL"), *Reason);
	GLog->Flush();
	FPlatformMisc::RequestExitWithStatus(false, bInPassed ? 0 : 1);
}
