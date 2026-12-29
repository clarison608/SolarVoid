#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"

/** Text shown on the HUD. Kept separate from drawing so it can be tested. */
namespace SolarVoid::HudText
{
	/** Lives are always shown as lives REMAINING, never total lives (GAME_SPEC 6.3). */
	SOLARVOIDUI_API FString LivesRemaining(int32 Remaining);

	SOLARVOIDUI_API FString Zone(const FZoneCoord& Coord);

	SOLARVOIDUI_API FString NetRole(ENetMode Mode);
}
