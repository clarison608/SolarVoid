#include "SVZoneManagerSubsystem.h"
#include "SVSaveFile.h"

#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "UObject/UObjectGlobals.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SVGameData.h"
#include "SVNoiseSubsystem.h"
#include "SVRegionInfo.h"
#include "SVSeed.h"
#include "SVZoneActor.h"
#include "SVZoneGenerator.h"
#include "SolarVoidWorldLog.h"

namespace
{
	constexpr double CmPerM = 100.0;

	const TCHAR* DeadName(EDeadZone Dead)
	{
		return Dead == EDeadZone::Grey ? TEXT("grey") : Dead == EDeadZone::Black ? TEXT("black") : TEXT("none");
	}

	USVZoneManagerSubsystem* ManagerFor(UWorld* World, FOutputDevice& Ar)
	{
		USVZoneManagerSubsystem* Manager = World ? World->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
		if (!Manager || !Manager->IsServerRunning())
		{
			Ar.Log(TEXT("No zone server is running in this world (run on the server, or use 'SVAdmin <command>' from a client)."));
			return nullptr;
		}
		return Manager;
	}

	bool ParseCoord(const TArray<FString>& Args, int32 First, FZoneCoord& Out)
	{
		if (Args.Num() < First + 2)
		{
			return false;
		}
		Out = FZoneCoord(FCString::Atoi(*Args[First]), FCString::Atoi(*Args[First + 1]));
		return true;
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdInfo(
		TEXT("sv.Zone.Info"), TEXT("sv.Zone.Info [x y]: zone state, timers and generation details (all zones without arguments)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			if (USVZoneManagerSubsystem* M = ManagerFor(World, Ar))
			{
				FZoneCoord Coord;
				Ar.Log(ParseCoord(Args, 0, Coord) ? M->DebugInfo(Coord) : M->DebugList());
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdSetCollapseIn(
		TEXT("sv.Zone.SetCollapseIn"), TEXT("sv.Zone.SetCollapseIn x y seconds: move the zone's collapse to this many real seconds from now."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FZoneCoord Coord;
			if (USVZoneManagerSubsystem* M = ManagerFor(World, Ar))
			{
				Ar.Log(ParseCoord(Args, 0, Coord) && Args.Num() >= 3 ? M->DebugSetCollapseIn(Coord, FCString::Atod(*Args[2])) : FString(TEXT("usage: sv.Zone.SetCollapseIn x y seconds")));
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdCollapse(
		TEXT("sv.Zone.Collapse"), TEXT("sv.Zone.Collapse x y: collapse the zone now."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FZoneCoord Coord;
			if (USVZoneManagerSubsystem* M = ManagerFor(World, Ar))
			{
				Ar.Log(ParseCoord(Args, 0, Coord) ? M->DebugSetCollapseIn(Coord, 0.0) : FString(TEXT("usage: sv.Zone.Collapse x y")));
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdForceDead(
		TEXT("sv.Zone.ForceDead"), TEXT("sv.Zone.ForceDead x y grey|black: collapse the zone now and rebuild it as that dead zone."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FZoneCoord Coord;
			if (USVZoneManagerSubsystem* M = ManagerFor(World, Ar))
			{
				if (!ParseCoord(Args, 0, Coord) || Args.Num() < 3)
				{
					Ar.Log(TEXT("usage: sv.Zone.ForceDead x y grey|black"));
					return;
				}
				Ar.Log(M->DebugForceDead(Coord, Args[2].Equals(TEXT("black"), ESearchCase::IgnoreCase) ? EDeadZone::Black : EDeadZone::Grey));
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdForceFail(
		TEXT("sv.Zone.ForceFail"), TEXT("sv.Zone.ForceFail x y ground|buildings: collapse now; every generation attempt of the rebuild fails at that stage."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FZoneCoord Coord;
			if (USVZoneManagerSubsystem* M = ManagerFor(World, Ar))
			{
				if (!ParseCoord(Args, 0, Coord) || Args.Num() < 3)
				{
					Ar.Log(TEXT("usage: sv.Zone.ForceFail x y ground|buildings"));
					return;
				}
				Ar.Log(M->DebugForceFail(Coord, Args[2].Equals(TEXT("ground"), ESearchCase::IgnoreCase) ? ESVForceFail::Ground : ESVForceFail::Buildings));
			}
		}));
}

bool USVZoneManagerSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

bool USVZoneManagerSubsystem::IsZoneWorld(const UWorld* World)
{
	if (!World || !FSVGameData::IsGlobalValid())
	{
		return false;
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("SVZones")))
	{
		return true;
	}
	const FString MapPath = FSVGameData::Get().Region.MapPath;
	FString Package = World->GetOutermost()->GetName();
	Package = UWorld::RemovePIEPrefix(Package);
	return !MapPath.IsEmpty() && (Package == MapPath || Package.EndsWith(FPaths::GetBaseFilename(MapPath)));
}

double USVZoneManagerSubsystem::FadeDepthAt(const FVector& Where, double ServerNow, double* OutLeftHere) const
{
	if (OutLeftHere)
	{
		*OutLeftHere = -1.0;
	}
	if (!FSVGameData::IsGlobalValid())
	{
		return 0.0;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FZoneCoord Here = FSVZoneGrid::FromSettings(Data.Server).WorldToZone(Where);
	const double FadeSeconds = Data.Server.FadeMinutes * 60.0 / FMath::Max(Data.Server.TimeScale, 1e-6);
	const FZoneCoord Around[5] = { Here, FZoneCoord(Here.X + 1, Here.Y), FZoneCoord(Here.X - 1, Here.Y), FZoneCoord(Here.X, Here.Y + 1), FZoneCoord(Here.X, Here.Y - 1) };
	double Depth = 0.0;
	for (int32 K = 0; K < 5; ++K)
	{
		const ASVZoneActor* Near = FindZoneActor(Around[K]);
		if (!Near || Near->GetPublicState().State != EZoneState::Fade)
		{
			continue;
		}
		const double Left = Near->GetPublicState().CollapseAtServerTime - ServerNow;
		const double Progress = FMath::Clamp(1.0 - Left / FMath::Max(FadeSeconds, 1e-6), 0.0, 1.0);
		Depth = FMath::Max(Depth, Progress * (K == 0 ? 1.0 : Data.Lighting.FadeNeighbourDrain));
		if (K == 0 && OutLeftHere)
		{
			*OutLeftHere = FMath::Max(0.0, Left);
		}
	}
	return Depth;
}

TStatId USVZoneManagerSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USVZoneManagerSubsystem, STATGROUP_Tickables);
}

void USVZoneManagerSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (FSVGameData::IsGlobalValid())
	{
		Grid = FSVZoneGrid::FromSettings(FSVGameData::Get().Server);
	}
	if (IsZoneWorld(&InWorld))
	{
		PreGCHandle = FCoreUObjectDelegates::GetPreGarbageCollectDelegate().AddUObject(this, &USVZoneManagerSubsystem::OnPreGC);
		PostGCHandle = FCoreUObjectDelegates::GetPostGarbageCollect().AddUObject(this, &USVZoneManagerSubsystem::OnPostGC);
		if (InWorld.GetNetMode() == NM_Client)
		{
			bClientStats = true;
		}
		else
		{
			StartServer(InWorld);
		}
	}
}

void USVZoneManagerSubsystem::OnPreGC()
{
	GCStartedAt = FPlatformTime::Seconds();
}

void USVZoneManagerSubsystem::OnPostGC()
{
	LastGCMs = (FPlatformTime::Seconds() - GCStartedAt) * 1000.0;
	LastGCFrame = GFrameCounter;
	for (FSVZoneStats* S : { &Stats, &MinuteStats })
	{
		S->LongestGCMs = FMath::Max(S->LongestGCMs, LastGCMs);
	}
}

bool USVZoneManagerSubsystem::CanDoSwapWork() const
{
	const FSVGenerationSettings& G = FSVGameData::Get().Zones.Generation;
	if (BodiesFrame == GFrameCounter && BodiesThisFrame >= G.MaxBodiesPerComponent)
	{
		return false;
	}
	return LastSwapFrame != GFrameCounter || SwapWorkMs < G.SwapFrameBudgetMs;
}

void USVZoneManagerSubsystem::NoteBodies(int32 Count)
{
	if (BodiesFrame != GFrameCounter)
	{
		BodiesFrame = GFrameCounter;
		BodiesThisFrame = 0;
	}
	BodiesThisFrame += Count;
}

void USVZoneManagerSubsystem::OnZoneContentBuilt(const ASVZoneActor& Actor)
{
	if (!bServerRunning)
	{
		ClientBuilds += 1;
		return;
	}
	for (FSVZoneStats* S : { &Stats, &MinuteStats })
	{
		S->LongestBuildMs = FMath::Max(S->LongestBuildMs, Actor.GetLastLongestStepMs());
	}
	UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone content ready %s: game thread %.1f ms in steps, longest step %.1f ms"),
		*Actor.GetPublicState().Coord.ToString(), Actor.GetLastBuildMs(), Actor.GetLastLongestStepMs());
}

void USVZoneManagerSubsystem::QueueSwapWork(const TCHAR* Label, TFunction<bool()> Step)
{
	SwapJobs.Add({ Label, MoveTemp(Step) });
}

void USVZoneManagerSubsystem::FlushSwapWork()
{
	if (bFlushingSwapWork)
	{
		return;
	}
	bFlushingSwapWork = true;
	for (int32 Guard = 0; !SwapJobs.IsEmpty() && Guard < 100000; ++Guard)
	{
		if (SwapJobs[0].Step())
		{
			SwapJobs.RemoveAt(0);
		}
	}
	bFlushingSwapWork = false;
}

void USVZoneManagerSubsystem::MarkSwapFrame(double WorkMs)
{
	if (bInUrgentBuild)
	{
		return;
	}
	if (LastSwapFrame != GFrameCounter)
	{
		SwapItems = 0;
		SwapWorkMs = 0.0;
	}
	SwapItems += 1;
	SwapWorkMs += WorkMs;
	LastSwapFrame = GFrameCounter;
}

void USVZoneManagerSubsystem::Deinitialize()
{
	FCoreUObjectDelegates::GetPreGarbageCollectDelegate().Remove(PreGCHandle);
	FCoreUObjectDelegates::GetPostGarbageCollect().Remove(PostGCHandle);
	for (FPendingBuild& Build : Pending)
	{
		Build.Task.Wait();
	}
	Pending.Reset();
	if (bServerRunning)
	{
		LogStats(); // the part minute (short test runs end before a full one)
		SaveState();
		bServerRunning = false;
	}
	else if (bPlaying)
	{
		LogClientStats();
	}
	Super::Deinitialize();
}

double USVZoneManagerSubsystem::ServerTimeNow() const
{
	const UWorld* World = GetWorld();
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : (World ? World->GetTimeSeconds() : 0.0);
}

void USVZoneManagerSubsystem::StartServer(UWorld& World)
{
	const FSVGameData& Data = FSVGameData::Get();
	FString Override;
	SavePath = FParse::Value(FCommandLine::Get(), TEXT("SVZoneSave="), Override) ? Override : FPaths::ProjectSavedDir() / TEXT("SolarVoid/zones.json");

	TMap<FZoneCoord, FSVZoneRuntimeState> Saved;
	if (!FParse::Param(FCommandLine::Get(), TEXT("SVZoneFresh")))
	{
		LoadState(Saved);
	}
	if (SecretSeed == 0)
	{
		// Server-only secret for loot and spawns; never sent to clients (GAME_SPEC 10).
		SecretSeed = (uint64(FMath::Rand32()) << 32) ^ uint64(FMath::Rand32()) ^ uint64(FDateTime::UtcNow().GetTicks());
	}
	Lifecycle.Init(Data, Saved);

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	RegionInfo = World.SpawnActor<ASVRegionInfo>(ASVRegionInfo::StaticClass(), FTransform::Identity, Params);
	const double CycleSeconds = Data.Server.DayCycleMinutes * 60.0 / Data.Server.TimeScale;
	const double DayFraction = Data.Server.DayMinutes / FMath::Max(Data.Server.DayCycleMinutes, 1e-6);
	RegionInfo->ServerSetClock(SolarVoid::DayClock::Phase(Now(), CycleSeconds), CycleSeconds, DayFraction);

	for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Lifecycle.GetZones())
	{
		ASVZoneActor* Actor = World.SpawnActor<ASVZoneActor>(ASVZoneActor::StaticClass(), FTransform(Grid.ZoneOrigin(Pair.Key)), Params);
		Actors.Add(Pair.Key, Actor);
	}
	bServerRunning = true;
	UE_LOG(LogSolarVoidWorld, Log, TEXT("SolarVoid zones starting: region %s, %d zones, time scale %.1f, save %s"),
		*Data.Region.Name.ToString(), Lifecycle.GetZones().Num(), Data.Server.TimeScale, *SavePath);

	for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Lifecycle.GetZones())
	{
		const FSVZoneRuntimeState& Zone = Pair.Value;
		if (Zone.State == EZoneState::Rebuilding)
		{
			StartGeneration(Pair.Key, false);
		}
		else if (SolarVoid::ZoneClock::IsActive(Zone.State))
		{
			// Rebuild the saved generation exactly; timers carry on from the save.
			StartGeneration(Pair.Key, true);
		}
		else
		{
			SyncActor(Pair.Key);
		}
	}
}

void USVZoneManagerSubsystem::StartGeneration(const FZoneCoord& Coord, bool bReplay)
{
	const FSVZoneRuntimeState* Zone = Lifecycle.Find(Coord);
	if (!Zone)
	{
		return;
	}
	FSVGenRequest Request;
	Request.WorldSeed = FSVGameData::Get().Server.WorldSeed;
	Request.Coord = Coord;
	Request.Generation = Zone->Generation;
	Request.ProfileType = Zone->ProfileType;
	Request.SecretSeed = SecretSeed;
	Request.bServerContent = true;
	if (bReplay)
	{
		Request.ReplayDead = Zone->DeadZone;
		Request.ReplayAttempt = Zone->DeadZone == EDeadZone::None ? Zone->Attempt : INDEX_NONE;
	}
	else
	{
		Request.ForceFail = Zone->ForceFail;
		Request.ForceDead = Zone->ForceDead;
	}
	FPendingBuild& Build = Pending.AddDefaulted_GetRef();
	Build.Coord = Coord;
	Build.Generation = Zone->Generation;
	Build.bReplay = bReplay;
	Build.StartedAt = FPlatformTime::Seconds();
	Build.Task = UE::Tasks::Launch(TEXT("SVZoneGenerate"), [Request]() -> TSharedPtr<FSVZoneLayout>
	{
		return MakeShared<FSVZoneLayout>(FSVZoneGenerator::Generate(FSVGameData::Get(), Request));
	});
	if (ASVZoneActor* Actor = FindZoneActor(Coord))
	{
		if (!bReplay)
		{
			Actor->ServerSetState(EZoneState::Rebuilding, 0.0);
		}
	}
}

void USVZoneManagerSubsystem::FinishBuild(FPendingBuild& Build)
{
	TSharedPtr<FSVZoneLayout> Layout = Build.Task.GetResult();
	FSVZoneRuntimeState* Zone = Lifecycle.Find(Build.Coord);
	ASVZoneActor* Actor = FindZoneActor(Build.Coord);
	if (!Layout.IsValid() || !Zone || !Actor || Zone->Generation != Build.Generation)
	{
		return;
	}
	const double WallMs = (FPlatformTime::Seconds() - Build.StartedAt) * 1000.0;
	if (!Build.bReplay)
	{
		Lifecycle.FinishRebuild(Build.Coord, Layout->Attempt, Layout->DeadZone, Now());
	}
	Zone->GeneratorVersion = Layout->GeneratorVersion;

	FSVZonePublicState State;
	State.Coord = Build.Coord;
	State.ProfileType = Zone->ProfileType;
	State.WorldSeed = int64(FSVGameData::Get().Server.WorldSeed);
	State.Generation = Zone->Generation;
	State.GeneratorVersion = Layout->GeneratorVersion;
	State.Attempt = Layout->Attempt;
	State.DeadZone = Layout->DeadZone;
	State.State = Zone->State;
	// A restored zone keeps an old collapse animation finished; a new one starts it now.
	State.BuiltAtServerTime = Build.bReplay ? ServerTimeNow() - 3600.0 : ServerTimeNow();
	const double ApplyStart = FPlatformTime::Seconds();
	Actor->ServerApplyLayout(Layout, State);
	const double ApplyMs = (FPlatformTime::Seconds() - ApplyStart) * 1000.0;
	SyncActor(Build.Coord);

	Stats.Builds += 1;
	Stats.DeadZones += Layout->DeadZone != EDeadZone::None ? 1 : 0;
	for (FSVZoneStats* S : { &Stats, &MinuteStats })
	{
		S->LongestGenerationMs = FMath::Max(S->LongestGenerationMs, Layout->GenerationMs);
	}

	UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone built %s %s gen %d attempt %d dead %s hash %016llx: generate %.1f ms (wall %.1f ms), %d buildings, %d rubble, %d loot, %d spawns%s"),
		*Build.Coord.ToString(), *Zone->ProfileType.ToString(), Zone->Generation, Layout->Attempt, DeadName(Layout->DeadZone), Layout->VisualHash,
		Layout->GenerationMs, WallMs, Layout->Buildings.Num(), Layout->Rubble.Num(), Layout->LootContainers.Num(), Layout->SpawnPoints.Num(),
		Build.bReplay ? TEXT(" (restored)") : TEXT(""));
	for (const FString& Failure : Layout->AttemptFailures)
	{
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone %s gen %d %s"), *Build.Coord.ToString(), Zone->Generation, *Failure);
	}
	if (Layout->DeadZone != EDeadZone::None && !Build.bReplay)
	{
		UE_LOG(LogSolarVoidWorld, Warning, TEXT("SVZone %s gen %d became a %s zone"), *Build.Coord.ToString(), Zone->Generation, DeadName(Layout->DeadZone));
	}

	// Cut buildings collapse as the zone appears, and that is loud.
	if (!Build.bReplay && !Layout->Rubble.IsEmpty())
	{
		if (USVNoiseSubsystem* Noise = GetWorld()->GetSubsystem<USVNoiseSubsystem>())
		{
			TSet<int32> Done;
			for (const FSVRubblePiece& Piece : Layout->Rubble)
			{
				if (!Done.Contains(Piece.Building))
				{
					Done.Add(Piece.Building);
					Noise->ReportNoise(Actor->GetActorLocation() + Piece.StartCenter * CmPerM, FSVGameData::Get().Zones.Generation.CollapseNoiseRadiusM * CmPerM, Actor, TEXT("building_collapse"));
				}
			}
		}
	}
	const double SaveStart = FPlatformTime::Seconds();
	SaveState();
	const double HooksStart = FPlatformTime::Seconds();
	OnZoneBuilt.Broadcast(Build.Coord, Build.bReplay);
	UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone applied %s: layout %.1f ms, save %.1f ms, zone-built hooks %.1f ms"), *Build.Coord.ToString(),
		ApplyMs, (HooksStart - SaveStart) * 1000.0, (FPlatformTime::Seconds() - HooksStart) * 1000.0);
}

void USVZoneManagerSubsystem::SyncActor(const FZoneCoord& Coord)
{
	ASVZoneActor* Actor = FindZoneActor(Coord);
	const FSVZoneRuntimeState* Zone = Lifecycle.Find(Coord);
	if (!Actor || !Zone)
	{
		return;
	}
	double CollapseAt = 0.0;
	if (Zone->State == EZoneState::Fade)
	{
		const double Wanted = ServerTimeNow() + (Zone->CollapseUtc - Now()).GetTotalSeconds();
		const double* Sent = SentCollapseTime.Find(Coord);
		CollapseAt = (Sent && FMath::Abs(*Sent - Wanted) < 0.5) ? *Sent : Wanted;
		SentCollapseTime.Add(Coord, CollapseAt);
	}
	else
	{
		SentCollapseTime.Remove(Coord);
	}
	// Rebuilding with no task yet is shown as Void until the new world is ready.
	Actor->ServerSetState(Zone->State, CollapseAt);
}

void USVZoneManagerSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	// DeltaTime is the length of the previous frame: charge it to what that frame did.
	const double FrameMs = DeltaTime * 1000.0;
	const uint64 PreviousFrame = GFrameCounter - 1;
	// A frame with an urgent build (a player arrived in an unbuilt zone) and the two after it are a loading pause, and so is
	// start-up: none of them counts as a swap hitch (they are still logged below).
	const bool bAfterUrgent = LastUrgentFrame != MAX_uint64 && PreviousFrame >= LastUrgentFrame && PreviousFrame - LastUrgentFrame <= 2;
	const bool bSwapFrame = LastSwapFrame == PreviousFrame && !bAfterUrgent && bPlaying;
	const bool bGCFrame = LastGCFrame == PreviousFrame;
	PrevSwapItems = bSwapFrame ? SwapItems : 0;
	PrevSwapWorkMs = bSwapFrame ? SwapWorkMs : 0.0;
	for (FSVZoneStats* S : { &Stats, &MinuteStats })
	{
		S->LongestFrameMs = FMath::Max(S->LongestFrameMs, FrameMs);
		if (bSwapFrame)
		{
			S->LongestSwapFrameMs = FMath::Max(S->LongestSwapFrameMs, FrameMs);
			if (!bGCFrame)
			{
				S->LongestSwapFrameNoGCMs = FMath::Max(S->LongestSwapFrameNoGCMs, FrameMs);
			}
		}
	}
	if (FrameMs > 50.0 && LastSwapFrame == PreviousFrame && !bSwapFrame)
	{
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVHitch frame %.1f ms during start-up or a loading pause (urgent build, or a player joined, appeared or teleported): not counted"), FrameMs);
	}
	if (FrameMs > 50.0 && (bSwapFrame || bGCFrame))
	{
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVHitch frame %.1f ms: zone swap %s (%d items, %.1f ms timed), garbage collection %s"),
			FrameMs, bSwapFrame ? TEXT("yes") : TEXT("no"), PrevSwapItems, PrevSwapWorkMs, bGCFrame ? *FString::Printf(TEXT("%.1f ms"), LastGCMs) : TEXT("no"));
	}

	UpdateStreaming();

	if (!bServerRunning)
	{
		const double Wall = FPlatformTime::Seconds();
		if (Wall >= NextStatsAt)
		{
			if (NextStatsAt > 0.0)
			{
				LogClientStats();
			}
			NextStatsAt = Wall + 60.0;
		}
		return;
	}

	TickGhosts();
	// One finished layout per frame (M6.7: with no shapes to build, all 25 used to arrive in one frame, a 0.9 s hitch).
	for (int32 K = Pending.Num() - 1; K >= 0; --K)
	{
		if (Pending[K].Task.IsCompleted())
		{
			FPendingBuild Build = MoveTemp(Pending[K]);
			Pending.RemoveAt(K);
			const double FinishStart = FPlatformTime::Seconds();
			FinishBuild(Build);
			MarkSwapFrame((FPlatformTime::Seconds() - FinishStart) * 1000.0);
			break;
		}
	}
	// Queued zone set-up, a piece at a time within the budget (at least one piece a frame).
	while (!SwapJobs.IsEmpty() && CanDoSwapWork())
	{
		const double JobStart = FPlatformTime::Seconds();
		const bool bDone = SwapJobs[0].Step();
		MarkSwapFrame((FPlatformTime::Seconds() - JobStart) * 1000.0);
		if (bDone)
		{
			SwapJobs.RemoveAt(0);
		}
	}
	if (bAnyFirstBuildPending)
	{
		bAnyFirstBuildPending = false;
		for (const TPair<FZoneCoord, TWeakObjectPtr<ASVZoneActor>>& Pair : Actors)
		{
			// M6.7: a zone counts once its layout exists; shapes are built only near players.
			bAnyFirstBuildPending |= !Pair.Value.IsValid() || !Pair.Value->HasLayout();
		}
		bAnyFirstBuildPending &= !Pending.IsEmpty();
		bAnyFirstBuildPending |= !SwapJobs.IsEmpty();
		if (!bAnyFirstBuildPending)
		{
			bPlaying = true;
			MinuteStats = FSVZoneStats();
			UE_LOG(LogSolarVoidWorld, Log, TEXT("SolarVoid zones ready: %d zones built"), Stats.Builds);
		}
	}

	const FSVLifecycleEvents Events = Lifecycle.Step(Now());
	for (const FZoneCoord& Coord : Events.FadeStarted)
	{
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone %s entered Fade (%.1f s left)"), *Coord.ToString(), Lifecycle.FadeSecondsLeft(Coord, Now()));
		OnZoneFadeStarted.Broadcast(Coord);
	}
	for (const FZoneCoord& Coord : Events.Collapsed)
	{
		Stats.Collapses += 1;
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVZone %s collapsed (gen %d)"), *Coord.ToString(), Lifecycle.Find(Coord)->Generation);
		const double CollapseStart = FPlatformTime::Seconds();
		SyncActor(Coord);
		OnZoneCollapsed.Broadcast(Coord);
		MarkSwapFrame((FPlatformTime::Seconds() - CollapseStart) * 1000.0);
	}
	for (const FZoneCoord& Coord : Events.RebuildStarted)
	{
		StartGeneration(Coord, false);
	}
	for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Lifecycle.GetZones())
	{
		if (Pair.Value.State != EZoneState::Rebuilding)
		{
			SyncActor(Pair.Key);
		}
	}
	if (!Events.Collapsed.IsEmpty() || !Events.RebuildStarted.IsEmpty())
	{
		SaveState();
	}

	const double Wall = FPlatformTime::Seconds();
	if (Wall >= NextSaveAt)
	{
		NextSaveAt = Wall + 30.0;
		SaveState();
	}
	if (Wall >= NextStatsAt)
	{
		if (NextStatsAt > 0.0)
		{
			LogStats();
		}
		NextStatsAt = Wall + 60.0;
	}
}

void USVZoneManagerSubsystem::LogClientStats()
{
	UE_LOG(LogSolarVoidWorld, Log, TEXT("SVClientSoak zone_builds=%d longest_frame_ms=%.1f longest_gc_ms=%.1f longest_swap_frame_ms=%.1f longest_swap_frame_nogc_ms=%.1f shown=%d stream_drops=%d urgent=%d mem_mb=%.1f"),
		ClientBuilds, MinuteStats.LongestFrameMs, MinuteStats.LongestGCMs, MinuteStats.LongestSwapFrameMs, MinuteStats.LongestSwapFrameNoGCMs,
		NumZonesShown(), StreamDrops, UrgentBuilds, FPlatformMemory::GetStats().UsedPhysical / (1024.0 * 1024.0));
	MinuteStats = FSVZoneStats();
}

void USVZoneManagerSubsystem::LogStats()
{
	const FPlatformMemoryStats Memory = FPlatformMemory::GetStats();
	int32 Active = 0;
	int32 Dead = 0;
	for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Lifecycle.GetZones())
	{
		Active += SolarVoid::ZoneClock::IsActive(Pair.Value.State) ? 1 : 0;
		Dead += Pair.Value.DeadZone != EDeadZone::None ? 1 : 0;
	}
	UE_LOG(LogSolarVoidWorld, Log, TEXT("SVSoak mem_mb=%.1f builds=%d collapses=%d active=%d dead=%d longest_frame_ms=%.1f longest_generation_ms=%.1f longest_build_ms=%.1f longest_gc_ms=%.1f longest_swap_frame_ms=%.1f longest_swap_frame_nogc_ms=%.1f shown=%d stream_drops=%d urgent=%d"),
		Memory.UsedPhysical / (1024.0 * 1024.0), Stats.Builds, Stats.Collapses, Active, Dead,
		MinuteStats.LongestFrameMs, MinuteStats.LongestGenerationMs, MinuteStats.LongestBuildMs,
		MinuteStats.LongestGCMs, MinuteStats.LongestSwapFrameMs, MinuteStats.LongestSwapFrameNoGCMs,
		NumZonesShown(), StreamDrops, UrgentBuilds);
	MinuteStats = FSVZoneStats();
}

