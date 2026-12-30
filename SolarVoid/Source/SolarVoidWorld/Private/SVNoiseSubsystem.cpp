#include "SVNoiseSubsystem.h"
#include "Engine/World.h"
#include "SolarVoidWorldLog.h"

void USVNoiseSubsystem::ReportNoise(const FVector& Location, float RadiusCm, AActor* Instigator, FName Type)
{
	FSVNoiseEvent Event;
	Event.Location = Location;
	Event.RadiusCm = RadiusCm;
	Event.Source = Type;
	Event.Instigator = Instigator;
	Event.ServerTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	// Keep a short history for debugging; listeners get every event as it happens.
	if (Recent.Num() >= 64)
	{
		Recent.RemoveAt(0);
	}
	Recent.Add(Event);
	UE_LOG(LogSolarVoidWorld, Verbose, TEXT("Noise %s at %s radius %.0f m"), *Type.ToString(), *Location.ToCompactString(), RadiusCm / 100.0f);
	OnNoise.Broadcast(Event);
}
