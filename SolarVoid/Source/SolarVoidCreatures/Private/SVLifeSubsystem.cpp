#include "SVLifeSubsystem.h"
#include "Tasks/Task.h"
#include "SVSaveFile.h"

#include "Components/CapsuleComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVCombat.h"
#include "SVLifeRules.h"
#include "SVNoiseSubsystem.h"
#include "SVRegionInfo.h"
#include "SVSeed.h"
#include "SVSurvivorRules.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidCreaturesLog.h"

namespace
{
	constexpr double CmPerM = 100.0;
	/** How often simulation levels are re-evaluated. */
	constexpr double LevelIntervalS = 0.25;
	/** A record keeps its level until it is this much further out (no flicker at the boundary). */
	constexpr double LevelHysteresis = 1.05;
	/** Within this distance a hunting Echo steers straight at its target instead of along its route. */
	constexpr double DirectChaseCm = 600.0;

	USVLifeSubsystem* LifeFor(UWorld* World, FOutputDevice& Ar)
	{
		USVLifeSubsystem* Life = World ? World->GetSubsystem<USVLifeSubsystem>() : nullptr;
		if (!Life || !Life->IsRunning())
		{
			Ar.Log(TEXT("No life simulation here (server, zone world only)."));
			return nullptr;
		}
		return Life;
	}

