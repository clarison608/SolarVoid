#include "SVZoneTypes.h"
#include "SVGameData.h"

FSVZoneTiming FSVZoneTiming::For(const FSVGameData& Data, FName ProfileType)
{
	FSVZoneTiming Timing;
	const double Scale = FMath::Max(Data.Server.TimeScale, 1e-6);
	const FSVZoneTypeDef* Type = Data.Zones.FindType(ProfileType);
	Timing.bPermanent = Type && Type->bPermanent;
	if (const double* Hours = Data.Server.ZoneLifetimeHours.Find(ProfileType))
	{
		Timing.LifetimeSeconds = *Hours * 3600.0 / Scale;
	}
	Timing.FadeSeconds = Data.Server.FadeMinutes * 60.0 / Scale;
	Timing.VoidSeconds = Data.Server.VoidMinutes * 60.0 / Scale;
	return Timing;
}

namespace SolarVoid::ZoneClock
{
	double AgeFraction(const FSVZoneRuntimeState& Zone, const FSVZoneTiming& Timing, const FDateTime& Now)
	{
		if (Timing.LifetimeSeconds <= 0.0)
		{
			return 0.0;
		}
		return FMath::Clamp((Now - Zone.CreatedUtc).GetTotalSeconds() / Timing.LifetimeSeconds, 0.0, 1.0);
	}

	EZoneState StateAt(const FSVZoneRuntimeState& Zone, const FSVZoneData& Zones, const FSVZoneTiming& Timing, const FDateTime& Now)
	{
		if (Zone.State == EZoneState::Rebuilding)
		{
			return EZoneState::Rebuilding;
		}
		if (Zone.bPermanent || Timing.bPermanent)
		{
			return EZoneState::Fresh;
		}
		if (Now >= Zone.CollapseUtc)
		{
			return Now < Zone.RebuildUtc ? EZoneState::Void : EZoneState::Rebuilding;
		}
		if (Now >= Zone.CollapseUtc - FTimespan::FromSeconds(Timing.FadeSeconds))
		{
			return EZoneState::Fade;
		}
		const double Age = AgeFraction(Zone, Timing, Now);
		if (Age < Zones.SettledAt) { return EZoneState::Fresh; }
		if (Age < Zones.OverrunAt) { return EZoneState::Settled; }
		if (Age < Zones.CriticalAt) { return EZoneState::Overrun; }
		return EZoneState::Critical;
	}

	bool IsActive(EZoneState State)
	{
		return State != EZoneState::Void && State != EZoneState::Rebuilding;
	}

	const TCHAR* StateName(EZoneState State)
	{
		switch (State)
		{
		case EZoneState::Fresh: return TEXT("Fresh");
		case EZoneState::Settled: return TEXT("Settled");
		case EZoneState::Overrun: return TEXT("Overrun");
		case EZoneState::Critical: return TEXT("Critical");
		case EZoneState::Fade: return TEXT("Fade");
		case EZoneState::Void: return TEXT("Void");
		case EZoneState::Rebuilding: return TEXT("Rebuilding");
		default: return TEXT("?");
		}
	}
}

namespace SolarVoid::DayClock
{
	double Phase(const FDateTime& Now, double CycleSeconds)
	{
		if (CycleSeconds <= 0.0)
		{
			return 0.0;
		}
		const double Seconds = (Now - FDateTime(1970, 1, 1)).GetTotalSeconds();
		const double Cycles = Seconds / CycleSeconds;
		return Cycles - FMath::FloorToDouble(Cycles);
	}

	bool IsDay(double InPhase, double DayFraction)
	{
		return InPhase < DayFraction;
	}

	double SunElevationDeg(double InPhase, double DayFraction, double PeakDeg, double NightDepthDeg)
	{
		if (InPhase < DayFraction)
		{
			return FMath::Sin(PI * InPhase / FMath::Max(DayFraction, 1e-6)) * PeakDeg;
		}
		const double Night = (InPhase - DayFraction) / FMath::Max(1.0 - DayFraction, 1e-6);
		return -FMath::Sin(PI * Night) * NightDepthDeg;
	}
}