ASVZoneActor* USVZoneManagerSubsystem::FindZoneActor(const FZoneCoord& Coord) const
{
	if (const TWeakObjectPtr<ASVZoneActor>* Found = Actors.Find(Coord))
	{
		return Found->Get();
	}
	// Clients find the replicated actors by coordinate. (Not the server: its other zone actors are M7.4 ghosts of zones
	// another Region owns, which FindGhostZone returns.)
	if (UWorld* World = bServerRunning ? nullptr : GetWorld())
	{
		for (TActorIterator<ASVZoneActor> It(World); It; ++It)
		{
			if (It->GetPublicState().Coord == Coord && It->GetPublicState().Generation > 0)
			{
				return *It;
			}
		}
	}
	return nullptr;
}

const FSVZoneRuntimeState* USVZoneManagerSubsystem::GetZoneState(const FZoneCoord& Coord) const
{
	return bServerRunning ? Lifecycle.Find(Coord) : nullptr;
}

bool USVZoneManagerSubsystem::IsWaitingForFirstBuild() const
{
	return bServerRunning && bAnyFirstBuildPending;
}

void USVZoneManagerSubsystem::ForEachZoneActor(TFunctionRef<void(ASVZoneActor&)> Fn) const
{
	if (bServerRunning)
	{
		for (const TPair<FZoneCoord, TWeakObjectPtr<ASVZoneActor>>& Pair : Actors)
		{
			if (ASVZoneActor* Actor = Pair.Value.Get())
			{
				Fn(*Actor);
			}
		}
		return;
	}
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<ASVZoneActor> It(World); It; ++It)
		{
			if (IsValid(*It) && It->GetPublicState().Generation > 0)
			{
				Fn(**It);
			}
		}
	}
}