	bool ParseXY(const TArray<FString>& Args, int32 First, FVector& Out)
	{
		if (Args.Num() < First + 2)
		{
			return false;
		}
		Out = FVector(FCString::Atod(*Args[First]), FCString::Atod(*Args[First + 1]), 0.0) * CmPerM;
		return true;
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdLifeInfo(
		TEXT("sv.Life.Info"), TEXT("sv.Life.Info: people, animals and Echoes by stage; turning, feeding and audit counters."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			if (USVLifeSubsystem* L = LifeFor(World, Ar)) { Ar.Log(L->DebugInfo()); }
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdLifeAudit(
		TEXT("sv.Life.Audit"), TEXT("sv.Life.Audit: check every Echo traces back to a person or animal, and the speed and water audits."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			if (USVLifeSubsystem* L = LifeFor(World, Ar)) { Ar.Log(L->DebugAudit()); }
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdTurnNear(
		TEXT("sv.Life.TurnNear"), TEXT("sv.Life.TurnNear x y: the person or animal nearest world point (x, y) in metres turns now (test; it stays traceable)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FVector At;
			if (USVLifeSubsystem* L = LifeFor(World, Ar)) { Ar.Log(ParseXY(Args, 0, At) ? L->DebugTurnNearest(At) : TEXT("Usage: sv.Life.TurnNear x y")); }
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdClearEchoes(
		TEXT("sv.Life.ClearEchoes"), TEXT("sv.Life.ClearEchoes x y radius_m: every Echo within radius_m of world point (x, y) in metres is killed now (test: keeps a waiting test body safe)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FVector At;
			USVLifeSubsystem* L = LifeFor(World, Ar);
			if (!L)
			{
				return;
			}
			if (!ParseXY(Args, 0, At) || Args.Num() < 3)
			{
				Ar.Log(TEXT("Usage: sv.Life.ClearEchoes x y radius_m"));
				return;
			}
			const int32 Killed = L->DebugClearEchoes(At, FCString::Atod(*Args[2]) * CmPerM);
			UE_LOG(LogSolarVoidCreatures, Display, TEXT("SVLife clear: %d Echo(es) within %s m of %s killed"), Killed, *Args[2], *At.ToCompactString());
			Ar.Logf(TEXT("%d Echo(es) killed"), Killed);
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdBringEcho(
		TEXT("sv.Life.BringEcho"), TEXT("sv.Life.BringEcho x y: the Echo nearest world point (x, y) in metres (one with a body first) is put there now (test)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FVector At;
			USVLifeSubsystem* L = LifeFor(World, Ar);
			if (!L)
			{
				return;
			}
			if (!ParseXY(Args, 0, At))
			{
				Ar.Log(TEXT("Usage: sv.Life.BringEcho x y"));
				return;
			}
			double Z = 0.0;
			if (!L->GetNav().GroundZ(At, Z))
			{
				Ar.Log(TEXT("No ground there"));
				return;
			}
			At.Z = Z;
			FString Note;
			L->DebugBringNearest(At, true, TSet<uint64>(), Note);
			UE_LOG(LogSolarVoidCreatures, Display, TEXT("SVLife bring: %s to %s"), *Note, *At.ToCompactString());
			Ar.Log(Note);
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdMakeEcho(
		TEXT("sv.Life.MakeEcho"), TEXT("sv.Life.MakeEcho x y stage [escaped]: the Echo nearest (x, y) in metres is put there and fed to that stage's Biomass; the per-zone Warden and Apex limits still apply unless escaped (test)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FVector At;
			USVLifeSubsystem* L = LifeFor(World, Ar);
			if (!L)
			{
				return;
			}
			if (!ParseXY(Args, 0, At) || Args.Num() < 3)
			{
				Ar.Log(TEXT("Usage: sv.Life.MakeEcho x y stage [escaped]"));
				return;
			}
			double Z = 0.0;
			if (!L->GetNav().GroundZ(At, Z))
			{
				Ar.Log(TEXT("No ground there"));
				return;
			}
			At.Z = Z;
			const FString Note = L->DebugMakeEcho(At, FCString::Atoi(*Args[2]), Args.Num() >= 4 && Args[3] == TEXT("escaped"));
			UE_LOG(LogSolarVoidCreatures, Display, TEXT("SVLife make: %s"), *Note);
			Ar.Log(Note);
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice CmdNoise(
		TEXT("sv.Noise"), TEXT("sv.Noise x y radius: report a noise at world point (x, y) in metres with this radius in metres."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			FVector At;
			if (USVLifeSubsystem* L = LifeFor(World, Ar))
			{
				Ar.Log(ParseXY(Args, 0, At) && Args.Num() >= 3 ? L->DebugNoise(At, FCString::Atod(*Args[2])) : TEXT("Usage: sv.Noise x y radius_m"));
			}
		}));
}

bool USVLifeSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

TStatId USVLifeSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USVLifeSubsystem, STATGROUP_Tickables);
}

double USVLifeSubsystem::Now() const
{
	const UWorld* World = GetWorld();
	return World ? World->GetTimeSeconds() : 0.0;
}

void USVLifeSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (InWorld.GetNetMode() == NM_Client || !USVZoneManagerSubsystem::IsZoneWorld(&InWorld) || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	USVZoneManagerSubsystem* Manager = InWorld.GetSubsystem<USVZoneManagerSubsystem>();
	if (!Manager)
	{
		return;
	}
	Zones = Manager;
	const FSVGameData& Data = FSVGameData::Get();
	Nav.Init(Data, FZoneCoord(Data.Region.OriginX, Data.Region.OriginY), Data.Region.Width, Data.Region.Height);

	FSVLifeWorld LifeWorld;
	TWeakObjectPtr<USVZoneManagerSubsystem> WeakZones = Manager;
	TWeakObjectPtr<UWorld> WeakWorld = &InWorld;
	LifeWorld.ZoneState = [WeakZones](const FZoneCoord& Coord)
	{
		const FSVZoneRuntimeState* State = WeakZones.IsValid() ? WeakZones->GetZoneState(Coord) : nullptr;
		return State ? State->State : EZoneState::Void;
	};
	LifeWorld.ZoneGeneration = [WeakZones](const FZoneCoord& Coord)
	{
		const FSVZoneRuntimeState* State = WeakZones.IsValid() ? WeakZones->GetZoneState(Coord) : nullptr;
		return State ? State->Generation : INDEX_NONE;
	};
	LifeWorld.IsDay = [WeakWorld](double ServerTime)
	{
		const ASVRegionInfo* Info = WeakWorld.IsValid() ? ASVRegionInfo::Find(WeakWorld.Get()) : nullptr;
		return Info ? Info->IsDayAt(ServerTime) : true;
	};
	// M5: the game mode supplies the building side (Creatures does not depend on Build).
	TWeakObjectPtr<USVLifeSubsystem> WeakSelf(this);
	LifeWorld.AnchorCore = [WeakSelf](const FVector& At, FVector& OutCore)
	{
		return WeakSelf.IsValid() && WeakSelf->FindAnchorCore && WeakSelf->FindAnchorCore(At, OutCore);
	};
	LifeWorld.NearestStructure = [WeakSelf](const FVector& At, double RadiusCm, FVector& OutPoint)
	{
		return WeakSelf.IsValid() && WeakSelf->FindNearestStructure && WeakSelf->FindNearestStructure(At, RadiusCm, OutPoint);
	};
	LifeWorld.AttackStructure = [WeakSelf](const FVector& Feet, const FVector& Toward, double ReachCm, double Damage)
	{
		if (!WeakSelf.IsValid() || !WeakSelf->AttackStructure || !WeakSelf->AttackStructure(Feet, Toward, ReachCm, Damage))
		{
			return false;
		}
		++WeakSelf->StructureHits;
		return true;
	};
	// M6.6: survivors gather from real loot boxes (the game mode supplies them: Creatures does not depend on Player).
	LifeWorld.FindLoot = [WeakSelf](const FVector& At, double RadiusCm, FVector& OutBox)
	{
		return WeakSelf.IsValid() && WeakSelf->FindLootBox && WeakSelf->FindLootBox(At, RadiusCm, OutBox);
	};
	LifeWorld.TakeLoot = [WeakSelf](const FVector& At, double ReachCm, FSVInventory& Into, int32 Slots, double Kg)
	{
		return (WeakSelf.IsValid() && WeakSelf->TakeLootBox) ? WeakSelf->TakeLootBox(At, ReachCm, Into, Slots, Kg) : 0;
	};
	Sim.Init(Data, Nav, MoveTemp(LifeWorld));
	Sim.OnDropPack = [this](const FVector& At, const TArray<FSVItemStack>& Items)
	{
		if (DropItemsAt)
		{
			DropItemsAt(At, Items);
		}
	};
	Sim.OnSurvivorKill = [this](uint64 Id, int32 Stage)
	{
		const FSVLifeRecord* R = Sim.Find(Id);
		UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVSurvivors: %s (%llu%s) killed a stage %d Echo"), R ? *R->Name : TEXT("?"), Id,
			R && R->IsRecruit() ? *FString::Printf(TEXT(", recruit of %s"), *R->OwnerName) : TEXT(""), Stage);
	};
	Sim.OnGathered = [this](uint64 Id, int32 Items)
	{
		const FSVLifeRecord* R = Sim.Find(Id);
		UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVSurvivors: %s (%llu) took %d item(s) from a loot box, now carries %d stack(s)"), R ? *R->Name : TEXT("?"), Id, Items, R ? R->Pack.Num() : 0);
	};
	Sim.OnRemoved = [this](uint64 Id) { OnRecordRemoved(Id); };
	Sim.OnTurned = [this](uint64 OldId, uint64 NewId) { OnRecordTurned(OldId, NewId); };
	Sim.OnPlayerHit = [this](int32 PlayerIndex, uint64 EchoId, int32 Stage, double Damage) { OnPlayerHit(PlayerIndex, EchoId, Stage, Damage); };
	Sim.OnCarcassEaten = [this](uint64 Id) { OnBodyEaten.Broadcast(Id); };

	BuiltHandle = Manager->OnZoneBuilt.AddUObject(this, &USVLifeSubsystem::OnZoneBuilt);
	CollapsedHandle = Manager->OnZoneCollapsed.AddUObject(this, &USVLifeSubsystem::OnZoneCollapsed);
	FadeHandle = Manager->OnZoneFadeStarted.AddUObject(this, &USVLifeSubsystem::OnZoneFade);
	if (USVNoiseSubsystem* Noise = InWorld.GetSubsystem<USVNoiseSubsystem>())
	{
		NoiseHandle = Noise->OnNoise.AddUObject(this, &USVLifeSubsystem::OnNoise);
	}
	FParse::Value(FCommandLine::Get(), TEXT("SVLifeStatsSeconds="), StatsIntervalS);
	StatsIntervalS = FMath::Max(StatsIntervalS, 1.0);
	bRunning = true;
	UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLife started: %d x %d zones, %d coarse nodes, time scale %.1f (turning outdoors by day takes %.1f s)"),
		Data.Region.Width, Data.Region.Height, Nav.CoarseNodeCount(), Data.Server.TimeScale,
		Data.Sun.BaseMinutesToTurn * 60.0 / FMath::Max(Data.Server.TimeScale, 1e-6));
}

void USVLifeSubsystem::Deinitialize()
{
	if (bRunning)
	{
		if (bLoaded)
		{
			SaveLife();
		}
		if (USVZoneManagerSubsystem* Manager = Zones.Get())
		{
			Manager->OnZoneBuilt.Remove(BuiltHandle);
			Manager->OnZoneCollapsed.Remove(CollapsedHandle);
			Manager->OnZoneFadeStarted.Remove(FadeHandle);
		}
		if (USVNoiseSubsystem* Noise = GetWorld() ? GetWorld()->GetSubsystem<USVNoiseSubsystem>() : nullptr)
		{
			Noise->OnNoise.Remove(NoiseHandle);
		}
		Sim.OnRemoved = nullptr;
		Sim.OnTurned = nullptr;
		bRunning = false;
	}
	Super::Deinitialize();
}

uint64 USVLifeSubsystem::PopulationSeed(const FZoneCoord& Coord, int32 Generation) const
{
	const uint64 ZoneSeed = SolarVoid::Seed::ZoneSeed(FSVGameData::Get().Server.WorldSeed, Coord, Generation);
	return SolarVoid::Seed::Combine(SolarVoid::Seed::Combine(ZoneSeed, Zones.IsValid() ? Zones->GetSecretSeed() : 0), 0x9e091eull);
}

void USVLifeSubsystem::OnZoneBuilt(const FZoneCoord& Coord, bool bRestored)
{
	ASVZoneActor* Actor = Zones.IsValid() ? Zones->FindZoneActor(Coord) : nullptr;
	TSharedPtr<const FSVZoneLayout> Layout = Actor ? Actor->GetLayout() : nullptr;
	if (!Layout.IsValid())
	{
		return;
	}
	const double NavStart = FPlatformTime::Seconds();
	// M6.7: the coarse graph of a 1,000 m zone takes ~25 ms, so it is rebuilt a band of rows per frame.
	const FIntRect Range = Nav.SetZoneDeferred(Coord, Layout, true);
	const double NavMs = (FPlatformTime::Seconds() - NavStart) * 1000.0;
	if (Range.Max.X >= Range.Min.X && Zones.IsValid())
	{
		TSharedPtr<int32> Row = MakeShared<int32>(Range.Min.Y);
		TWeakObjectPtr<USVLifeSubsystem> WeakThis(this);
		Zones->QueueSwapWork(TEXT("nav"), [WeakThis, Coord, Layout, Range, Row]() -> bool
		{
			USVLifeSubsystem* Self = WeakThis.Get();
			if (!Self || Self->Nav.GetLayout(Coord) != Layout)
			{
				return true; // the zone changed again: its own job does the work
			}
			constexpr int32 Band = 12;
			Self->Nav.RebuildCoarseRows(Range, *Row, *Row + Band - 1);
			*Row += Band;
			return *Row > Range.Max.Y;
		});
	}
	if (bRestored && !bLoaded)
	{
		RestoredZones.AddUnique(Coord);
		return;
	}
	const int32 Before = Sim.Num();
	const double PopStart = FPlatformTime::Seconds();
	Sim.SpawnPopulation(*Layout, Nav.GetGrid().ZoneOrigin(Coord), PopulationSeed(Coord, Layout->Generation), Now());
	UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLife zone %s gen %d: %d people and animals placed (nav %.1f ms, people %.1f ms)"), *Coord.ToString(), Layout->Generation, Sim.Num() - Before,
		NavMs, (FPlatformTime::Seconds() - PopStart) * 1000.0);
}

void USVLifeSubsystem::OnZoneCollapsed(const FZoneCoord& Coord)
{
	const int32 Before = Sim.Num();
	Sim.OnZoneCollapsed(Coord);
	Nav.SetZone(Coord, nullptr, false);
	UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLife zone %s collapsed: %d records deleted"), *Coord.ToString(), Before - Sim.Num());
}

void USVLifeSubsystem::OnZoneFade(const FZoneCoord& Coord)
{
	Sim.OnZoneFade(Coord);
}

void USVLifeSubsystem::OnNoise(const FSVNoiseEvent& Event)
{
	Sim.ReportNoise(Event.Location, Event.RadiusCm, Now());
}

void USVLifeSubsystem::OnRecordRemoved(uint64 Id)
{
	Ledger.Remove(Id);
	if (FActorEntry* Entry = Actors.Find(Id))
	{
		if (ASVLifeCharacter* Actor = Entry->Actor.Get())
		{
			Actor->Destroy();
		}
		Actors.Remove(Id);
	}
}

void USVLifeSubsystem::OnRecordTurned(uint64 OldId, uint64 NewId)
{
	const FSVLifeRecord* Echo = Sim.Find(NewId);
	if (FActorEntry* Old = Actors.Find(OldId))
	{
		// The same actor becomes the Echo: it turns where it stands.
		FActorEntry Entry = *Old;
		Actors.Remove(OldId);
		if (Echo)
		{
			Entry.OriginId = Echo->OriginId;
			Entry.Home = Echo->Home;
			Entry.HomeGeneration = Echo->HomeGeneration;
			if (ASVLifeCharacter* Actor = Entry.Actor.Get())
			{
				Actor->ServerSetLook(*Echo);
				// A fleeing animal or person can be faster than the Echo it becomes: it must not coast on at its old
				// speed, and the speed audit starts a fresh window judged by the Echo's own speed.
				UCharacterMovementComponent* Move = Actor->GetCharacterMovement();
				const double Top = FSVGameData::Get().Echoes.StageDef(Echo->Stage).SpeedMps * CmPerM;
				Move->MaxWalkSpeed = float(Top);
				const FVector Flat(Move->Velocity.X, Move->Velocity.Y, 0.0);
				if (Flat.Size() > Top)
				{
					const FVector Clamped = Flat.GetSafeNormal() * Top;
					Move->Velocity = FVector(Clamped.X, Clamped.Y, Move->Velocity.Z);
				}
				Entry.AuditFrom = Actor->GetFeet();
				Entry.AuditSince = Now();
			}
		}
		Actors.Add(NewId, Entry);
	}
	// M6.7: one line each only when a player saw it (a night turns hundreds at once in 1,000 m zones); the rest are Verbose.
	if (Echo && Echo->bHasActor)
	{
		UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLife %s %llu turned into Echo %llu in zone %s%s"),
			Echo->OriginKind == ESVLifeKind::Animal ? TEXT("animal") : TEXT("person"), OldId, NewId, *Echo->Home.ToString(), TEXT(" (seen by a player)"));
	}
	else if (Echo)
	{
		UE_LOG(LogSolarVoidCreatures, Verbose, TEXT("SVLife %s %llu turned into Echo %llu in zone %s%s"),
			Echo->OriginKind == ESVLifeKind::Animal ? TEXT("animal") : TEXT("person"), OldId, NewId, *Echo->Home.ToString(),
			Echo->bHasActor ? TEXT(" (seen by a player)") : TEXT(""));
	}
}

ASVLifeCharacter* USVLifeSubsystem::FindActor(uint64 RecordId) const
{
	const FActorEntry* Entry = Actors.Find(RecordId);
	return Entry ? Entry->Actor.Get() : nullptr;
}

void USVLifeSubsystem::GatherPlayers()
{
	PlayerPawns.Reset();
	PlayerFeet.Reset();
	TArray<FSVLifePlayer> Players;
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* Pc = It->Get();
		APawn* Pawn = Pc ? Pc->GetPawn() : nullptr;
		const ISVHittable* Hittable = Cast<ISVHittable>(Pawn);
		// A dead body waiting for its player to respawn is no longer a target (it is a carcass now).
		if (!Pawn || (Hittable && !Hittable->SVIsAlive()))
		{
			continue;
		}
		const ACharacter* Character = Cast<ACharacter>(Pawn);
		const double Half = Character ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 0.0;
		const FVector Feet = Pawn->GetActorLocation() - FVector(0.0, 0.0, Half);
		PlayerPawns.Add(Pawn);
		PlayerFeet.Add(Feet);
		Players.Add({ Feet, Pc->PlayerState ? Pc->PlayerState->GetPlayerName() : Pawn->GetName(), PlayerKeyOf ? PlayerKeyOf(*Pawn) : FString() });
	}
	Sim.SetPlayers(MoveTemp(Players));
}

void USVLifeSubsystem::ReportPlayerNoise()
{
	const FSVGameData& Data = FSVGameData::Get();
	USVNoiseSubsystem* Noise = GetWorld()->GetSubsystem<USVNoiseSubsystem>();
	if (!Noise || Now() < NextNoiseReport)
	{
		return;
	}
	NextNoiseReport = Now() + Data.Echoes.Sim.NoiseReportIntervalS;
	for (const TWeakObjectPtr<APawn>& Weak : PlayerPawns)
	{
		ACharacter* Character = Cast<ACharacter>(Weak.Get());
		if (!Character)
		{
			continue;
		}
		const double Speed = Character->GetVelocity().Size2D();
		if (Speed < 20.0 || Character->GetCharacterMovement()->IsFalling())
		{
			continue;
		}
		// Movement noise (GAME_SPEC 5.4): crouch 2 m, walk 8 m, sprint 20 m.
		const TCHAR* Type = Character->bIsCrouched ? TEXT("crouch") : Speed > Data.Player.WalkSpeedMps * CmPerM * 1.15 ? TEXT("sprint") : TEXT("walk");
		const double* Radius = Data.Echoes.Sim.NoiseRadiiM.Find(FName(Type));
		const ISVHittable* Body = Cast<ISVHittable>(Character);
		const double Multiplier = Body ? Body->SVNoiseMultiplier() : 1.0;
		if (Multiplier <= 0.0)
		{
			continue;
		}
		if (Radius)
		{
			Noise->ReportNoise(Character->GetActorLocation(), float(*Radius * CmPerM), Character, FName(Type));
		}
	}
}

void USVLifeSubsystem::UpdateLevels()
{
	const FSVEchoSimData& S = FSVGameData::Get().Echoes.Sim;
	const double Full = S.FullRangeM * CmPerM;
	const double Reduced = S.ReducedRangeM * CmPerM;
	struct FWant
	{
		int32 Index;
		double Distance;
		int32 Level; // 0 travel, 1 reduced, 2 full
	};
	TArray<FWant> Wants;
	Sim.ForEach([&](int32 Index, const FSVLifeRecord& R)
	{
		double Nearest = TNumericLimits<double>::Max();
		for (const FVector& Feet : PlayerFeet)
		{
			Nearest = FMath::Min(Nearest, FVector::Dist2D(Feet, R.Position));
		}
		const FActorEntry* Entry = R.bHasActor ? Actors.Find(R.Id) : nullptr;
		const double FullEdge = (Entry && Entry->bFull) ? Full * LevelHysteresis : Full;
		const double ReducedEdge = Entry ? Reduced * LevelHysteresis : Reduced;
		const int32 Level = Nearest < FullEdge ? 2 : Nearest < ReducedEdge ? 1 : 0;
		if (Level > 0 || R.bHasActor)
		{
			Wants.Add({ Index, Nearest, Level });
		}
	});
	// No more than max_full at Full: the nearest win, the rest run Reduced (GAME_SPEC 5.5).
	Wants.Sort([](const FWant& A, const FWant& B) { return A.Distance < B.Distance; });
	int32 FullCount = 0;
	int32 PromotionsLeft = S.MaxPromotionsPerFrame;
	int32 DemotionsLeft = S.MaxDemotionsPerFrame;
	LevelStats.Full = 0;
	LevelStats.Reduced = 0;
	int32 ActorCount = 0;
	for (FWant& W : Wants)
	{
		if (W.Level == 2 && ++FullCount > S.MaxFull)
		{
			W.Level = 1;
		}
		// M6.7: past max_actors the farther ones stay records only.
		if (W.Level > 0 && ++ActorCount > S.MaxActors)
		{
			W.Level = 0;
		}
	}
	for (const FWant& W : Wants)
	{
		if (!Sim.IsValidIndex(W.Index))
		{
			continue;
		}
		FSVLifeRecord& R = Sim.At(W.Index);
		if (W.Level == 0)
		{
			// The farthest are last in the list; the rest go in the next passes.
			if (DemotionsLeft-- > 0)
			{
				Demote(R.Id);
			}
			continue;
		}
		if (!R.bHasActor)
		{
			// Only on ground that exists: a rebuilt zone's collision is built over a few frames after its people are placed.
			const ASVZoneActor* Ground = Zones.IsValid() ? Zones->FindZoneActor(Nav.ZoneAt(R.Position)) : nullptr;
			if (!Ground || !Ground->HasWorld() || PromotionsLeft <= 0)
			{
				continue; // the rest wait for the next pass (0.25 s), nearest first
			}
			--PromotionsLeft;
			Promote(W.Index, W.Level == 2);
		}
		else if (FActorEntry* Entry = Actors.Find(R.Id))
		{
			const bool bFull = W.Level == 2;
			if (Entry->bFull != bFull)
			{
				Entry->bFull = bFull;
				if (ASVLifeCharacter* Actor = Entry->Actor.Get())
				{
					Actor->GetCharacterMovement()->SetComponentTickInterval(bFull ? 0.0f : float(S.ReducedTickS));
					Actor->SetNetUpdateFrequency(float(bFull ? S.SendHzFull : S.SendHzReduced));
				}
			}
		}
		LevelStats.Full += W.Level == 2 ? 1 : 0;
		LevelStats.Reduced += W.Level == 1 ? 1 : 0;
	}
}

void USVLifeSubsystem::Promote(int32 Index, bool bFull)
{
	FSVLifeRecord& R = Sim.At(Index);
	double Radius = 0.0;
	double Half = 0.0;
	ASVLifeCharacter::BodySize(uint8(R.Kind), R.Stage, Radius, Half);
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
	ASVLifeCharacter* Actor = GetWorld()->SpawnActor<ASVLifeCharacter>(ASVLifeCharacter::StaticClass(), R.Position + FVector(0.0, 0.0, Half + 5.0), FRotator(0.0, R.Heading.Rotation().Yaw, 0.0), Params);
	if (!Actor)
	{
		return;
	}
	const FSVEchoSimData& S = FSVGameData::Get().Echoes.Sim;
	Actor->SetNetCullDistanceSquared(FMath::Square(S.ReducedRangeM * LevelHysteresis * 1.1 * CmPerM));
	Actor->ServerSetLook(R);
	Actor->GetCharacterMovement()->SetComponentTickInterval(bFull ? 0.0f : float(S.ReducedTickS));
	// M7: sent to clients at a data rate, not the engine's 100 per second for characters (clients smooth between).
	Actor->SetNetUpdateFrequency(float(bFull ? S.SendHzFull : S.SendHzReduced));
	Actor->SetMinNetUpdateFrequency(float(S.SendHzMin));
	R.bHasActor = true;
	FActorEntry Entry;
	Entry.Actor = Actor;
	Entry.bFull = bFull;
	Entry.NextThink = Now();
	Entry.AuditFrom = R.Position;
	Entry.AuditSince = Now();
	Entry.LastDry = R.Position;
	Entry.OriginId = R.OriginId;
	Entry.Home = R.Home;
	Entry.HomeGeneration = R.HomeGeneration;
	Actors.Add(R.Id, Entry);
	LevelStats.Promotions += 1;
}

void USVLifeSubsystem::Demote(uint64 Id)
{
	FActorEntry Entry;
	if (!Actors.RemoveAndCopyValue(Id, Entry))
	{
		return;
	}
	const int32 Index = Sim.IndexOf(Id);
	if (Index != INDEX_NONE)
	{
		FSVLifeRecord& R = Sim.At(Index);
		if (ASVLifeCharacter* Actor = Entry.Actor.Get())
		{
			Sim.MoveTo(Index, Actor->GetFeet(), -1.0);
		}
		// Changing level must never change who it is (M2 acceptance).
		if (R.OriginId != Entry.OriginId || R.Home != Entry.Home || R.HomeGeneration != Entry.HomeGeneration)
		{
			LevelStats.LevelViolations += 1;
			UE_LOG(LogSolarVoidCreatures, Error, TEXT("SVLife level change altered record %llu"), Id);
		}
		R.bHasActor = false;
		R.LastTravel = Now();
		R.NextTravel = Now() + FSVGameData::Get().Echoes.Sim.TravelIntervalS;
		R.Route.Reset();
	}
	if (ASVLifeCharacter* Actor = Entry.Actor.Get())
	{
		Actor->Destroy();
	}
	LevelStats.Demotions += 1;
}

void USVLifeSubsystem::DriveActors(float DeltaTime)
{
	const FSVEchoSimData& S = FSVGameData::Get().Echoes.Sim;
	const double T = Now();
	UWorld* World = GetWorld();
	TArray<uint64> Ids;
	Actors.GenerateKeyArray(Ids);
	for (uint64 Id : Ids)
	{
		FActorEntry* Entry = Actors.Find(Id);
		if (!Entry)
		{
			continue;
		}
		ASVLifeCharacter* Actor = Entry->Actor.Get();
		int32 Index = Sim.IndexOf(Id);
		if (!Actor || Index == INDEX_NONE)
		{
			if (Actor)
			{
				Actor->Destroy();
			}
			if (Index != INDEX_NONE)
			{
				Sim.At(Index).bHasActor = false;
			}
			Actors.Remove(Id);
			continue;
		}
		// Echoes, people and animals never enter deep water (GAME_SPEC 5). Steering already avoids it; a shove from a crowd
		// or leftover momentum can still carry a body in, so the server puts it back where it last stood dry.
		FVector BodyFeet = Actor->GetFeet();
		if (Nav.IsDeepWaterAt(BodyFeet))
		{
			const FSVLifeRecord& Wet = Sim.At(Index);
			LevelStats.WaterPushbacks += 1;
			UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLife water pushback: record %llu (kind %d, stage %d, mind %d) at %s, speed %.0f cm/s, back to %s"),
				Id, int32(Wet.Kind), Wet.Stage, int32(Wet.Mind), *BodyFeet.ToCompactString(), Actor->GetVelocity().Size2D(), *Entry->LastDry.ToCompactString());
			const FVector FeetToRoot = Actor->GetActorLocation() - BodyFeet;
			Actor->SetActorLocation(Entry->LastDry + FeetToRoot, false, nullptr, ETeleportType::TeleportPhysics);
			Actor->GetCharacterMovement()->StopMovementImmediately();
			BodyFeet = Entry->LastDry;
		}
		else
		{
			Entry->LastDry = BodyFeet;
		}
		Sim.MoveTo(Index, BodyFeet, -1.0);
		Index = Sim.AdvanceNeeds(Index, T);
		Id = Sim.At(Index).Id;
		Entry = Actors.Find(Id);
		if (!Entry)
		{
			continue;
		}
		const bool bFull = Entry->bFull;
		if (T >= Entry->NextThink)
		{
			Entry->NextThink = T + (bFull ? S.FullThinkS : S.FullThinkS * 2.0);
			TWeakObjectPtr<ASVLifeCharacter> WeakActor = Actor;
			Sim.Think(Index, T, [World, WeakActor, bFull](const FVector& From, const FVector& To)
			{
				if (!bFull || !World || !WeakActor.IsValid())
				{
					return false;
				}
				// Line of sight from eye height to the player's chest (Full level only).
				FHitResult Hit;
				FCollisionQueryParams Params(SCENE_QUERY_STAT(SVEchoSight), false, WeakActor.Get());
				const FVector Eye = From + FVector(0.0, 0.0, 160.0);
				const FVector Target = To + FVector(0.0, 0.0, 120.0);
				return !World->LineTraceSingleByChannel(Hit, Eye, Target, ECC_Visibility, Params) || Cast<APawn>(Hit.GetActor()) != nullptr;
			});
		}

		FSVLifeRecord& R = Sim.At(Index);
		UCharacterMovementComponent* Move = Actor->GetCharacterMovement();
		Move->MaxWalkSpeed = float(Sim.SpeedMps(R) * CmPerM);
		const FVector Feet = Actor->GetFeet();
		FVector Direction = FVector::ZeroVector;
		const bool bMoving = R.Mind != ESVMind::Idle && R.Mind != ESVMind::Feed && R.Mind != ESVMind::Attack && !(R.Mind == ESVMind::Follow && FVector::Dist2D(R.Goal, Feet) < 100.0)
			&& !(R.Mind == ESVMind::Fight && FVector::Dist2D(R.Goal, Feet) < 50.0);
		if (bMoving)
		{
			FVector ChaseTarget;
			bool bChase = false;
			if (R.Kind == ESVLifeKind::Person && (R.Mind == ESVMind::Fight || R.Mind == ESVMind::Follow))
			{
				// M6.6: a person closing on the Echo they fight, or a recruit on its owner.
				if (R.Mind == ESVMind::Follow)
				{
					ChaseTarget = R.Goal;
					bChase = true;
				}
				else if (const FSVLifeRecord* Target = Sim.Find(R.TargetId); Target && FVector::Dist2D(R.Goal, Feet) > 50.0)
				{
					ChaseTarget = Target->Position;
					bChase = true;
				}
			}
			else if (R.Mind == ESVMind::Hunt)
			{
				if (R.TargetPlayer != INDEX_NONE && PlayerFeet.IsValidIndex(R.TargetPlayer))
				{
					ChaseTarget = PlayerFeet[R.TargetPlayer];
					bChase = true;
				}
				else if (const FSVLifeRecord* Target = Sim.Find(R.TargetId))
				{
					ChaseTarget = Target->Position;
					bChase = true;
				}
			}
			if (bChase && FVector::Dist2D(ChaseTarget, Feet) < DirectChaseCm && Nav.LineClear(Feet, ChaseTarget))
			{
				Direction = ChaseTarget - Feet;
			}
			else if (Sim.EnsureRoute(Index))
			{
				FSVLifeRecord& Routed = Sim.At(Index);
				while (Routed.RouteIndex < Routed.Route.Num() && FVector::Dist2D(Routed.Route[Routed.RouteIndex], Feet) < 100.0)
				{
					Routed.RouteIndex += 1;
				}
				if (Routed.RouteIndex < Routed.Route.Num())
				{
					Direction = Routed.Route[Routed.RouteIndex] - Feet;
				}
			}
		}
		// M5: a goal shut in by walls has no route; an Echo that wants it goes straight at it, and so meets the walls.
		const bool bPressing = R.IsEcho() && (R.Mind == ESVMind::Hunt || R.Mind == ESVMind::Investigate);
		if (bPressing && bMoving && Direction.IsNearlyZero() && (FVector::Dist2D(R.Goal, Feet) > 150.0 || R.bCoreTarget || R.bRazeTarget))
		{
			Direction = R.Goal - Feet;
		}
		if (bPressing && !Direction.IsNearlyZero() && AttackStructure)
		{
			const FSVBuildingData& B = FSVGameData::Get().Building;
			if (Actor->GetVelocity().Size2D() >= Move->MaxWalkSpeed * B.EchoStuckSpeedFraction)
			{
				Entry->StuckSince = 0.0;
			}
			else if (Entry->StuckSince <= 0.0)
			{
				Entry->StuckSince = T;
			}
			else if (T - Entry->StuckSince >= B.EchoStuckS && T >= R.NextAttack)
			{
				double BodyRadius = 0.0;
				double BodyHalf = 0.0;
				ASVLifeCharacter::BodySize(uint8(R.Kind), R.Stage, BodyRadius, BodyHalf);
				R.NextAttack = T + S.AttackIntervalS;
				const FSVEchoStageDef& Def = FSVGameData::Get().Echoes.StageDef(R.Stage);
				if (AttackStructure(Feet, Direction.GetSafeNormal2D(), S.AttackRangeM * CmPerM + BodyRadius + 40.0, Def.Damage * Def.StructureMultiplier))
				{
					++StructureHits;
					R.Mind = ESVMind::Attack;
				}
			}
		}
		if (!Direction.IsNearlyZero())
		{
			// Never step onto a zone whose ground is still being built.
			const FVector Ahead = Feet + Direction.GetSafeNormal2D() * 150.0;
			const ASVZoneActor* Ground = Zones.IsValid() ? Zones->FindZoneActor(Nav.ZoneAt(Ahead)) : nullptr;
			if (Ground && Ground->HasWorld() && !Nav.IsDeepWaterAt(Ahead))
			{
				Actor->AddMovementInput(Direction.GetSafeNormal2D(), 1.0f);
			}
		}

		double Radius = 0.0;
		double Half = 0.0;
		ASVLifeCharacter::BodySize(uint8(R.Kind), R.Stage, Radius, Half);
		const int32 HitsBefore = Sim.GetStats().PlayerHits;
		const uint8 Stage = R.Stage;
		const int32 TargetPlayer = R.TargetPlayer;
		Sim.Resolve(Index, T, S.AttackRangeM * CmPerM + Radius + 40.0);
		if (Sim.GetStats().PlayerHits > HitsBefore)
		{
			UE_LOG(LogSolarVoidCreatures, Verbose, TEXT("SVEchoHit: Echo %llu (stage %d) hit player %d"), Id, Stage, TargetPlayer);
		}
		const int32 After = Sim.IndexOf(Id);
		if (After != INDEX_NONE)
		{
			Actor->ServerSetLook(Sim.At(After));
		}
	}
}

int32 USVLifeSubsystem::PlayerIndexOf(const UObject* Instigator) const
{
	const APawn* Pawn = Cast<APawn>(Instigator);
	if (const AController* Controller = Cast<AController>(Instigator))
	{
		Pawn = Controller->GetPawn();
	}
	if (!Pawn)
	{
		return INDEX_NONE;
	}
	return PlayerPawns.IndexOfByPredicate([Pawn](const TWeakObjectPtr<APawn>& P) { return P.Get() == Pawn; });
}

void USVLifeSubsystem::OnPlayerHit(int32 PlayerIndex, uint64 EchoId, int32 Stage, double Damage)
{
	APawn* Pawn = PlayerPawns.IsValidIndex(PlayerIndex) ? PlayerPawns[PlayerIndex].Get() : nullptr;
	ISVHittable* Target = Cast<ISVHittable>(Pawn);
	if (!Target || !Target->SVIsAlive())
	{
		return;
	}
	FSVHit Hit;
	Hit.Damage = Damage;
	Hit.Method = ESVHitMethod::Other;
	Hit.Location = Pawn->GetActorLocation();
	Hit.Instigator = FindActor(EchoId);
	Hit.Cause = FString::Printf(TEXT("Echo, stage %d (%s)"), Stage, *FSVGameData::Get().Echoes.StageDef(Stage).Name);
	Hit.StructureSource = TEXT("echo");
	Hit.EchoStage = Stage;
	Target->SVApplyHit(Hit);
}

double USVLifeSubsystem::ApplyHitToEcho(uint64 RecordId, const FSVHit& Hit)
{
	const int32 Index = Sim.IndexOf(RecordId);
	if (Index == INDEX_NONE || Sim.At(Index).Kind == ESVLifeKind::Animal)
	{
		// Animals cannot be hurt yet.
		return 0.0;
	}
	if (Sim.At(Index).Kind == ESVLifeKind::Person)
	{
		// Citizens can be killed from M4; it costs alignment (owner ruling).
		FSVPersonKill Kill;
		Kill.RecordId = RecordId;
		Kill.Location = Sim.At(Index).Position;
		Kill.Killer = Hit.Instigator;
		Kill.KillerKey = Hit.InstigatorKey;
		const FVector From = Hit.Instigator.IsValid() && Cast<AController>(Hit.Instigator.Get()) && Cast<AController>(Hit.Instigator.Get())->GetPawn()
			? Cast<AController>(Hit.Instigator.Get())->GetPawn()->GetActorLocation() : Hit.Location;
		if (Sim.DamagePerson(Index, Hit.Damage, Now(), From))
		{
			UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVPersonKilled: person %llu at %s by %s"), RecordId, *Kill.Location.ToCompactString(), *Kill.KillerKey);
			OnPersonKilled.Broadcast(Kill);
		}
		return Hit.Damage;
	}
	const FSVLifeRecord& R = Sim.At(Index);
	const FSVGameData& Data = FSVGameData::Get();
	const double Dealt = FMath::Min(double(R.Health), SolarVoid::Life::EchoDamageTaken(Data, R.Stage, Hit.Damage, Hit.bWeakPoint));
	if (Dealt <= 0.0)
	{
		return 0.0;
	}
	// Kill credit counts the damage that actually landed, by player and by method (GAME_SPEC 7.1).
	if (!Hit.InstigatorKey.IsEmpty())
	{
		TArray<FSVDamageShare>& Shares = Ledger.FindOrAdd(RecordId);
		FSVDamageShare* Share = Shares.FindByPredicate([&Hit](const FSVDamageShare& S) { return S.PlayerKey == Hit.InstigatorKey; });
		if (!Share)
		{
			Share = &Shares.AddDefaulted_GetRef();
			Share->PlayerKey = Hit.InstigatorKey;
		}
		Share->ByMethod.FindOrAdd(Hit.Method) += Dealt;
	}
	FSVEchoKill Kill;
	Kill.RecordId = RecordId;
	Kill.Stage = R.Stage;
	Kill.Location = R.Position;
	Kill.Killer = Hit.Instigator;
	Kill.bEscapedHome = R.bEscapedHome;
	if (const TArray<FSVDamageShare>* Shares = Ledger.Find(RecordId))
	{
		Kill.Shares = *Shares;
	}
	if (Sim.DamageEcho(Index, Dealt, Hit.StaggerS, Now(), PlayerIndexOf(Hit.Instigator.Get())))
	{
		UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVEchoKilled: Echo %llu stage %d at %s by %d player(s)"), RecordId, Kill.Stage, *Kill.Location.ToCompactString(), Kill.Shares.Num());
		OnEchoKilled.Broadcast(Kill);
	}
	return Dealt;
}

bool USVLifeSubsystem::IsHunting(uint64 RecordId, const UObject* Instigator) const
{
	const FSVLifeRecord* R = Sim.Find(RecordId);
	const int32 Player = PlayerIndexOf(Instigator);
	return R && R->IsEcho() && (R->Mind == ESVMind::Hunt || R->Mind == ESVMind::Attack) && Player != INDEX_NONE && R->TargetPlayer == Player;
}

uint64 USVLifeSubsystem::AddPlayerBody(const FVector& Feet)
{
	const double* Biomass = FSVGameData::Get().Biomass.Sources.Find(TEXT("player_body"));
	return Sim.AddCarcass(Feet, Biomass ? *Biomass : 0.0);
}

void USVLifeSubsystem::AuditActors()
{
	const FSVGameData& Data = FSVGameData::Get();
	const double T = Now();
	for (TPair<uint64, FActorEntry>& Pair : Actors)
	{
		ASVLifeCharacter* Actor = Pair.Value.Actor.Get();
		const FSVLifeRecord* R = Sim.Find(Pair.Key);
		const double Window = T - Pair.Value.AuditSince;
		if (!Actor || !R || Window < 1.0)
		{
			continue;
		}
		// The fastest this one may legally move (fleeing people, its stage's speed for Echoes).
		const double Top = R->IsEcho() ? Data.Echoes.StageDef(R->Stage).SpeedMps
			: R->Kind == ESVLifeKind::Person ? Data.Echoes.People.PersonFleeSpeedMps : Data.Echoes.People.AnimalFleeSpeedMps;
		const FVector Feet = Actor->GetFeet();
		const double Moved = FVector::Dist2D(Feet, Pair.Value.AuditFrom);
		const double Allowed = Top * CmPerM * Window * (1.0 + Data.Echoes.Sim.SpeedTolerance) + 60.0;
		if (Moved > Allowed)
		{
			LevelStats.ActorSpeedViolations += 1;
			double Nearest = -1.0;
			for (const TWeakObjectPtr<APawn>& Weak : PlayerPawns)
			{
				if (const APawn* P = Weak.Get())
				{
					const double D = FVector::Dist(P->GetActorLocation(), Actor->GetActorLocation());
					Nearest = Nearest < 0.0 ? D : FMath::Min(Nearest, D);
				}
			}
			const AActor* Base = Actor->GetMovementBaseActor(Actor);
			UE_LOG(LogSolarVoidCreatures, Warning, TEXT("SVLife speed audit: record %llu moved %.0f cm in %.2f s (allowed %.0f); mode %s, standing on %s, nearest player %.0f cm"),
				Pair.Key, Moved, Window, Allowed, *Actor->GetCharacterMovement()->GetMovementName(), Base ? *Base->GetName() : TEXT("nothing"), Nearest);
		}
		Pair.Value.AuditFrom = Feet;
		Pair.Value.AuditSince = T;
	}
}

void USVLifeSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bRunning || !Zones.IsValid())
	{
		return;
	}
	if (!bLoaded)
	{
		if (Zones->IsWaitingForFirstBuild())
		{
			return;
		}
		LoadLife();
		bLoaded = true;
	}
	const double T = Now();
	// M6.7: which part of a slow tick took the time (1,000 m zones hold ~15x the people of 256 m ones).
	double Mark = FPlatformTime::Seconds();
	double PartMs[5] = {};
	auto Lap = [&Mark, &PartMs](int32 Part) { const double Now2 = FPlatformTime::Seconds(); PartMs[Part] += (Now2 - Mark) * 1000.0; Mark = Now2; };
	GatherPlayers();
	ReportPlayerNoise();
	Sim.Tick(T);
	Lap(0);
	if (T >= LevelCursor * LevelIntervalS)
	{
		LevelCursor = int32(T / LevelIntervalS) + 1;
		UpdateLevels();
	}
	Lap(1);
	DriveActors(DeltaTime);
	Lap(2);
	ON_SCOPE_EXIT
	{
		Lap(3);
		const double Total = PartMs[0] + PartMs[1] + PartMs[2] + PartMs[3];
		if (Total > 10.0)
		{
			UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLifeSlow tick %.1f ms: sim %.1f, levels %.1f, drive actors %.1f, audit/save/stats %.1f (%d records, %d actors)"),
				Total, PartMs[0], PartMs[1], PartMs[2], PartMs[3], Sim.Num(), Actors.Num());
		}
	};
	if (T >= NextAudit)
	{
		NextAudit = T + 1.0;
		AuditActors();
	}
	if (T >= NextSave)
	{
		NextSave = T + 30.0;
		SaveLife(true);
	}
	if (T >= NextStats)
	{
		if (NextStats > 0.0)
		{
			LogStats();
		}
		NextStats = T + StatsIntervalS;
	}
}

int32 USVLifeSubsystem::DebugClearEchoes(const FVector& At, double RadiusCm)
{
	TArray<int32> Near;
	Sim.Near(At, RadiusCm, Near);
	TArray<uint64> Ids;
	for (const int32 Index : Near)
	{
		if (Sim.IsValidIndex(Index) && Sim.At(Index).IsEcho())
		{
			Ids.Add(Sim.At(Index).Id);
		}
	}
	int32 Killed = 0;
	for (const uint64 Id : Ids)
	{
		const int32 Index = Sim.IndexOf(Id);
		if (Index != INDEX_NONE && Sim.DamageEcho(Index, 1.0e9, 0.0, Now(), INDEX_NONE))
		{
			++Killed;
		}
	}
	return Killed;
}

FString USVLifeSubsystem::DebugInfo() const
{
	int32 ByStage[7] = {};
	Sim.ForEach([&](int32, const FSVLifeRecord& R)
	{
		if (R.IsEcho())
		{
			ByStage[FMath::Clamp<int32>(R.Stage, 1, 6)] += 1;
		}
	});
	const FSVLifeStats& St = Sim.GetStats();
	FString Origins;
	const bool bOrigins = Sim.AuditOrigins(Origins);
	return FString::Printf(TEXT("people=%d animals=%d echoes=%d stage1=%d stage2=%d stage3=%d stage4plus=%d turned=%d eaten=%d echoes_eaten=%d collapse_lost=%d ")
		TEXT("travel_updates=%d full=%d reduced=%d promotions=%d demotions=%d level_violations=%d speed_violations=%d actor_speed_violations=%d water_violations=%d water_pushbacks=%d ")
		TEXT("origins=%s player_hits=%d echoes_killed=%d people_killed=%d bodies_eaten=%d core_targets=%d structure_hits=%d sim_structure_hits=%d boss_caps_held=%d commanded=%d raze_targets=%d longest_tick_ms=%.2f max_travel_speed_ratio=%.2f"),
		Sim.CountKind(ESVLifeKind::Person), Sim.CountKind(ESVLifeKind::Animal), Sim.CountKind(ESVLifeKind::Echo),
		ByStage[1], ByStage[2], ByStage[3], ByStage[4] + ByStage[5] + ByStage[6], St.Turned, St.Eaten, St.EchoesEaten, St.LostToCollapse,
		St.TravelUpdates, LevelStats.Full, LevelStats.Reduced, LevelStats.Promotions, LevelStats.Demotions, LevelStats.LevelViolations,
		St.SpeedViolations, LevelStats.ActorSpeedViolations, St.WaterViolations, LevelStats.WaterPushbacks,
		bOrigins ? TEXT("ok") : *Origins, St.PlayerHits, St.EchoesKilled, St.PeopleKilled, St.CarcassesEaten, St.CoreTargets, StructureHits, St.SimStructureHits, St.BossCapsHeld, St.Commanded, St.RazeTargets, St.LongestTickMs, St.MaxSpeedRatio);
}

FString USVLifeSubsystem::DebugAudit() const
{
	FString Problem;
	const bool bOk = Sim.AuditOrigins(Problem);
	return FString::Printf(TEXT("Origins: %s. %s"), bOk ? TEXT("every Echo traces back to a person or animal") : *Problem, *DebugInfo());
}

FString USVLifeSubsystem::DebugTurnNearest(const FVector& At)
{
	int32 Best = INDEX_NONE;
	double BestD = TNumericLimits<double>::Max();
	Sim.ForEach([&](int32 Index, const FSVLifeRecord& R)
	{
		const double D = FVector::DistSquared2D(R.Position, At);
		if (!R.IsEcho() && D < BestD)
		{
			BestD = D;
			Best = Index;
		}
	});
	if (Best == INDEX_NONE)
	{
		return TEXT("No person or animal to turn.");
	}
	const uint64 Old = Sim.At(Best).Id;
	const uint64 New = Sim.TurnNow(Best, Now());
	return FString::Printf(TEXT("Record %llu turned into Echo %llu, %.0f m from the point."), Old, New, FMath::Sqrt(BestD) / CmPerM);
}

FSVLifeRecord* USVLifeSubsystem::FindPerson(uint64 RecordId)
{
	FSVLifeRecord* R = Sim.Find(RecordId);
	return R && R->Kind == ESVLifeKind::Person ? R : nullptr;
}

void USVLifeSubsystem::RefreshLook(uint64 RecordId)
{
	const FSVLifeRecord* R = Sim.Find(RecordId);
	if (ASVLifeCharacter* Actor = R ? FindActor(RecordId) : nullptr)
	{
		Actor->ServerSetLook(*R);
	}
}

FString USVLifeSubsystem::DebugMakeSurvivor(const FVector& At, const TArray<FSVItemStack>& Items, bool bSurvivor, uint64& OutId)
{
	OutId = Sim.AddPerson(At, bSurvivor, Items, Now(), SolarVoid::Seed::Combine(uint64(FPlatformTime::Cycles64()), uint64(Sim.Num())));
	FSVLifeRecord* R = Sim.Find(OutId);
	if (!R)
	{
		return TEXT("no person made");
	}
	R->TalkUntil = Now() + 60.0; // stands still for a minute so a test can reach it
	return FString::Printf(TEXT("made %s %s (%llu) at %s with %d stack(s)"), bSurvivor ? TEXT("survivor") : TEXT("person"), *R->Name, OutId, *R->Position.ToCompactString(), R->Pack.Num());
}

FString USVLifeSubsystem::DebugPersonInfo(uint64 RecordId, const FVector& OwnerAt) const
{
	const FSVLifeRecord* R = Sim.Find(RecordId);
	if (!R || R->Kind != ESVLifeKind::Person)
	{
		return FString::Printf(TEXT("person %llu: gone"), RecordId);
	}
	static const TCHAR* Modes[] = { TEXT("none"), TEXT("home"), TEXT("follow") };
	FString Items;
	for (const FSVItemStack& S : R->Pack)
	{
		Items += FString::Printf(TEXT("%s%s x%d"), Items.IsEmpty() ? TEXT("") : TEXT(", "), *S.Item.ToString(), S.Count);
	}
	const FSVGameData& Data = FSVGameData::Get();
	const double Max = SolarVoid::Survivors::MaxHealth(Data, R->HealthPoints);
	return FString::Printf(TEXT("person %llu %s survivor=%d owner=%s mode=%s mind=%d health=%.0f/%.0f points=%d/%d dist_owner_m=%.1f dist_home_m=%.1f actor=%d items=[%s]"),
		R->Id, *R->Name, R->bResists ? 1 : 0, R->OwnerName.IsEmpty() ? TEXT("-") : *R->OwnerName, Modes[FMath::Clamp(int32(R->RecruitMode), 0, 2)],
		int32(R->Mind), R->Health > 0.0f ? R->Health : Max, Max, R->HealthPoints, R->DamagePoints, FVector::Dist2D(R->Position, OwnerAt) / CmPerM,
		R->IsRecruit() && R->RecruitMode == ESVRecruitMode::Home ? FVector::Dist2D(R->Position, R->HomeBase) / CmPerM : -1.0, R->bHasActor ? 1 : 0, *Items);
}

FString USVLifeSubsystem::DebugMakeEcho(const FVector& At, int32 Stage, bool bEscaped)
{
	const FSVEchoData& E = FSVGameData::Get().Echoes;
	if (Stage < 1 || Stage > E.Stages.Num())
	{
		return FString::Printf(TEXT("no stage %d"), Stage);
	}
	FString Note;
	const uint64 Id = DebugBringNearest(At, true, MadeEchoes, Note);
	const int32 Index = Id != 0 ? Sim.IndexOf(Id) : INDEX_NONE;
	if (Index == INDEX_NONE)
	{
		return Note;
	}
	MadeEchoes.Add(Id);
	FSVLifeRecord& R = Sim.At(Index);
	R.bEscapedHome = bEscaped;
	R.Biomass = float(FMath::Max(double(R.Biomass), E.StageDef(Stage).Biomass + 1.0));
	R.Hunger = float(E.Sim.HungerMax);
	Sim.UpdateStage(R);
	R.Health = float(E.StageDef(R.Stage).HP);
	return FString::Printf(TEXT("Echo %llu at %s asked for stage %d, now stage %d (%s) escaped=%d"), Id, *At.ToCompactString(), Stage, R.Stage,
		*E.StageDef(R.Stage).Name, R.bEscapedHome ? 1 : 0);
}

uint64 USVLifeSubsystem::DebugBringNearest(const FVector& At, bool bEcho, const TSet<uint64>& Exclude, FString& OutNote)
{
	// Records that already have a body in the world come first: a record without one has nothing for a blast to hit
	// until its body is spawned.
	auto Nearest = [&](bool bWantEcho)
	{
		int32 Best = INDEX_NONE;
		double BestD = TNumericLimits<double>::Max();
		Sim.ForEach([&](int32 Index, const FSVLifeRecord& R)
		{
			const bool bBody = R.bHasActor && Actors.Contains(R.Id) && Actors[R.Id].Actor.IsValid();
			const double D = FVector::DistSquared2D(R.Position, At) + (bBody ? 0.0 : 1.0e14);
			if (R.IsEcho() == bWantEcho && (bWantEcho || R.Kind == ESVLifeKind::Person) && !Exclude.Contains(R.Id) && D < BestD)
			{
				BestD = D;
				Best = Index;
			}
		});
		return Best;
	};
	int32 Index = Nearest(bEcho);
	if (Index == INDEX_NONE && bEcho)
	{
		const int32 Person = Nearest(false);
		if (Person != INDEX_NONE)
		{
			Sim.TurnNow(Person, Now());
			Index = Nearest(true);
		}
	}
	if (Index == INDEX_NONE)
	{
		OutNote = bEcho ? TEXT("no Echo") : TEXT("no person");
		return 0;
	}
	FSVLifeRecord& R = Sim.At(Index);
	const FVector From = R.Position;
	bool bMovedBody = false;
	Sim.MoveTo(Index, At, -1.0);
	if (FActorEntry* Entry = R.bHasActor ? Actors.Find(R.Id) : nullptr)
	{
		if (ASVLifeCharacter* Actor = Entry->Actor.Get())
		{
			const FVector FeetToRoot = Actor->GetActorLocation() - Actor->GetFeet();
			Actor->SetActorLocation(At + FeetToRoot, false, nullptr, ETeleportType::TeleportPhysics);
			Actor->GetCharacterMovement()->StopMovementImmediately();
			bMovedBody = true;
		}
		Entry->AuditFrom = At;
		Entry->AuditSince = Now();
		Entry->LastDry = At;
	}
	OutNote = FString::Printf(TEXT("%s %llu (stage %d) from %.0f m away%s"), R.IsEcho() ? TEXT("Echo") : TEXT("person"), R.Id, R.Stage, FVector::Dist2D(From, At) / CmPerM,
		bMovedBody ? TEXT("") : TEXT(" (no body yet)"));
	return R.Id;
}

FString USVLifeSubsystem::DebugNoise(const FVector& At, double RadiusM)
{
	FVector Ground = At;
	double Z = 0.0;
	if (Nav.GroundZ(At, Z))
	{
		Ground.Z = Z;
	}
	if (USVNoiseSubsystem* Noise = GetWorld()->GetSubsystem<USVNoiseSubsystem>())
	{
		Noise->ReportNoise(Ground, float(RadiusM * CmPerM), nullptr, TEXT("admin"));
	}
	return FString::Printf(TEXT("Noise at %s, radius %.0f m."), *Ground.ToCompactString(), RadiusM);
}

void USVLifeSubsystem::LogStats() const
{
	UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLife %s"), *DebugInfo());
	// M6: each Apex, so what the zone bosses are doing shows in every server log.
	Sim.ForEach([&](int32, const FSVLifeRecord& R)
	{
		if (R.IsEcho() && FSVGameData::Get().Echoes.StageDef(R.Stage).bRazes)
		{
			UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVApex: Echo %llu at %s mind=%d goal %.1f m away raze=%d walled=%d body=%d hunger=%.0f escaped=%d"), R.Id, *R.Position.ToCompactString(),
				int32(R.Mind), FVector::Dist2D(R.Position, R.Goal) / 100.0, R.bRazeTarget ? 1 : 0, R.bWalledIn ? 1 : 0, R.bHasActor ? 1 : 0, R.Hunger, R.bEscapedHome ? 1 : 0);
		}
	});
}

