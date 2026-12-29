#include "SVHudText.h"

namespace SolarVoid::HudText
{
	FString LivesRemaining(int32 Remaining)
	{
		return Remaining == 1
			? FString(TEXT("1 life remaining"))
			: FString::Printf(TEXT("%d lives remaining"), FMath::Max(Remaining, 0));
	}

	FString Zone(const FZoneCoord& Coord)
	{
		return FString::Printf(TEXT("Zone %d, %d"), Coord.X, Coord.Y);
	}

	FString NetRole(ENetMode Mode)
	{
		switch (Mode)
		{
		case NM_Standalone: return TEXT("Offline");
		case NM_DedicatedServer: return TEXT("Dedicated server");
		case NM_ListenServer: return TEXT("Listen server");
		case NM_Client: return TEXT("Connected to server");
		default: return TEXT("Unknown");
		}
	}
}
