// M5 build check (Scripts/RunBuildTest.ps1, GAME_SPEC M5 "a five-storey building can be brought down, looks the same to all players
// in terms of blocking geometry, and stays within budget"). Two clients, A (netc0) and B (netc1), started with -SVBlockHashLog:
//   A : goes to a zone with generated buildings, builds a five-storey concrete tower (sv.Admin.BuildBox, the real placement
//       rules), then brings it down with explosive charges placed through ordinary requests (walk up to a ground-floor wall,
//       aim, use the charge). Then it blows up the base of a generated building (sv.Admin.BlastBuilding).
//   B : follows A to the zone and watches.
// Every machine logs "SVBlockHash: ..." whenever a zone with structures has settled; the script compares the server's and both
// clients' hashes, and checks the budget lines (frame times while structures changed, debris, bandwidth, collapse queue).

#include "EngineUtils.h"
#include "Engine/NetConnection.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVNetCheckSubsystem.h"
#include "SVStructureActor.h"
#include "SVZoneActor.h"
#include "SVZoneGrid.h"
#include "SVZoneLayout.h"
#include "SolarVoidNetLog.h"

namespace
{
	const FString NameA = TEXT("netc0");
	const FName ChargeItem = TEXT("explosive_charge");
	/** Zones A tries for the test, in order; the first with a standing generated building wins. Not the Anchor (2, 2). */
	const FZoneCoord Candidates[] = { {3, 2}, {2, 3}, {1, 2}, {2, 1}, {3, 3}, {1, 1}, {3, 1}, {1, 3} };

	void Admin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	int32 CountOf(const TArray<FSVNetItem>& Items, FName Item)
	{
		int32 N = 0;
		for (const FSVNetItem& S : Items)
		{
			N += S.Item == Item ? S.Count : 0;
		}
		return N;
	}

	const ASVStructureActor* StructureIn(UWorld* World, const FZoneCoord& Zone)
	{
		for (TActorIterator<ASVStructureActor> It(World); It; ++It)
		{
			if (IsValid(*It) && It->GetCoord() == Zone)
			{
				return *It;
			}
		}
		return nullptr;
	}

	const ASVZoneActor* ZoneActorIn(UWorld* World, const FZoneCoord& Zone)
	{
		for (TActorIterator<ASVZoneActor> It(World); It; ++It)
		{
			if (It->GetPublicState().Coord == Zone && It->HasWorld())
			{
				return *It;
			}
		}
		return nullptr;
	}

	bool IsWall(const FSVPieceRep& P)
	{
		const FSVPieceDef* Def = FSVGameData::Get().Building.FindPiece(P.Piece);
		return Def && Def->Kind == ESVPieceKind::Wall;
	}
}

