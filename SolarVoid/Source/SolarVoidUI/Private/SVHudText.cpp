#include "SVHudText.h"

#include "SVPlayerTypes.h"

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

	FString SoundSubtitle(const FString& Text, const FVector& Listener, double ListenerYawDeg, const FVector& Source)
	{
		const FVector To = (Source - Listener).GetSafeNormal2D();
		if (To.IsNearlyZero())
		{
			return FString::Printf(TEXT("[%s]"), *Text);
		}
		// Angle of the sound from straight ahead, -180..180, positive to the right (Unreal yaw turns right).
		const double Delta = FRotator::NormalizeAxis(FMath::RadiansToDegrees(FMath::Atan2(To.Y, To.X)) - ListenerYawDeg);
		const TCHAR* Where = FMath::Abs(Delta) <= 45.0 ? TEXT("ahead") : FMath::Abs(Delta) >= 135.0 ? TEXT("behind you") : Delta > 0.0 ? TEXT("to the right") : TEXT("to the left");
		return FString::Printf(TEXT("[%s] %s"), *Text, Where);
	}

	FString Duration(double Seconds)
	{
		const int64 Whole = FMath::Max<int64>(0, FMath::CeilToInt64(Seconds));
		if (Whole >= 3600)
		{
			return FString::Printf(TEXT("%lld:%02lld:%02lld"), Whole / 3600, (Whole / 60) % 60, Whole % 60);
		}
		return FString::Printf(TEXT("%lld:%02lld"), Whole / 60, Whole % 60);
	}

	FString Vital(const TCHAR* Name, double Value, double Max)
	{
		return FString::Printf(TEXT("%s %d / %d"), Name, FMath::FloorToInt(FMath::Max(Value, 0.0)), FMath::FloorToInt(FMath::Max(Max, 0.0)));
	}

	TArray<FString> DeathReport(const FSVDeathReport& Report)
	{
		TArray<FString> Lines;
		if (!Report.bValid)
		{
			return Lines;
		}
		Lines.Add(Report.bFinal ? TEXT("YOUR CHARACTER IS GONE") : TEXT("YOU DIED"));
		Lines.Add(FString::Printf(TEXT("Cause: %s"), *Report.Cause));
		Lines.Add(FString::Printf(TEXT("Where: %s"), *Report.Place));
		Lines.Add(FString::Printf(TEXT("Before: %s  -  now: %s"), *LivesRemaining(Report.LivesBefore), *LivesRemaining(Report.LivesAfter)));
		if (Report.bFinal)
		{
			int32 Kills = 0;
			for (const int32 K : Report.KillsByStage)
			{
				Kills += K;
			}
			Lines.Add(FString::Printf(TEXT("Memorial: level %d, survived %s, %d Echoes killed"), Report.FinalLevel, *Duration(Report.SecondsSurvived), Kills));
			Lines.Add(TEXT("Its attributes, abilities, items and bank are gone. Only the memorial remains."));
		}
		else
		{
			Lines.Add(Report.bCollapse ? TEXT("Your carried items were destroyed with the zone.") : TEXT("Your carried items lie with your body."));
		}
		return Lines;
	}

	FString RespawnWait(double Seconds)
	{
		return Seconds < 0.0 ? FString(TEXT("Waiting for a Fresh zone...")) : FString::Printf(TEXT("Waiting for a Fresh zone - about %s"), *Duration(Seconds));
	}
}