FString USVLifeSubsystem::SavePath() const
{
	const FString ZonePath = Zones.IsValid() ? Zones->GetSavePath() : FString();
	return ZonePath.IsEmpty() ? FString() : FPaths::GetPath(ZonePath) / FPaths::GetBaseFilename(ZonePath) + TEXT("_life.json");
}

void USVLifeSubsystem::SaveLife(bool bBackground) const
{
	const FString Path = SavePath();
	if (Path.IsEmpty() || !bLoaded)
	{
		return;
	}
	const FString Seed = FString::Printf(TEXT("%llu"), FSVGameData::Get().Server.WorldSeed);
	if (bBackground)
	{
		// A copy of the sim and the zone generations it reads are taken now; the JSON is built and written on another thread.
		const double Start = FPlatformTime::Seconds();
		TSharedRef<const FSVLifeSim> Copy = MakeShared<const FSVLifeSim>(Sim);
		TSharedRef<const TMap<FZoneCoord, int32>> Gens = MakeShared<const TMap<FZoneCoord, int32>>(Sim.GatherZoneGenerations());
		const FDateTime Utc = FDateTime::UtcNow();
		const double ServerNow = Now();
		TArray<UE::Tasks::FTask> After;
		if (LifeSaveTask.IsValid())
		{
			After.Add(LifeSaveTask);
		}
		LifeSaveTask = UE::Tasks::Launch(TEXT("SVLifeSave"), [Path, Seed, Copy, Gens, Utc, ServerNow]()
		{
			TSharedRef<FJsonObject> Root = Copy->Save(Utc, ServerNow, &*Gens);
			Root->SetStringField(TEXT("world_seed"), Seed);
			SolarVoid::SaveFile::WriteAsync(Path, Root);
		}, After);
		UE_LOG(LogSolarVoidCreatures, Verbose, TEXT("SVSave: life (%d records) copied in %.1f ms, saved in the background"), Sim.Num(), (FPlatformTime::Seconds() - Start) * 1000.0);
		return;
	}
	TSharedRef<FJsonObject> Root = Sim.Save(FDateTime::UtcNow(), Now());
	Root->SetStringField(TEXT("world_seed"), Seed);
	if (LifeSaveTask.IsValid())
	{
		LifeSaveTask.Wait();
	}
	SolarVoid::SaveFile::WaitForWrites();
	FString Error;
	if (!SolarVoid::SaveFile::Write(Path, Root, Error))
	{
		UE_LOG(LogSolarVoidCreatures, Error, TEXT("SVSave: life not saved: %s"), *Error);
	}
}

void USVLifeSubsystem::LoadLife()
{
	const FString Path = SavePath();
	FString Text;
	bool bLoadedSave = false;
	if (!FParse::Param(FCommandLine::Get(), TEXT("SVZoneFresh")) && !Path.IsEmpty() && FFileHelper::LoadFileToString(Text, *Path))
	{
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid()
			&& Root->GetStringField(TEXT("world_seed")) == FString::Printf(TEXT("%llu"), FSVGameData::Get().Server.WorldSeed))
		{
			Sim.Load(*Root, FDateTime::UtcNow(), Now());
			bLoadedSave = true;
			UE_LOG(LogSolarVoidCreatures, Log, TEXT("SVLife loaded %d records from %s"), Sim.Num(), *Path);
		}
	}
	if (!bLoadedSave)
	{
		// No life save: zones restored after a restart get fresh people.
		for (const FZoneCoord& Coord : RestoredZones)
		{
			if (TSharedPtr<const FSVZoneLayout> Layout = Nav.GetLayout(Coord))
			{
				Sim.SpawnPopulation(*Layout, Nav.GetGrid().ZoneOrigin(Coord), PopulationSeed(Coord, Layout->Generation), Now());
			}
		}
	}
	RestoredZones.Reset();
}