void USVNetCheckSubsystem::TickBuild(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	if (Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	const FZoneCoord Here = Grid.WorldToZone(Body->GetActorLocation());
	const bool bA = Body->GetCharacterName() == NameA;

	// Bandwidth: everything this client received from the standing tower to the end (GAME_SPEC 11.5: under 256 kbps per player).
	if (const UNetConnection* Conn = PC->GetNetConnection())
	{
		if (BuildBytesStart < 0)
		{
			BuildBytesStart = Conn->InTotalBytes;
			BuildBytesSeconds = 0.0;
		}
		BuildBytesSeconds += DeltaTime;
		BuildPeakKbps = FMath::Max(BuildPeakKbps, Conn->InBytesPerSecond * 8.0 / 1000.0);
		BuildAvgKbps = BuildBytesSeconds > 1.0 ? (Conn->InTotalBytes - BuildBytesStart) * 8.0 / 1000.0 / BuildBytesSeconds : 0.0;
	}

	auto Next = [&](int32 NewStep, const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: build step %d -> %d: %s"), Step, NewStep, *Note);
		Step = NewStep;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		if (NewStep == 2)
		{
			// Bandwidth is measured from the standing tower on: joining (the whole region arriving) is not building traffic.
			BuildBytesStart = -1;
			BuildPeakKbps = 0.0;
		}
	};
	auto Fail = [&](const FString& Why)
	{
		Finish(false, FString::Printf(TEXT("build check step %d: %s"), Step, *Why));
	};
	const ASVStructureActor* Structure = BuildZoneSet ? StructureIn(World, BuildZone) : nullptr;
	const ASVZoneActor* ZoneActor = BuildZoneSet ? ZoneActorIn(World, BuildZone) : nullptr;
	const int32 Pieces = Structure ? Structure->GetPieces().Num() : 0;
	double TopZ = TNumericLimits<double>::Lowest();
	double LowZ = TNumericLimits<double>::Max();
	FVector Mid = FVector::ZeroVector;
	if (Structure)
	{
		for (const FSVPieceRep& P : Structure->GetPieces())
		{
			TopZ = FMath::Max(TopZ, double(P.Location.Z));
			LowZ = FMath::Min(LowZ, double(P.Location.Z));
			Mid += FVector(P.Location);
		}
		Mid /= FMath::Max(1, Pieces);
	}
	if (Pieces == 0)
	{
		// Nothing standing: count it as ground level.
		TopZ = LowZ = BuildGroundZ;
	}
	const int32 Broken = ZoneActor && ZoneActor->GetBrokenCells().Generation == ZoneActor->GetPublicState().Generation ? ZoneActor->GetBrokenCells().Cells.Num() : 0;

	if (!bA)
	{
		// B: go where A builds (A's character is not relevant to B from another zone, but structures always are), and stay
		// until the tower is built and down and a generated building is broken.
		if (!BuildZoneSet && ActionCooldown <= 0.0)
		{
			for (TActorIterator<ASVStructureActor> It(World); It; ++It)
			{
				const FZoneCoord Z = It->GetCoord();
				if (IsValid(*It) && It->GetPieces().Num() > 0 && !(Z.X == 2 && Z.Y == 2))
				{
					if (Z != Here)
					{
						ActionCooldown = 6.0;
						Admin(PC, FString::Printf(TEXT("sv.Admin.Teleport me %d %d"), Z.X, Z.Y));
					}
					else
					{
						BuildZoneSet = true;
						BuildZone = Here;
						Next(1, FString::Printf(TEXT("B is in A's building zone %s"), *Here.ToString()));
					}
					break;
				}
			}
		}
		if (Step == 1 && Pieces >= 50 && TopZ - LowZ > 12.0 * 100.0)
		{
			Next(2, FString::Printf(TEXT("B sees the tower: %d pieces, %.1f m tall"), Pieces, (TopZ - LowZ) / 100.0));
		}
		else if (Step == 2 && TopZ - LowZ < 4.0 * 100.0)
		{
			Next(3, FString::Printf(TEXT("B sees the tower down: %d pieces left, highest %.1f m up"), Pieces, (TopZ - LowZ) / 100.0));
		}
		else if (Step == 3 && Broken > 0 && StepSeconds > 2.0)
		{
			Next(4, FString::Printf(TEXT("B sees %d broken generated cell(s)"), Broken));
		}
		else if (Step == 4 && StepSeconds > 20.0)
		{
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVBuildBudget: client %s avg_kbps=%.1f peak_kbps=%.1f max_debris=%d longest_change_frame_ms=%.1f"), *Body->GetCharacterName(),
				BuildAvgKbps, BuildPeakKbps, HashWatcher.GetMaxDebris(), HashWatcher.GetLongestChangingFrameMs());
			bPassed = true;
			Finish(true, FString::Printf(TEXT("B watched the tower come down and a generated building break: %s"), *FString::Join(LoopNotes, TEXT("; "))));
		}
		return;
	}

	switch (Step)
	{
	case 0: // Find a zone with a standing generated building (and room for a tower).
		if (ActionCooldown > 0.0)
		{
			break;
		}
		if (BuildCandidate > 0 && Here == Candidates[BuildCandidate - 1])
		{
			const ASVZoneActor* Z = ZoneActorIn(World, Here);
			const TSharedPtr<const FSVZoneLayout> Layout = Z ? Z->GetLayout() : nullptr;
			const bool bBuildings = Layout.IsValid() && Layout->Buildings.ContainsByPredicate([](const FSVBuilding& B) { return !B.bCut && B.Cells.Num() > 0; });
			if (!Z)
			{
				ActionCooldown = 1.0;
				break;
			}
			if (bBuildings)
			{
				BuildZone = Here;
				BuildZoneSet = true;
				Admin(PC, FString::Printf(TEXT("sv.Admin.Give me %s 10"), *ChargeItem.ToString()));
				Next(1, FString::Printf(TEXT("zone %s has generated buildings"), *Here.ToString()));
				break;
			}
		}
		if (BuildCandidate >= UE_ARRAY_COUNT(Candidates))
		{
			Fail(TEXT("no zone near the Anchor has a standing generated building"));
			break;
		}
		Admin(PC, FString::Printf(TEXT("sv.Admin.Teleport me %d %d"), Candidates[BuildCandidate].X, Candidates[BuildCandidate].Y));
		++BuildCandidate;
		ActionCooldown = 6.0;
		break;

	case 1: // Face +X, then build the tower (5 storeys, 2 x 2 tiles of 4 m, concrete, with a roof).
		PC->SetControlRotation(FRotator(0.0, 0.0, 0.0));
		if (StepSeconds > 1.5 && ActionCooldown <= 0.0)
		{
			Admin(PC, TEXT("sv.Admin.BuildBox me concrete 5 2 10 roof"));
			ActionCooldown = 1000.0;
		}
		if (Pieces >= 60)
		{
			BuildTowerPieces = Pieces;
			BuildGroundZ = LowZ;
			Next(2, FString::Printf(TEXT("tower built: %d pieces, %.1f m tall"), Pieces, (TopZ - LowZ) / 100.0));
		}
		else if (StepSeconds > 20.0)
		{
			Fail(FString::Printf(TEXT("the tower did not appear (%d pieces)"), Pieces));
		}
		break;

	case 2: // Let every machine settle and log the standing tower's hash (and B arrive to watch).
		if (StepSeconds > 20.0)
		{
			Next(3, TEXT("tower settled; placing charges"));
		}
		break;

	case 3: // Charges against the ground-floor walls until nothing stands above 4 m.
	{
		if (TopZ - BuildGroundZ < 4.0 * 100.0)
		{
			if (StepSeconds > 1.0)
			{
				Next(4, FString::Printf(TEXT("tower down with %d charge(s): %d of %d pieces left, highest %.1f m up"), BuildCharges, Pieces, BuildTowerPieces, (TopZ - BuildGroundZ) / 100.0));
			}
			break;
		}
		if (BuildCharges > 30 || StepSeconds > 180.0)
		{
			Fail(FString::Printf(TEXT("the tower still stands after %d charge(s) (%d pieces, %.1f m)"), BuildCharges, Pieces, (TopZ - BuildGroundZ) / 100.0));
			break;
		}
		if (CountOf(Body->GetInventory(), ChargeItem) < 2 && BuildGiveCooldown <= 0.0)
		{
			BuildGiveCooldown = 5.0;
			Admin(PC, FString::Printf(TEXT("sv.Admin.Give me %s 10"), *ChargeItem.ToString()));
		}
		BuildGiveCooldown -= DeltaTime;
		// The nearest ground-floor wall not charged in the last 7 s (a charge's fuse is 5 s).
		const FSVPieceRep* Wall = nullptr;
		double Best = TNumericLimits<double>::Max();
		for (const FSVPieceRep& P : Structure->GetPieces())
		{
			const double* Charged = BuildCharged.Find(P.Id);
			if (IsWall(P) && P.Location.Z < BuildGroundZ + 150.0 && (!Charged || ActiveSeconds - *Charged > 7.0))
			{
				const double D = FVector::Dist2D(FVector(P.Location), Body->GetActorLocation());
				if (D < Best)
				{
					Best = D;
					Wall = &P;
				}
			}
		}
		if (!Wall)
		{
			break;
		}
		const FVector WallAt(Wall->Location);
		const FVector Out = (WallAt - Mid).GetSafeNormal2D();
		const FVector Stand = WallAt + Out * 150.0;
		const FVector ToStand = (Stand - Body->GetActorLocation()) * FVector(1.0, 1.0, 0.0);
		if (ToStand.Size() > 70.0)
		{
			Body->AddMovementInput(ToStand.GetSafeNormal(), 1.0f);
			PC->SetControlRotation(ToStand.Rotation());
			break;
		}
		const FVector AimAt = WallAt + FVector(0.0, 0.0, 120.0);
		PC->SetControlRotation((AimAt - Body->GetPawnViewLocation()).Rotation());
		if (ActionCooldown <= 0.0 && CountOf(Body->GetInventory(), ChargeItem) > 0)
		{
			Body->RequestUseItem(ChargeItem);
			BuildCharged.Add(Wall->Id, ActiveSeconds);
			++BuildCharges;
			ActionCooldown = 1.2;
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: charge %d against wall #%d at %s"), BuildCharges, Wall->Id, *WallAt.ToCompactString());
		}
		break;
	}

	case 4: // Let the collapse settle, then break the base of a generated building.
		if (StepSeconds > 8.0 && ActionCooldown <= 0.0)
		{
			Admin(PC, TEXT("sv.Admin.BlastBuilding me 2"));
			ActionCooldown = 1000.0;
		}
		if (Broken > 0 && StepSeconds > 10.0)
		{
			Next(5, FString::Printf(TEXT("generated building broken: %d cell(s)"), Broken));
		}
		else if (StepSeconds > 40.0)
		{
			Fail(TEXT("no generated cell broke"));
		}
		break;

	case 5: // Settle; every machine logs its final hashes.
		if (StepSeconds > 20.0)
		{
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVBuildBudget: client %s avg_kbps=%.1f peak_kbps=%.1f max_debris=%d longest_change_frame_ms=%.1f"), *Body->GetCharacterName(),
				BuildAvgKbps, BuildPeakKbps, HashWatcher.GetMaxDebris(), HashWatcher.GetLongestChangingFrameMs());
			bPassed = true;
			Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		}
		break;

	default:
		break;
	}
}