void USVZoneManagerSubsystem::RequestArea(const FVector& WorldLocation, double Seconds)
{
	const double For = Seconds > 0.0 ? Seconds : FSVGameData::Get().Zones.Generation.StreamRequestS;
	const double Until = FPlatformTime::Seconds() + For;
	for (FAreaRequest& R : AreaRequests)
	{
		if (FVector::DistSquared(R.Location, WorldLocation) < 100.0 * 100.0)
		{
			R.Until = FMath::Max(R.Until, Until);
			return;
		}
	}
	AreaRequests.Add({ WorldLocation, Until });
}

bool USVZoneManagerSubsystem::IsAreaReady(const FVector& WorldLocation) const
{
	const ASVZoneActor* Actor = FindZoneActor(ZoneAt(WorldLocation));
	return Actor && Actor->HasWorld();
}

bool USVZoneManagerSubsystem::BuildZoneNow(const FZoneCoord& Coord)
{
	ASVZoneActor* Actor = FindZoneActor(Coord);
	if (!Actor || !Actor->HasLayout())
	{
		return false;
	}
	FarSince.Remove(Coord);
	if (!Actor->HasWorld())
	{
		const double Start = FPlatformTime::Seconds();
		Actor->SetStepsDrivenByManager(true);
		Actor->SetContentWanted(true);
		bInUrgentBuild = true;
		Actor->FinishBuildNow();
		bInUrgentBuild = false;
		LastUrgentFrame = GFrameCounter;
		++UrgentBuilds;
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVStream urgent build %s: %.1f ms"), *Coord.ToString(), (FPlatformTime::Seconds() - Start) * 1000.0);
	}
	return Actor->HasWorld();
}

