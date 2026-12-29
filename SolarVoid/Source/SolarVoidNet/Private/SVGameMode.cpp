#include "SVGameMode.h"

#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerState.h"
#include "HAL/PlatformMisc.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVPlayerController.h"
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
	Super::Logout(Exiting);
}
