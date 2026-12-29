#include "SVRegionLifecycle.h"
#include "SVGameData.h"

void FSVRegionLifecycle::Init(const FSVGameData& InData, const TMap<FZoneCoord, FSVZoneRuntimeState>& Saved)
{
	Data = &InData;
	Zones.Reset();
	Order = InData.Region.Coords();
	for (const FZoneCoord& Coord : Order)
	{
		const FName Profile = InData.Region.TypeAt(Coord);
		const FSVZoneTypeDef* Type = InData.Zones.FindType(Profile);
		const FSVZoneRuntimeState* Old = Saved.Find(Coord);
		FSVZoneRuntimeState Zone;
		if (Old && Old->ProfileType == Profile)
		{
			Zone = *Old;
		}
		else
		{
			Zone.Coord = Coord;
			Zone.ProfileType = Profile;
			Zone.Generation = 1;
			Zone.State = EZoneState::Rebuilding;
		}
		Zone.bPermanent = Type && Type->bPermanent;
		// A zone saved mid-rebuild has no world: build the same generation again.
		Zones.Add(Coord, Zone);
	}
}

FSVZoneTiming FSVRegionLifecycle::TimingFor(const FZoneCoord& Coord) const
{
	const FSVZoneRuntimeState* Zone = Zones.Find(Coord);
	return (Zone && Data) ? FSVZoneTiming::For(*Data, Zone->ProfileType) : FSVZoneTiming();
}

FSVLifecycleEvents FSVRegionLifecycle::Step(const FDateTime& Now)
{
	FSVLifecycleEvents Events;
	if (!Data)
	{
		return Events;
	}
	for (const FZoneCoord& Coord : Order)
	{
		FSVZoneRuntimeState& Zone = Zones[Coord];
		if (Zone.State == EZoneState::Rebuilding)
		{
			continue;
		}
		const FSVZoneTiming Timing = FSVZoneTiming::For(*Data, Zone.ProfileType);
		const EZoneState Before = Zone.State;
		EZoneState After = SolarVoid::ZoneClock::StateAt(Zone, Data->Zones, Timing, Now);

		if (SolarVoid::ZoneClock::IsActive(Before) && !SolarVoid::ZoneClock::IsActive(After))
		{
			// Collapse is an instant event at the end of Fade; the Void follows.
			Zone.RebuildUtc = Zone.CollapseUtc + FTimespan::FromSeconds(Timing.VoidSeconds);
			Events.Collapsed.Add(Coord);
			After = SolarVoid::ZoneClock::StateAt(Zone, Data->Zones, Timing, Now);
		}
		if (After == EZoneState::Fade && Before != EZoneState::Fade)
		{
			Events.FadeStarted.Add(Coord);
		}
		if (After == EZoneState::Rebuilding)
		{
			Zone.Generation += 1;
			Events.RebuildStarted.Add(Coord);
		}
		Zone.State = After;
	}
	return Events;
}

void FSVRegionLifecycle::FinishRebuild(const FZoneCoord& Coord, int32 Attempt, EDeadZone DeadZone, const FDateTime& Now)
{
	FSVZoneRuntimeState* Zone = Zones.Find(Coord);
	if (!Zone || !Data)
	{
		return;
	}
	const FSVZoneTiming Timing = FSVZoneTiming::For(*Data, Zone->ProfileType);
	Zone->Attempt = Attempt;
	Zone->DeadZone = DeadZone;
	Zone->CreatedUtc = Now;
	Zone->CollapseUtc = Zone->bPermanent ? FDateTime::MaxValue() : Now + FTimespan::FromSeconds(Timing.LifetimeSeconds);
	Zone->RebuildUtc = Zone->bPermanent ? FDateTime::MaxValue() : Zone->CollapseUtc + FTimespan::FromSeconds(Timing.VoidSeconds);
	Zone->ForceFail = ESVForceFail::None;
	Zone->ForceDead = EDeadZone::None;
	Zone->State = EZoneState::Fresh;
	Zone->State = SolarVoid::ZoneClock::StateAt(*Zone, Data->Zones, Timing, Now);
}

bool FSVRegionLifecycle::SetCollapseIn(const FZoneCoord& Coord, double Seconds, const FDateTime& Now)
{
	FSVZoneRuntimeState* Zone = Zones.Find(Coord);
	if (!Zone || Zone->bPermanent || !SolarVoid::ZoneClock::IsActive(Zone->State))
	{
		return false;
	}
	const FSVZoneTiming Timing = FSVZoneTiming::For(*Data, Zone->ProfileType);
	Zone->CollapseUtc = Now + FTimespan::FromSeconds(FMath::Max(0.0, Seconds));
	// Keep the age fraction consistent: pretend the zone was created one lifetime before the collapse.
	Zone->CreatedUtc = FMath::Min(Zone->CreatedUtc, Zone->CollapseUtc - FTimespan::FromSeconds(Timing.LifetimeSeconds));
	Zone->RebuildUtc = Zone->CollapseUtc + FTimespan::FromSeconds(Timing.VoidSeconds);
	return true;
}

double FSVRegionLifecycle::FadeSecondsLeft(const FZoneCoord& Coord, const FDateTime& Now) const
{
	const FSVZoneRuntimeState* Zone = Zones.Find(Coord);
	if (!Zone || Zone->State != EZoneState::Fade)
	{
		return -1.0;
	}
	return FMath::Max(0.0, (Zone->CollapseUtc - Now).GetTotalSeconds());
}