int32 USVZoneManagerSubsystem::NumZonesShown() const
{
	int32 Shown = 0;
	ForEachZoneActor([&Shown](ASVZoneActor& Actor) { Shown += Actor.HasOrBuildsContent() ? 1 : 0; });
	return Shown;
}

void USVZoneManagerSubsystem::UpdateStreaming()
{
	UWorld* World = GetWorld();
	if (!World || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGenerationSettings& G = FSVGameData::Get().Zones.Generation;
	const double Wall = FPlatformTime::Seconds();

	// Where players are: on the server every player's body; on a client only its own (or its camera while it has no body).
	TArray<FVector> Focus;
	TArray<FVector> Bodies;
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		const APlayerController* PC = It->Get();
		if (!PC || (!bServerRunning && !PC->IsLocalController()))
		{
			continue;
		}
		if (!LastControllers.Contains(PC))
		{
			LastUrgentFrame = GFrameCounter; // a player joining is a loading pause too
		}
		SeenControllers.Add(PC);
		if (const APawn* Pawn = PC->GetPawn())
		{
			Focus.Add(Pawn->GetActorLocation());
			Bodies.Add(Pawn->GetActorLocation());
			// A body that just appeared (join, respawn) or jumped (teleport) is a loading pause, like an urgent build: this
			// frame and the next two are logged but not counted as swap hitches.
			const FVector* Before = LastBodyAt.Find(Pawn);
			if (!Before || FVector::DistSquared(*Before, Pawn->GetActorLocation()) > FMath::Square(100.0 * CmPerM))
			{
				LastUrgentFrame = GFrameCounter;
			}
			SeenBodies.Add(Pawn, Pawn->GetActorLocation());
		}
		else if (!bServerRunning && PC->PlayerCameraManager && !PC->PlayerCameraManager->GetCameraLocation().IsNearlyZero(1.0))
		{
			Focus.Add(PC->PlayerCameraManager->GetCameraLocation());
		}
	}
	LastBodyAt = MoveTemp(SeenBodies);
	SeenBodies.Reset();
	LastControllers = MoveTemp(SeenControllers);
	SeenControllers.Reset();
	if (!bServerRunning && !Bodies.IsEmpty())
	{
		FirstBodyAt = FirstBodyAt > 0.0 ? FirstBodyAt : Wall;
		if (!bPlaying && Wall - FirstBodyAt >= 5.0)
		{
			bPlaying = true;
			MinuteStats = FSVZoneStats();
		}
	}
	AreaRequests.RemoveAll([Wall](const FAreaRequest& R) { return R.Until < Wall; });
	for (const FAreaRequest& R : AreaRequests)
	{
		Focus.Add(R.Location);
	}

	const double SizeCm = Grid.ZoneSizeCm();
	const double RadiusCm = G.StreamRadiusM * 100.0;
	const double KeepCm = (G.StreamRadiusM + G.StreamDropExtraM) * 100.0;
	TArray<TPair<double, ASVZoneActor*>> Order;
	ForEachZoneActor([&](ASVZoneActor& Actor)
	{
		const FZoneCoord Coord = Actor.GetPublicState().Coord;
		const FVector Origin = Actor.GetActorLocation();
		double Nearest = TNumericLimits<double>::Max();
		for (const FVector& P : Focus)
		{
			const double DX = FMath::Max3(Origin.X - P.X, 0.0, P.X - (Origin.X + SizeCm));
			const double DY = FMath::Max3(Origin.Y - P.Y, 0.0, P.Y - (Origin.Y + SizeCm));
			Nearest = FMath::Min(Nearest, FMath::Sqrt(DX * DX + DY * DY));
		}
		// A zone this machine has not decided on yet is decided at once; after that a far zone waits drop_delay_s.
		const bool bFirst = !Actor.IsStepsDrivenByManager();
		Actor.SetStepsDrivenByManager(true);
		if (Nearest <= RadiusCm)
		{
			FarSince.Remove(Coord);
			Actor.SetContentWanted(true);
		}
		else if (Nearest > KeepCm && Actor.IsContentWanted())
		{
			const double Since = FarSince.FindOrAdd(Coord, Wall);
			if (bFirst || Wall - Since >= G.StreamDropDelayS)
			{
				FarSince.Remove(Coord);
				const bool bHadContent = Actor.HasOrBuildsContent();
				Actor.SetContentWanted(false);
				if (bHadContent)
				{
					++StreamDrops;
					UE_LOG(LogSolarVoidWorld, Log, TEXT("SVStream dropped %s (nearest player %s)"), *Coord.ToString(), Nearest < 1.0e12 ? *FString::Printf(TEXT("%.0f m"), Nearest / 100.0) : TEXT("none"));
				}
			}
		}
		else
		{
			FarSince.Remove(Coord);
		}
		if (Actor.HasPendingSteps())
		{
			// Wanted zones first, nearest first; clearing a dropped zone waits until nothing nearby is building.
			Order.Add({ Actor.IsContentWanted() ? Nearest : 1.0e12 + Nearest, &Actor });
		}
	});

	// M7.4: ghost zones stream like this Region's own (players near the border see across it).
	for (const TPair<FZoneCoord, FGhostZone>& Pair : Ghosts)
	{
		ASVZoneActor* Actor = Pair.Value.Actor.Get();
		if (!Actor || !Actor->HasLayout())
		{
			continue;
		}
		const FVector Origin = Actor->GetActorLocation();
		double Nearest = TNumericLimits<double>::Max();
		for (const FVector& P : Focus)
		{
			const double DX = FMath::Max3(Origin.X - P.X, 0.0, P.X - (Origin.X + SizeCm));
			const double DY = FMath::Max3(Origin.Y - P.Y, 0.0, P.Y - (Origin.Y + SizeCm));
			Nearest = FMath::Min(Nearest, FMath::Sqrt(DX * DX + DY * DY));
		}
		Actor->SetStepsDrivenByManager(true);
		if (Nearest <= RadiusCm)
		{
			Actor->SetContentWanted(true);
		}
		else if (Nearest > KeepCm)
		{
			Actor->SetContentWanted(false);
		}
		if (Actor->HasPendingSteps())
		{
			Order.Add({ Actor->IsContentWanted() ? Nearest : 1.0e12 + Nearest, Actor });
		}
	}

	// A player standing in a zone with no shapes here (a teleport, a spawn): build it now rather than let them fall.
	for (const FVector& P : Bodies)
	{
		if (ASVZoneActor* Ghost = FindGhostZone(ZoneAt(P)))
		{
			// M7.4: a player just over the line (inside the handoff margin) stands on a ghost zone.
			if (Ghost->HasLayout() && !Ghost->HasWorld())
			{
				Ghost->SetStepsDrivenByManager(true);
				Ghost->SetContentWanted(true);
				Ghost->FinishBuildNow();
			}
			continue;
		}
		ASVZoneActor* Under = FindZoneActor(ZoneAt(P));
		if (Under && Under->HasLayout() && !Under->HasWorld())
		{
			BuildZoneNow(Under->GetPublicState().Coord);
		}
	}

	Order.Sort([](const TPair<double, ASVZoneActor*>& A, const TPair<double, ASVZoneActor*>& B) { return A.Key < B.Key; });
	for (const TPair<double, ASVZoneActor*>& Entry : Order)
	{
		if (!CanDoSwapWork())
		{
			break;
		}
		Entry.Value->RunSteps();
	}
}

