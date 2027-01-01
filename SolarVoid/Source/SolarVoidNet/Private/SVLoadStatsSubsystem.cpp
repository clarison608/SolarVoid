#include "SVLoadStatsSubsystem.h"

#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "HAL/PlatformMemory.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "EngineUtils.h"
#include "Misc/App.h"
#include "SolarVoidNetLog.h"

bool USVLoadStatsSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

void USVLoadStatsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const UWorld* World = GetWorld();
	bServer = World && World->GetNetMode() == NM_DedicatedServer;
	FParse::Value(FCommandLine::Get(), TEXT("SVLoadStatsSeconds="), WindowS);
	WindowS = FMath::Max(WindowS, 5.0);
	GameMs.Reserve(int32(WindowS * 35.0));
}

void USVLoadStatsSubsystem::Deinitialize()
{
	if (bServer && Frames > 0)
	{
		Log(TEXT("shutdown"));
	}
	Super::Deinitialize();
}

TStatId USVLoadStatsSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USVLoadStatsSubsystem, STATGROUP_Tickables);
}

void USVLoadStatsSubsystem::Sample()
{
	// Connections refresh their byte rates once a second; sample at that pace.
	const UNetDriver* Driver = GetWorld()->GetNetDriver();
	if (!Driver)
	{
		return;
	}
	int32 Players = 0;
	for (const UNetConnection* Conn : Driver->ClientConnections)
	{
		if (!Conn || !Conn->PlayerController)
		{
			continue;
		}
		++Players;
		const double Out = Conn->OutBytesPerSecond * 8.0 / 1000.0;
		OutKbpsSum += Out;
		OutKbpsMax = FMath::Max(OutKbpsMax, Out);
		InKbpsSum += Conn->InBytesPerSecond * 8.0 / 1000.0;
		++ConnSamples;
	}
	MaxPlayers = FMath::Max(MaxPlayers, Players);
	// Counted from the world, not the legacy network object list (empty under Iris).
	int32 NetActors = 0;
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		NetActors += (It->GetIsReplicated() && !It->GetTearOff()) ? 1 : 0;
	}
	NetActorsMax = FMath::Max(NetActorsMax, NetActors);
}

void USVLoadStatsSubsystem::Log(const TCHAR* Why)
{
	TArray<float> Sorted = GameMs;
	Sorted.Sort();
	double Sum = 0.0;
	for (const float M : Sorted) { Sum += M; }
	const float P99 = Sorted.IsEmpty() ? 0.0f : Sorted[FMath::Clamp(int32(Sorted.Num() * 0.99), 0, Sorted.Num() - 1)];
	const FPlatformMemoryStats Mem = FPlatformMemory::GetStats();
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVLoad (%s) players=%d tick_hz=%.1f frame_ms_avg=%.1f game_ms_avg=%.2f game_ms_p99=%.2f game_ms_max=%.2f out_kbps_avg=%.1f out_kbps_max=%.1f in_kbps_avg=%.1f net_actors=%d mem_mb=%.0f"),
		Why, MaxPlayers, FrameSeconds > 0.0 ? Frames / FrameSeconds : 0.0, Frames > 0 ? FrameSeconds * 1000.0 / Frames : 0.0,
		Sorted.IsEmpty() ? 0.0 : Sum / Sorted.Num(), P99, Sorted.IsEmpty() ? 0.0f : Sorted.Last(),
		ConnSamples > 0 ? OutKbpsSum / ConnSamples : 0.0, OutKbpsMax, ConnSamples > 0 ? InKbpsSum / ConnSamples : 0.0, NetActorsMax, Mem.UsedPhysical / (1024.0 * 1024.0));
	GameMs.Reset();
	FrameSeconds = 0.0;
	Frames = 0;
	OutKbpsSum = OutKbpsMax = InKbpsSum = 0.0;
	ConnSamples = 0;
	MaxPlayers = 0;
	NetActorsMax = 0;
}

void USVLoadStatsSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const double Now = FPlatformTime::Seconds();
	if (WindowStart == 0.0)
	{
		WindowStart = Now;
		NextSample = Now + 1.0;
		return;
	}
	// The frame's work: its length minus the idle wait that holds the tick to its rate (NetServerMaxTickRate).
	GameMs.Add(float(FMath::Max(0.0, FApp::GetDeltaTime() - FApp::GetIdleTime()) * 1000.0));
	FrameSeconds += FApp::GetDeltaTime();
	++Frames;
	if (Now >= NextSample)
	{
		NextSample = Now + 1.0;
		Sample();
	}
	if (Now - WindowStart >= WindowS)
	{
		WindowStart = Now;
		Log(TEXT("minute"));
	}
}