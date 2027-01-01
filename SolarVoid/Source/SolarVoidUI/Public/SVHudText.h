#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"
#include "SVZoneTypes.h"

struct FSVDeathReport;

/** Text shown on the HUD. Kept separate from drawing so it can be tested. */
namespace SolarVoid::HudText
{
	/** Lives are always shown as lives REMAINING, never total lives (GAME_SPEC 6.3). */
	SOLARVOIDUI_API FString LivesRemaining(int32 Remaining);

	SOLARVOIDUI_API FString Zone(const FZoneCoord& Coord);

	SOLARVOIDUI_API FString NetRole(ENetMode Mode);

	/** "Zone 2, 3  Town  -  Settled", "... GREY ZONE"; profile ids are shown capitalised. */
	SOLARVOIDUI_API FString ZoneStatus(const FZoneCoord& Coord, FName ProfileType, EZoneState State, EDeadZone Dead);

	/** Fade countdown, whole seconds rounded up: "FADE - collapse in 0:08". */
	SOLARVOIDUI_API FString FadeCountdown(double SecondsLeft);
	/** M6.8 sound subtitle: "[Text] ahead / to the left / to the right / behind you" from where the listener faces (yaw, degrees). */
	SOLARVOIDUI_API FString SoundSubtitle(const FString& Text, const FVector& Listener, double ListenerYawDeg, const FVector& Source);

	/** "1:05" (minutes:seconds, rounded up); "1:02:03" past an hour. */
	SOLARVOIDUI_API FString Duration(double Seconds);

	/** "Health 85 / 100". Values are rounded down so a sliver never shows as full. */
	SOLARVOIDUI_API FString Vital(const TCHAR* Name, double Value, double Max);

	/** Every death is explainable (GAME_SPEC 15): what killed you, where, lives before and after, what happened to your items. */
	SOLARVOIDUI_API TArray<FString> DeathReport(const FSVDeathReport& Report);

	/** Respawn wait (GAME_SPEC 6.4). Negative means no estimate. */
	SOLARVOIDUI_API FString RespawnWait(double Seconds);
}