const FName USVZoneManagerSubsystem::BlocksSpawnTag(TEXT("SVBlocksSpawn"));

bool USVZoneManagerSubsystem::IsSpawnBlocked(const FVector& Location, double ClearanceCm) const
{
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		if (It->ActorHasTag(BlocksSpawnTag) && FVector::Dist2D(It->GetActorLocation(), Location) < ClearanceCm)
		{
			return true;
		}
	}
	return false;
}

bool USVZoneManagerSubsystem::FindGroundNear(const FZoneCoord& Coord, const FVector2D& LocalM, FVector& OutLocation, bool bRequireWorld) const
{
	// Without bRequireWorld the layout is enough (the zone's collision may still be building this frame).
	const ASVZoneActor* Actor = FindZoneActor(Coord);
	const TSharedPtr<const FSVZoneLayout> Layout = (Actor && (!bRequireWorld || Actor->HasWorld())) ? Actor->GetLayout() : nullptr;
	if (!Layout.IsValid())
	{
		return false;
	}
	const int32 CI = FMath::Clamp(FMath::RoundToInt(LocalM.X / Layout->CellM), 0, Layout->N - 1);
	const int32 CJ = FMath::Clamp(FMath::RoundToInt(LocalM.Y / Layout->CellM), 0, Layout->N - 1);
	for (int32 Ring = 0; Ring < Layout->N; ++Ring)
	{
		for (int32 DJ = -Ring; DJ <= Ring; ++DJ)
		{
			for (int32 DI = -Ring; DI <= Ring; ++DI)
			{
				if (FMath::Max(FMath::Abs(DI), FMath::Abs(DJ)) != Ring)
				{
					continue;
				}
				const int32 I = CI + DI;
				const int32 J = CJ + DJ;
				if (I < 1 || J < 1 || I >= Layout->N - 1 || J >= Layout->N - 1)
				{
					continue;
				}
				const int32 Idx = Layout->Index(I, J);
				if (Layout->Reachable.IsValidIndex(Idx) && Layout->Reachable[Idx] && !Layout->IsWater(I, J))
				{
					OutLocation = Actor->GetActorLocation() + FVector(I * Layout->CellM, J * Layout->CellM, Layout->HeightAtVertex(I, J)) * CmPerM;
					return true;
				}
			}
		}
	}
	return false;
}

