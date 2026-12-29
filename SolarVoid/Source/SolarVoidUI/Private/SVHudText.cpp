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

	FString ZoneStatus(const FZoneCoord& Coord, FName ProfileType, EZoneState State, EDeadZone Dead)
	{
		FString Type = ProfileType.ToString();
		if (!Type.IsEmpty())
		{
			Type[0] = FChar::ToUpper(Type[0]);
		}
		FString Line = FString::Printf(TEXT("%s  %s  -  %s"), *Zone(Coord), *Type, SolarVoid::ZoneClock::StateName(State));
		if (Dead != EDeadZone::None)
		{
			Line += Dead == EDeadZone::Grey ? TEXT("  GREY ZONE") : TEXT("  BLACK ZONE");
		}
		return Line;
	}

	FString FadeCountdown(double SecondsLeft)
	{
		const int32 Whole = FMath::Max(0, FMath::CeilToInt(SecondsLeft));
		return FString::Printf(TEXT("FADE - collapse in %d:%02d"), Whole / 60, Whole % 60);
	}
}