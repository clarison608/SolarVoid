#include "SVGameMode.h"

#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerState.h"
#include "HAL/PlatformMisc.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVPlayerController.h"
#include "SVZoneManagerSubsystem.h"
#include "TimerManager.h"
#include "SolarVoidNetLog.h"

ASVGameMode::ASVGameMode()
{
	DefaultPawnClass = ASVCharacter::StaticClass();
	PlayerControllerClass = ASVPlayerController::StaticClass();
}

void ASVGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);

	if (!FSVGameData::IsGlobalValid())
	{
		ErrorMessage = TEXT("Solar Void game data is invalid; see LogSolarVoidData errors.");
		UE_LOG(LogSolarVoidNet, Error, TEXT("%s"), *ErrorMessage);
		if (GetNetMode() == NM_DedicatedServer)
		{
			// A server must never run on bad balance data.
			FPlatformMisc::RequestExitWithStatus(false, 3);
		}
		return;
	}

	UE_LOG(LogSolarVoidNet, Display, TEXT("SolarVoid server ready: map=%s netmode=%d max_players=%d"),
		*MapName, static_cast<int32>(GetNetMode()), FSVGameData::Get().Server.MaxPlayers);
}

void ASVGameMode::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
	Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
	if (!ErrorMessage.IsEmpty())
	{
		return;
	}
	const int32 MaxPlayers = FSVGameData::Get().Server.MaxPlayers;
	if (GetNumPlayers() >= MaxPlayers)
	{
		ErrorMessage = FString::Printf(TEXT("Server full (%d players)."), MaxPlayers);
		UE_LOG(LogSolarVoidNet, Warning, TEXT("Refused %s: %s"), *Address, *ErrorMessage);
	}
}

void ASVGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);
	const APlayerState* PS = NewPlayer ? NewPlayer->GetPlayerState<APlayerState>() : nullptr;
	UE_LOG(LogSolarVoidNet, Display, TEXT("Player joined: %s (%d connected)"), PS ? *PS->GetPlayerName() : TEXT("?"), GetNumPlayers());
}

void ASVGameMode::Logout(AController* Exiting)
{
	const APlayerState* PS = Exiting ? Exiting->GetPlayerState<APlayerState>() : nullptr;
	UE_LOG(LogSolarVoidNet, Display, TEXT("Player left: %s"), PS ? *PS->GetPlayerName() : TEXT("?"));
	WaitingForZone.Remove(Exiting);
	Super::Logout(Exiting);
}

void ASVGameMode::BeginPlay()
{
	Super::BeginPlay();
	if (USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>())
	{
		Zones->OnZoneCollapsed.AddUObject(this, &ASVGameMode::HandleZoneCollapsed);
	}
	GetWorldTimerManager().SetTimer(RetryTimer, this, &ASVGameMode::RetryWaitingPlayers, 0.5f, true);
}

void ASVGameMode::RestartPlayer(AController* NewPlayer)
{
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!NewPlayer || !Zones || !Zones->IsServerRunning())
	{
		Super::RestartPlayer(NewPlayer);
		return;
	}
	FVector Ground;
	if (!Zones->FindSpawnPoint(Ground))
	{
		// No Fresh zone has a world yet (start-up): wait; the HUD says so.
		WaitingForZone.AddUnique(NewPlayer);
		return;
	}
	WaitingForZone.Remove(NewPlayer);
	const double HalfHeight = FSVGameData::Get().Player.CapsuleHalfHeightCm;
	const FRotator Facing(0.0, FMath::FRandRange(0.0, 360.0), 0.0);
	RestartPlayerAtTransform(NewPlayer, FTransform(Facing, Ground + FVector(0.0, 0.0, HalfHeight + 20.0)));
	if (const APawn* Pawn = NewPlayer->GetPawn())
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("Spawned %s in zone %s at %s"), *GetNameSafe(NewPlayer->PlayerState.Get()),
			*Zones->ZoneAt(Pawn->GetActorLocation()).ToString(), *Pawn->GetActorLocation().ToCompactString());
	}
}

void ASVGameMode::RetryWaitingPlayers()
{
	const TArray<TObjectPtr<AController>> Waiting = WaitingForZone;
	for (AController* Controller : Waiting)
	{
		if (IsValid(Controller) && !Controller->GetPawn())
		{
			RestartPlayer(Controller);
		}
		else
		{
			WaitingForZone.Remove(Controller);
		}
	}
}

void ASVGameMode::HandleZoneCollapsed(const FZoneCoord& Coord)
{
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones)
	{
		return;
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* Controller = It->Get();
		APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
		if (!Pawn || Zones->ZoneAt(Pawn->GetActorLocation()) != Coord)
		{
			continue;
		}
		++CollapseDeaths;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVCollapseDeath: %s died in the collapse of zone %s"), *GetNameSafe(Controller->PlayerState.Get()), *Coord.ToString());
		Controller->UnPossess();
		Pawn->Destroy();
		RestartPlayer(Controller);
	}
}