bool USVZoneManagerSubsystem::FindSpawnPoint(FVector& OutLocation, bool bFreshOnly) const
{
	if (!bServerRunning)
	{
		return false;
	}
	// Test option: -SVSpawnZone=x,y puts every player near that zone's centre (keeps test players in sight of each other).
	FString SpawnZone;
	FString XS, YS;
	if (FParse::Value(FCommandLine::Get(), TEXT("SVSpawnZone="), SpawnZone, false) && SpawnZone.Split(TEXT(","), &XS, &YS))
	{
		const FZoneCoord Forced(FCString::Atoi(*XS), FCString::Atoi(*YS));
		const ASVZoneActor* Actor = FindZoneActor(Forced);
		const FSVZoneRuntimeState* ForcedState = Lifecycle.Find(Forced);
		const bool bUsable = Actor && Actor->HasLayout() && ForcedState && ForcedState->State != EZoneState::Fade && ForcedState->DeadZone == EDeadZone::None;
		const TSharedPtr<const FSVZoneLayout> Layout = bUsable ? Actor->GetLayout() : nullptr;
		if (!Layout.IsValid() && ForcedState && ForcedState->Generation <= 1 && ForcedState->State == EZoneState::Rebuilding)
		{
			return false; // first build still running: wait for it
		}
		if (Layout.IsValid())
		{
			return SpawnNearCentre(*Actor, *Layout, OutLocation);
		}
		// The forced zone has collapsed or is fading: spawn normally (GAME_SPEC 6.4).
	}
	// Prefer Fresh living zones (GAME_SPEC 6.4); fall back to any living zone with a world.
	for (int32 Pass = 0; Pass < (bFreshOnly ? 1 : 2); ++Pass)
	{
		TArray<const ASVZoneActor*> Candidates;
		for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Lifecycle.GetZones())
		{
			const ASVZoneActor* Actor = FindZoneActor(Pair.Key);
			const bool bState = Pass == 0 ? Pair.Value.State == EZoneState::Fresh : SolarVoid::ZoneClock::IsActive(Pair.Value.State) && Pair.Value.State != EZoneState::Fade;
			if (Actor && Actor->HasLayout() && bState && Pair.Value.DeadZone == EDeadZone::None)
			{
				Candidates.Add(Actor);
			}
		}
		while (!Candidates.IsEmpty())
		{
			const int32 Pick = FMath::RandRange(0, Candidates.Num() - 1);
			const TSharedPtr<const FSVZoneLayout> Layout = Candidates[Pick]->GetLayout();
			for (int32 Try = 0; Try < 200 && Layout.IsValid(); ++Try)
			{
				const int32 Idx = FMath::RandRange(0, Layout->N * Layout->N - 1);
				const int32 I = Idx % Layout->N;
				const int32 J = Idx / Layout->N;
				// Away from the zone edges so a new player starts inside, on open reachable ground.
				if (I < 4 || J < 4 || I > Layout->N - 5 || J > Layout->N - 5 || !Layout->Reachable.IsValidIndex(Idx) || !Layout->Reachable[Idx] || Layout->IsWater(I, J))
				{
					continue;
				}
				const FVector Candidate = Candidates[Pick]->GetActorLocation() + FVector(I * Layout->CellM, J * Layout->CellM, Layout->HeightAtVertex(I, J)) * CmPerM;
				if (IsSpawnBlocked(Candidate, 300.0))
				{
					continue;
				}
				OutLocation = Candidate;
				return true;
			}
			Candidates.RemoveAtSwap(Pick);
		}
	}
	return false;
}

