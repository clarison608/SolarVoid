#include "SVRegionInfo.h"

#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "SVGameData.h"
#include "SVZoneTypes.h"

ASVRegionInfo::ASVRegionInfo()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.25f;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(1.0f);
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
}

void ASVRegionInfo::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVRegionInfo, PhaseAtRef);
	DOREPLIFETIME(ASVRegionInfo, RefServerTime);
	DOREPLIFETIME(ASVRegionInfo, CycleSeconds);
	DOREPLIFETIME(ASVRegionInfo, DayFraction);
}

ASVRegionInfo* ASVRegionInfo::Find(const UWorld* World)
{
	if (World)
	{
		for (TActorIterator<ASVRegionInfo> It(const_cast<UWorld*>(World)); It; ++It)
		{
			return *It;
		}
	}
	return nullptr;
}

double ASVRegionInfo::ServerTimeNow() const
{
	const UWorld* World = GetWorld();
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : (World ? World->GetTimeSeconds() : 0.0);
}

void ASVRegionInfo::ServerSetClock(double PhaseNow, double InCycleSeconds, double InDayFraction)
{
	PhaseAtRef = PhaseNow;
	RefServerTime = ServerTimeNow();
	CycleSeconds = InCycleSeconds;
	DayFraction = InDayFraction;
	ForceNetUpdate();
}

double ASVRegionInfo::GetPhase() const
{
	if (CycleSeconds <= 0.0)
	{
		return 0.0;
	}
	const double Phase = PhaseAtRef + (ServerTimeNow() - RefServerTime) / CycleSeconds;
	return Phase - FMath::FloorToDouble(Phase);
}

bool ASVRegionInfo::IsDay() const
{
	return SolarVoid::DayClock::IsDay(GetPhase(), DayFraction);
}

double ASVRegionInfo::GetPhaseAt(double ServerTime) const
{
	if (CycleSeconds <= 0.0)
	{
		return 0.0;
	}
	const double Phase = PhaseAtRef + (ServerTime - RefServerTime) / CycleSeconds;
	return Phase - FMath::FloorToDouble(Phase);
}

bool ASVRegionInfo::IsDayAt(double ServerTime) const
{
	return SolarVoid::DayClock::IsDay(GetPhaseAt(ServerTime), DayFraction);
}

void ASVRegionInfo::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (GetNetMode() != NM_DedicatedServer)
	{
		ApplySun();
	}
}

void ASVRegionInfo::ApplySun()
{
	if (!Sun.IsValid())
	{
		for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
		{
			Sun = *It;
			break;
		}
	}
	ADirectionalLight* Light = Sun.Get();
	if (!Light || CycleSeconds <= 0.0)
	{
		return;
	}
	const FSVLightingData& Lighting = FSVGameData::Get().Lighting;
	const double Phase = GetPhase();
	const double Elevation = SolarVoid::DayClock::SunElevationDeg(Phase, DayFraction, Lighting.SunPeakElevationDeg, Lighting.NightDepthDeg);
	// The sun crosses the sky from east to west over the day; at night a dim moon light stands in.
	const double Yaw = -90.0 + 180.0 * FMath::Clamp(Phase / FMath::Max(DayFraction, 1e-6), 0.0, 1.0);
	UDirectionalLightComponent* Component = Cast<UDirectionalLightComponent>(Light->GetLightComponent());
	if (!Component)
	{
		return;
	}
	if (Component->Mobility != EComponentMobility::Movable)
	{
		Component->SetMobility(EComponentMobility::Movable);
	}
	if (Elevation > 0.0)
	{
		Light->SetActorRotation(FRotator(-Elevation, Yaw, 0.0));
		Component->SetIntensity(Lighting.SunLux * FMath::Clamp(Elevation / 10.0, 0.05, 1.0));
	}
	else
	{
		Light->SetActorRotation(FRotator(-Lighting.MoonElevationDeg, Yaw + 180.0, 0.0));
		Component->SetIntensity(Lighting.MoonLux);
	}
}