bool USVZoneManagerSubsystem::SpawnNearCentre(const ASVZoneActor& Actor, const FSVZoneLayout& Layout, FVector& OutLocation) const
{
	const int32 Mid = Layout.N / 2;
	// Start a few metres out from the centre so players do not appear inside each other.
	for (int32 Ring = 3; Ring < Mid; ++Ring)
	{
		for (int32 Try = 0; Try < 8; ++Try)
		{
			const int32 I = Mid + FMath::RandRange(-Ring, Ring);
			const int32 J = Mid + FMath::RandRange(-Ring, Ring);
			const int32 Idx = I + J * Layout.N;
			if (Layout.Reachable.IsValidIndex(Idx) && Layout.Reachable[Idx] && !Layout.IsWater(I, J))
			{
				const FVector Candidate = Actor.GetActorLocation() + FVector(I * Layout.CellM, J * Layout.CellM, Layout.HeightAtVertex(I, J)) * CmPerM;
				// Never on top of someone already standing there.
				bool bFree = !IsSpawnBlocked(Candidate, 300.0);
				for (TActorIterator<APawn> It(GetWorld()); It && bFree; ++It)
				{
					bFree = FVector::Dist2D(It->GetActorLocation(), Candidate) > Layout.CellM * 1.5 * CmPerM;
				}
				if (bFree)
				{
					OutLocation = Candidate;
					return true;
				}
			}
		}
	}
	return false;
}

FString USVZoneManagerSubsystem::DebugInfo(const FZoneCoord& Coord) const
{
	const FSVZoneRuntimeState* Zone = Lifecycle.Find(Coord);
	if (!Zone)
	{
		return FString::Printf(TEXT("No zone %s in this region"), *Coord.ToString());
	}
	const FDateTime T = Now();
	const FSVZoneTiming Timing = Lifecycle.TimingFor(Coord);
	const ASVZoneActor* Actor = FindZoneActor(Coord);
	const TSharedPtr<const FSVZoneLayout> Layout = Actor ? Actor->GetLayout() : nullptr;
	FString Out = FString::Printf(TEXT("Zone %s %s: %s, gen %d, attempt %d, dead %s, age %.0f%%"),
		*Coord.ToString(), *Zone->ProfileType.ToString(), SolarVoid::ZoneClock::StateName(Zone->State), Zone->Generation, Zone->Attempt,
		DeadName(Zone->DeadZone), SolarVoid::ZoneClock::AgeFraction(*Zone, Timing, T) * 100.0);
	if (!Zone->bPermanent)
	{
		Out += FString::Printf(TEXT(", collapse in %.1f s, rebuild in %.1f s (lifetime %.1f s, fade %.1f s, void %.1f s)"),
			(Zone->CollapseUtc - T).GetTotalSeconds(), (Zone->RebuildUtc - T).GetTotalSeconds(), Timing.LifetimeSeconds, Timing.FadeSeconds, Timing.VoidSeconds);
	}
	if (Layout.IsValid())
	{
		Out += FString::Printf(TEXT(", hash %016llx, %d buildings, %d rubble, %d props, %d loot, %d spawns, %.1f ms"),
			Layout->VisualHash, Layout->Buildings.Num(), Layout->Rubble.Num(), Layout->Props.Num(), Layout->LootContainers.Num(), Layout->SpawnPoints.Num(), Layout->GenerationMs);
	}
	return Out;
}

FString USVZoneManagerSubsystem::DebugList() const
{
	FString Out;
	for (const FZoneCoord& Coord : FSVGameData::Get().Region.Coords())
	{
		Out += DebugInfo(Coord) + TEXT("\n");
	}
	return Out;
}

FString USVZoneManagerSubsystem::DebugSetCollapseIn(const FZoneCoord& Coord, double Seconds)
{
	if (!Lifecycle.SetCollapseIn(Coord, Seconds, Now()))
	{
		return FString::Printf(TEXT("Zone %s cannot collapse now (missing, permanent, or without a world)"), *Coord.ToString());
	}
	SaveState();
	return FString::Printf(TEXT("Zone %s collapses in %.1f s"), *Coord.ToString(), Seconds);
}

FString USVZoneManagerSubsystem::DebugForceDead(const FZoneCoord& Coord, EDeadZone Kind)
{
	if (FSVZoneRuntimeState* Zone = Lifecycle.Find(Coord))
	{
		Zone->ForceDead = Kind;
	}
	return DebugSetCollapseIn(Coord, 0.0) + FString::Printf(TEXT("; it will rebuild as a %s zone"), DeadName(Kind));
}

FString USVZoneManagerSubsystem::DebugForceFail(const FZoneCoord& Coord, ESVForceFail Stage)
{
	if (FSVZoneRuntimeState* Zone = Lifecycle.Find(Coord))
	{
		Zone->ForceFail = Stage;
	}
	return DebugSetCollapseIn(Coord, 0.0) + (Stage == ESVForceFail::Ground ? TEXT("; every attempt will fail on the ground") : TEXT("; every attempt will fail on buildings"));
}

void USVZoneManagerSubsystem::LoadState(TMap<FZoneCoord, FSVZoneRuntimeState>& OutZones)
{
	FString Text;
	if (!SolarVoid::SaveFile::LoadText(SavePath, Text))
	{
		return;
	}
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		UE_LOG(LogSolarVoidWorld, Warning, TEXT("Zone save %s is not valid JSON; starting fresh"), *SavePath);
		return;
	}
	if (Root->GetStringField(TEXT("world_seed")) != FString::Printf(TEXT("%llu"), FSVGameData::Get().Server.WorldSeed))
	{
		UE_LOG(LogSolarVoidWorld, Log, TEXT("Zone save %s is for another world seed; starting fresh"), *SavePath);
		return;
	}
	SecretSeed = FCString::Strtoui64(*Root->GetStringField(TEXT("secret_seed")), nullptr, 10);
	const TArray<TSharedPtr<FJsonValue>>* Zones = nullptr;
	if (!Root->TryGetArrayField(TEXT("zones"), Zones))
	{
		return;
	}
	auto Ticks = [](const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key) { return FDateTime(FCString::Strtoi64(*Obj->GetStringField(Key), nullptr, 10)); };
	for (const TSharedPtr<FJsonValue>& Value : *Zones)
	{
		const TSharedPtr<FJsonObject> Obj = Value->AsObject();
		if (!Obj.IsValid())
		{
			continue;
		}
		FSVZoneRuntimeState Zone;
		Zone.Coord = FZoneCoord(Obj->GetIntegerField(TEXT("x")), Obj->GetIntegerField(TEXT("y")));
		Zone.ProfileType = FName(*Obj->GetStringField(TEXT("profile")));
		Zone.Generation = Obj->GetIntegerField(TEXT("generation"));
		Zone.Attempt = Obj->GetIntegerField(TEXT("attempt"));
		Zone.GeneratorVersion = Obj->GetIntegerField(TEXT("generator_version"));
		Zone.DeadZone = EDeadZone(Obj->GetIntegerField(TEXT("dead")));
		Zone.State = EZoneState(Obj->GetIntegerField(TEXT("state")));
		Zone.CreatedUtc = Ticks(Obj, TEXT("created_ticks"));
		Zone.CollapseUtc = Ticks(Obj, TEXT("collapse_ticks"));
		Zone.RebuildUtc = Ticks(Obj, TEXT("rebuild_ticks"));
		if (Zone.GeneratorVersion != FSVZoneGenerator::Version && SolarVoid::ZoneClock::IsActive(Zone.State))
		{
			// The saved layout cannot be rebuilt exactly with a different generator: start the next generation.
			Zone.State = EZoneState::Rebuilding;
			Zone.Generation += 1;
		}
		OutZones.Add(Zone.Coord, Zone);
	}
	UE_LOG(LogSolarVoidWorld, Log, TEXT("Loaded %d zone states from %s"), OutZones.Num(), *SavePath);
}

void USVZoneManagerSubsystem::SaveState() const
{
	if (SavePath.IsEmpty())
	{
		return;
	}
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);
	Root->SetStringField(TEXT("notes"), TEXT("Zone states written by the server (GAME_SPEC 11.2). Times are UTC ticks. Delete to reset the region."));
	Root->SetStringField(TEXT("world_seed"), FString::Printf(TEXT("%llu"), FSVGameData::Get().Server.WorldSeed));
	Root->SetStringField(TEXT("secret_seed"), FString::Printf(TEXT("%llu"), SecretSeed));
	TArray<TSharedPtr<FJsonValue>> Zones;
	for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Lifecycle.GetZones())
	{
		const FSVZoneRuntimeState& Zone = Pair.Value;
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetNumberField(TEXT("x"), Zone.Coord.X);
		Obj->SetNumberField(TEXT("y"), Zone.Coord.Y);
		Obj->SetStringField(TEXT("profile"), Zone.ProfileType.ToString());
		Obj->SetNumberField(TEXT("generation"), Zone.Generation);
		Obj->SetNumberField(TEXT("attempt"), Zone.Attempt);
		Obj->SetNumberField(TEXT("generator_version"), Zone.GeneratorVersion);
		Obj->SetNumberField(TEXT("dead"), int32(Zone.DeadZone));
		Obj->SetNumberField(TEXT("state"), int32(Zone.State));
		Obj->SetStringField(TEXT("state_name"), SolarVoid::ZoneClock::StateName(Zone.State));
		Obj->SetStringField(TEXT("created_ticks"), FString::Printf(TEXT("%lld"), Zone.CreatedUtc.GetTicks()));
		Obj->SetStringField(TEXT("collapse_ticks"), FString::Printf(TEXT("%lld"), Zone.CollapseUtc.GetTicks()));
		Obj->SetStringField(TEXT("rebuild_ticks"), FString::Printf(TEXT("%lld"), Zone.RebuildUtc.GetTicks()));
		Zones.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("zones"), Zones);
	// Atomic: a killed server keeps the previous complete save (GAME_SPEC 11.4).
	FString Error;
	if (!SolarVoid::SaveFile::Write(SavePath, Root, Error))
	{
		UE_LOG(LogSolarVoidWorld, Error, TEXT("SVSave: zones not saved: %s"), *Error);
	}
}

void USVZoneManagerSubsystem::ServerShowGhostZone(const FSVZonePublicState& State, double CollapseInSeconds, const FSVBrokenCells& Broken)
{
	UWorld* World = GetWorld();
	if (!bServerRunning || !World || Lifecycle.Find(State.Coord))
	{
		return; // never over one of this Region's own zones
	}
	FGhostZone& Ghost = Ghosts.FindOrAdd(State.Coord);
	if (!Ghost.Actor.IsValid())
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ASVZoneActor* Actor = World->SpawnActor<ASVZoneActor>(ASVZoneActor::StaticClass(), FTransform(Grid.ZoneOrigin(State.Coord)), Params);
		Actor->SetGhost(true);
		Ghost.Actor = Actor;
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVGhostZone shown %s %s gen %d"), *State.Coord.ToString(), *State.ProfileType.ToString(), State.Generation);
	}
	Ghost.Wanted = State;
	Ghost.CollapseIn = CollapseInSeconds;
	Ghost.Broken = Broken;
}

void USVZoneManagerSubsystem::ServerHideGhostZone(const FZoneCoord& Coord)
{
	FGhostZone Ghost;
	if (Ghosts.RemoveAndCopyValue(Coord, Ghost))
	{
		if (ASVZoneActor* Actor = Ghost.Actor.Get())
		{
			Actor->Destroy();
		}
		UE_LOG(LogSolarVoidWorld, Log, TEXT("SVGhostZone hidden %s"), *Coord.ToString());
	}
}

ASVZoneActor* USVZoneManagerSubsystem::FindGhostZone(const FZoneCoord& Coord) const
{
	const FGhostZone* Ghost = Ghosts.Find(Coord);
	return Ghost ? Ghost->Actor.Get() : nullptr;
}

TArray<FZoneCoord> USVZoneManagerSubsystem::GetGhostZoneCoords() const
{
	TArray<FZoneCoord> Out;
	Ghosts.GetKeys(Out);
	return Out;
}

void USVZoneManagerSubsystem::TickGhosts()
{
	for (TPair<FZoneCoord, FGhostZone>& Pair : Ghosts)
	{
		FGhostZone& Ghost = Pair.Value;
		ASVZoneActor* Actor = Ghost.Actor.Get();
		if (!Actor)
		{
			continue;
		}
		const FSVZonePublicState& W = Ghost.Wanted;
		const bool bActive = SolarVoid::ZoneClock::IsActive(W.State);
		if (Ghost.bBuilding)
		{
			if (!Ghost.Task.IsCompleted())
			{
				continue;
			}
			Ghost.bBuilding = false;
			TSharedPtr<FSVZoneLayout> Layout = Ghost.Task.GetResult();
			if (Layout.IsValid() && Layout->Attempt == W.Attempt && W.Generation > 0)
			{
				FSVZonePublicState State = W;
				// A ghost appears already standing (its collapse animation, if any, played on the owner).
				State.BuiltAtServerTime = ServerTimeNow() - 3600.0;
				State.CollapseAtServerTime = 0.0;
				Actor->ServerApplyLayout(Layout, State);
				Ghost.ShownGeneration = W.Generation;
				Ghost.ShownAttempt = W.Attempt;
				if (W.LayoutHash != 0 && int64(Layout->VisualHash) != W.LayoutHash)
				{
					UE_LOG(LogSolarVoidWorld, Warning, TEXT("SVGhostZone %s gen %d: layout hash %016llx, the owner has %016llx"), *Pair.Key.ToString(), W.Generation, Layout->VisualHash, W.LayoutHash);
				}
				else
				{
					UE_LOG(LogSolarVoidWorld, Log, TEXT("SVGhostZone built %s gen %d hash %016llx MATCH"), *Pair.Key.ToString(), W.Generation, Layout->VisualHash);
				}
			}
		}
		if (bActive && (Ghost.ShownGeneration != W.Generation || Ghost.ShownAttempt != W.Attempt))
		{
			// Rebuild exactly what the owner built: its attempt and dead-zone result, with no server-only content.
			FSVGenRequest Request;
			Request.WorldSeed = uint64(W.WorldSeed);
			Request.Coord = Pair.Key;
			Request.Generation = W.Generation;
			Request.ProfileType = W.ProfileType;
			Request.bServerContent = false;
			Request.ReplayDead = W.DeadZone;
			Request.ReplayAttempt = W.DeadZone == EDeadZone::None ? W.Attempt : INDEX_NONE;
			Ghost.bBuilding = true;
			Ghost.Task = UE::Tasks::Launch(TEXT("SVGhostZoneGenerate"), [Request]() -> TSharedPtr<FSVZoneLayout>
			{
				return MakeShared<FSVZoneLayout>(FSVZoneGenerator::Generate(FSVGameData::Get(), Request));
			});
			continue;
		}
		if (Ghost.ShownGeneration == W.Generation || !bActive)
		{
			const double CollapseAt = (W.State == EZoneState::Fade && Ghost.CollapseIn > 0.0) ? ServerTimeNow() + Ghost.CollapseIn : 0.0;
			if (Actor->GetPublicState().State != W.State || FMath::Abs(Actor->GetPublicState().CollapseAtServerTime - CollapseAt) > 1.0)
			{
				Actor->ServerSetState(W.State, CollapseAt);
			}
			if (bActive && Ghost.Broken.Generation == W.Generation && Ghost.Broken.Cells != Actor->GetBrokenCells().Cells)
			{
				Actor->ServerRestoreBrokenCells(Ghost.Broken.Generation, Ghost.Broken.Cells);
			}
		}
	}
}
