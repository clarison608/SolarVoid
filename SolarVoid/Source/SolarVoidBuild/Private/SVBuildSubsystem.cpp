#include "SVBuildSubsystem.h"

#include "SVCueSubsystem.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "SVGameData.h"
#include "SVNoiseSubsystem.h"
#include "SVSaveFile.h"
#include "SVStructureActor.h"
#include "SVZoneTypes.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"

namespace
{
	constexpr double Cm = 100.0;
	constexpr int32 SaveVersion = 1;

	int64 NowTicks() { return FDateTime::UtcNow().GetTicks(); }

	/** Pieces Echoes cannot walk through (GAME_SPEC 9.2: navigation follows structures). Floors, foundations, stairs and doorways can be crossed. */
	bool BlocksNav(const FSVPieceDef& Def)
	{
		return Def.Kind == ESVPieceKind::Wall || Def.Kind == ESVPieceKind::Chest || Def.Kind == ESVPieceKind::Bank || Def.Kind == ESVPieceKind::Core || Def.IsStation();
	}

	/** Pieces that keep a plot from counting as empty: everything but the Claim Marker. */
	bool CountsAsBuilt(const FSVPieceDef& Def) { return Def.Kind != ESVPieceKind::ClaimMarker; }

	FBox2D Flat(const FBox& B, const FVector& OriginCm)
	{
		return FBox2D(FVector2D((B.Min - OriginCm) / Cm), FVector2D((B.Max - OriginCm) / Cm));
	}
}

bool USVBuildSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
}

void USVBuildSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (InWorld.GetNetMode() == NM_Client || !USVZoneManagerSubsystem::IsZoneWorld(&InWorld) || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	Zones = InWorld.GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones.IsValid())
	{
		return;
	}
	bRunning = true;
	bHashLog = FParse::Param(FCommandLine::Get(), TEXT("SVBlockHashLog"));
	Zones->OnZoneBuilt.AddUObject(this, &USVBuildSubsystem::OnZoneBuilt);
	Zones->OnZoneCollapsed.AddUObject(this, &USVBuildSubsystem::OnZoneCollapsed);
	TWeakObjectPtr<USVBuildSubsystem> Weak(this);
	ASVZoneActor::OnCellHit = [Weak](ASVZoneActor& Actor, int32 Packed, const FSVHit& Hit)
	{
		if (Weak.IsValid())
		{
			Weak->HandleCellHit(Actor, Packed, Hit);
		}
	};
	ASVStructureActor::OnPieceHit = [Weak](ASVStructureActor& Actor, int32 Id, const FSVHit& Hit)
	{
		if (Weak.IsValid())
		{
			Weak->HandlePieceHit(Actor, Id, Hit);
		}
	};
	Load();
	UE_LOG(LogSolarVoidBuild, Log, TEXT("SVBuild: running; %d zone(s) waiting to restore from %s"), PendingRestore.Num(), *SavePath());
}

void USVBuildSubsystem::Deinitialize()
{
	if (bRunning)
	{
		ASVZoneActor::OnCellHit = nullptr;
		ASVStructureActor::OnPieceHit = nullptr;
		bRunning = false;
	}
	Super::Deinitialize();
}

TStatId USVBuildSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USVBuildSubsystem, STATGROUP_Tickables);
}

double USVBuildSubsystem::ServerTime() const
{
	const UWorld* World = GetWorld();
	const AGameStateBase* GS = World ? World->GetGameState() : nullptr;
	return GS ? GS->GetServerWorldTimeSeconds() : (World ? World->GetTimeSeconds() : 0.0);
}

FString USVBuildSubsystem::SavePath() const
{
	const FString ZonePath = Zones.IsValid() ? Zones->GetSavePath() : FString();
	return ZonePath.IsEmpty() ? FString() : FPaths::GetPath(ZonePath) / FPaths::GetBaseFilename(ZonePath) + TEXT("_build.json");
}

// ---------------------------------------------------------------------------------------------------------------------
// Zones

USVBuildSubsystem::FZoneBuild* USVBuildSubsystem::ZoneFor(const FZoneCoord& Coord)
{
	return ZoneBuilds.Find(Coord);
}

const USVBuildSubsystem::FZoneBuild* USVBuildSubsystem::ZoneFor(const FZoneCoord& Coord) const
{
	return ZoneBuilds.Find(Coord);
}

ASVZoneActor* USVBuildSubsystem::ZoneActor(const FZoneCoord& Coord) const
{
	return Zones.IsValid() ? Zones->FindZoneActor(Coord) : nullptr;
}

bool USVBuildSubsystem::IsAnchor(const FZoneCoord& Coord) const
{
	if (const FZoneBuild* Z = ZoneFor(Coord))
	{
		return Z->bAnchor;
	}
	const FSVZoneRuntimeState* State = Zones.IsValid() ? Zones->GetZoneState(Coord) : nullptr;
	return State && State->bPermanent;
}

ASVStructureActor* USVBuildSubsystem::EnsureActor(const FZoneCoord& Coord, FZoneBuild& Z)
{
	if (Z.Actor.IsValid())
	{
		return Z.Actor.Get();
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ASVStructureActor* Actor = GetWorld()->SpawnActor<ASVStructureActor>(ASVStructureActor::StaticClass(), FTransform::Identity, Params);
	Actor->ServerSetCoord(Coord);
	Z.Actor = Actor;
	return Actor;
}

void USVBuildSubsystem::OnZoneBuilt(const FZoneCoord& Coord, bool bRestored)
{
	ASVZoneActor* Actor = ZoneActor(Coord);
	TSharedPtr<const FSVZoneLayout> Layout = Actor ? Actor->GetLayout() : nullptr;
	if (!Actor || !Layout.IsValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FZoneBuild& Z = ZoneBuilds.FindOrAdd(Coord);
	if (Z.Generation == Layout->Generation && (Z.Pieces.Num() > 0 || Z.Plots.Num() > 0))
	{
		return; // the same generation again (nothing to change)
	}
	const TWeakObjectPtr<ASVStructureActor> KeepActor = Z.Actor;
	Z = FZoneBuild();
	Z.Actor = KeepActor;
	Z.Player = FSVStructure(Data.Building.ConnectToleranceCm);
	Z.Generation = Layout->Generation;
	const FSVZoneRuntimeState* State = Zones->GetZoneState(Coord);
	Z.bAnchor = State && State->bPermanent;

	TSharedPtr<FJsonObject> Saved;
	if (PendingRestore.RemoveAndCopyValue(Coord, Saved) && Saved.IsValid() && int32(Saved->GetNumberField(TEXT("generation"))) == Z.Generation)
	{
		// Broken cells and damage.
		TArray<int32> Broken;
		for (const TSharedPtr<FJsonValue>& V : Saved->GetArrayField(TEXT("broken")))
		{
			Broken.Add(int32(V->AsNumber()));
		}
		Z.Broken = Broken;
		if (!Broken.IsEmpty())
		{
			Actor->ServerRestoreBrokenCells(Z.Generation, Broken);
		}
		const TSharedPtr<FJsonObject>* Cells = nullptr;
		if (Saved->TryGetObjectField(TEXT("cell_health"), Cells))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& P : (*Cells)->Values)
			{
				Z.CellHealth.Add(FCString::Atoi(*P.Key), P.Value->AsNumber());
			}
		}
		// Plots.
		for (const TSharedPtr<FJsonValue>& V : Saved->GetArrayField(TEXT("plots")))
		{
			const TSharedPtr<FJsonObject>& O = V->AsObject();
			FSVPlotState P;
			P.Owner = O->GetStringField(TEXT("owner"));
			P.OwnerName = O->GetStringField(TEXT("owner_name"));
			LexFromString(P.ClaimedTicks, *O->GetStringField(TEXT("claimed")));
			LexFromString(P.EmptySinceTicks, *O->GetStringField(TEXT("empty_since")));
			FString CoreLost;
			if (O->TryGetStringField(TEXT("core_lost"), CoreLost))
			{
				LexFromString(P.CoreLostTicks, *CoreLost);
			}
			Z.Plots.Add(int32(O->GetNumberField(TEXT("index"))), P);
		}
		// Pieces. Ground support is worked out again from the world.
		Z.NextPieceId = FMath::Max(1, int32(Saved->GetNumberField(TEXT("next_id"))));
		int32 Restored = 0;
		for (const TSharedPtr<FJsonValue>& V : Saved->GetArrayField(TEXT("pieces")))
		{
			const TSharedPtr<FJsonObject>& O = V->AsObject();
			FSVPlacedPiece P;
			P.Id = int32(O->GetNumberField(TEXT("id")));
			P.Piece = FName(*O->GetStringField(TEXT("piece")));
			P.Transform = FTransform(FRotator(0.0, O->GetNumberField(TEXT("yaw")), 0.0),
				FVector(O->GetNumberField(TEXT("x")), O->GetNumberField(TEXT("y")), O->GetNumberField(TEXT("z"))));
			P.Health = O->GetNumberField(TEXT("health"));
			P.Builder = O->GetStringField(TEXT("builder"));
			P.Plot = int32(O->GetNumberField(TEXT("plot")));
			const FSVPieceDef* Def = Data.Building.FindPiece(P.Piece);
			if (!Def)
			{
				UE_LOG(LogSolarVoidBuild, Warning, TEXT("SVBuild: saved piece %s in %s is no longer in building.json; dropped"), *P.Piece.ToString(), *Coord.ToString());
				continue;
			}
			AddPieceInternal(Coord, Z, P, true);
			++Restored;
		}
		for (const TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
		{
			Z.NextPieceId = FMath::Max(Z.NextPieceId, P.Key + 1);
		}
		UE_LOG(LogSolarVoidBuild, Log, TEXT("SVBuild: restored %s gen %d: %d piece(s), %d broken cell(s), %d plot(s)"), *Coord.ToString(), Z.Generation, Restored, Broken.Num(), Z.Plots.Num());
		EvaluateAndQueue(Z, INDEX_NONE); // whatever decayed below its load while the server was down falls now
	}
	Z.bPlotsDirty = true;
	Z.bNavDirty = true;
}

void USVBuildSubsystem::OnZoneCollapsed(const FZoneCoord& Coord)
{
	FZoneBuild* Z = ZoneFor(Coord);
	if (!Z)
	{
		return;
	}
	// GAME_SPEC 3.3: everything in a collapsing zone is gone, chests and their contents with it.
	TArray<int32> Ids;
	Z->Pieces.GetKeys(Ids);
	for (const int32 Id : Ids)
	{
		RemovePiece(Coord, *Z, Id, ESVPieceGone::ZoneCollapsed);
	}
	if (Z->Actor.IsValid())
	{
		Z->Actor->Destroy();
	}
	if (!Ids.IsEmpty())
	{
		UE_LOG(LogSolarVoidBuild, Log, TEXT("SVBuild: zone %s collapsed with %d piece(s)"), *Coord.ToString(), Ids.Num());
	}
	ZoneBuilds.Remove(Coord);
}

// ---------------------------------------------------------------------------------------------------------------------
// Generated buildings

FBox USVBuildSubsystem::CellBounds(const ASVZoneActor& Actor, int32 Packed, bool* bOutGround) const
{
	TSharedPtr<const FSVZoneLayout> Layout = Actor.GetLayout();
	int32 B = 0;
	int32 C = 0;
	ASVZoneActor::UnpackCell(Packed, B, C);
	if (!Layout.IsValid() || !Layout->Buildings.IsValidIndex(B) || !Layout->Buildings[B].Cells.IsValidIndex(C))
	{
		return FBox(ForceInit);
	}
	const FSVBuildingCell& Cell = Layout->Buildings[B].Cells[C];
	if (bOutGround)
	{
		*bOutGround = Cell.Cell.Z == 0;
	}
	const FVector Origin = Actor.GetActorLocation();
	return FBox(Origin + (Cell.Center - Layout->BuildingCellHalf) * Cm, Origin + (Cell.Center + Layout->BuildingCellHalf) * Cm);
}

FSVStructure* USVBuildSubsystem::BuildingStructure(const FZoneCoord& Coord, FZoneBuild& Z, int32 Building)
{
	if (FSVStructure* Found = Z.Buildings.Find(Building))
	{
		return Found;
	}
	const ASVZoneActor* Actor = ZoneActor(Coord);
	TSharedPtr<const FSVZoneLayout> Layout = Actor ? Actor->GetLayout() : nullptr;
	if (!Layout.IsValid() || !Layout->Buildings.IsValidIndex(Building))
	{
		return nullptr;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVBuilding& B = Layout->Buildings[Building];
	FSVStructure& S = Z.Buildings.Add(Building, FSVStructure(Data.Building.ConnectToleranceCm));
	for (int32 C = 0; C < B.Cells.Num(); ++C)
	{
		const int32 Packed = ASVZoneActor::PackCell(Building, C);
		if (!B.Cells[C].bStanding || Z.Broken.Contains(Packed))
		{
			continue;
		}
		bool bGround = false;
		const FBox Bounds = CellBounds(*Actor, Packed, &bGround);
		FSVStructPiece Piece = SolarVoid::BuildRules::CellFor(Data.Building, B.Material, Bounds, bGround);
		if (const double* Health = Z.CellHealth.Find(Packed))
		{
			Piece.Health = *Health;
		}
		S.Add(C, Piece);
	}
	// A generated building should stand as made; report it if the support rules disagree (it then falls on first damage).
	const TArray<int32> Failing = S.Evaluate().Failing();
	if (!Failing.IsEmpty())
	{
		UE_LOG(LogSolarVoidBuild, Warning, TEXT("SVBuild: building %d in %s (%s, %d cells) has %d cell(s) that cannot stand by the support rules"),
			Building, *Coord.ToString(), *B.Material.ToString(), S.Num(), Failing.Num());
	}
	return &S;
}

void USVBuildSubsystem::HandleCellHit(ASVZoneActor& Actor, int32 Packed, const FSVHit& Hit)
{
	const FName Source = Hit.StructureSource.IsNone() ? FName(TEXT("melee")) : Hit.StructureSource;
	DamageCell(Actor.GetPublicState().Coord, Packed, Hit.Damage, Source, Hit.InstigatorKey);
}

double USVBuildSubsystem::DamageCell(const FZoneCoord& Coord, int32 Packed, double Raw, FName Source, const FString& AttackerKey)
{
	FZoneBuild* Z = ZoneFor(Coord);
	if (!Z || Z->Broken.Contains(Packed))
	{
		return 0.0;
	}
	const FSVGameData& Data = FSVGameData::Get();
	// Generated buildings belong to no one, so anyone may damage them, in an Anchor too (owner ruling).
	if (!SolarVoid::BuildRules::CanDamage(Z->bAnchor, AttackerKey, FString()))
	{
		++Stats.DeniedHits;
		return 0.0;
	}
	int32 B = 0;
	int32 C = 0;
	ASVZoneActor::UnpackCell(Packed, B, C);
	FSVStructure* S = BuildingStructure(Coord, *Z, B);
	const FSVStructPiece* Piece = S ? S->Find(C) : nullptr;
	if (!Piece)
	{
		return 0.0;
	}
	const double Damage = SolarVoid::BuildRules::StructureDamage(Data.Building, Source, Raw, Z->bAnchor);
	const double Health = Piece->Health - Damage;
	S->SetHealth(C, Health);
	Z->CellHealth.Add(Packed, Health);
	if (AttackerKey.IsEmpty())
	{
		++Stats.EchoHits;
	}
	UE_LOG(LogSolarVoidBuild, Verbose, TEXT("SVBuildHit: cell %d/%d in %s %s %.1f -> %.1f left"), B, C, *Coord.ToString(), *Source.ToString(), Damage, Health);
	if (Health <= 0.0)
	{
		Enqueue(*Z, B, C);
		Z->NextWaveAt = FMath::Min(Z->NextWaveAt, ServerTime()); // the broken cell itself goes at once
	}
	else
	{
		EvaluateAndQueue(*Z, B); // a weakened cell may no longer carry its load
	}
	return Damage;
}

// ---------------------------------------------------------------------------------------------------------------------
// Player pieces

const FSVPlacedPiece* USVBuildSubsystem::FindPiece(const FZoneCoord& Zone, int32 Id) const
{
	const FZoneBuild* Z = ZoneFor(Zone);
	return Z ? Z->Pieces.Find(Id) : nullptr;
}

TArray<FSVPlacedPiece> USVBuildSubsystem::PiecesIn(const FZoneCoord& Zone) const
{
	TArray<FSVPlacedPiece> Out;
	if (const FZoneBuild* Z = ZoneFor(Zone))
	{
		Z->Pieces.GenerateValueArray(Out);
	}
	return Out;
}

int32 USVBuildSubsystem::CountPieces(const FZoneCoord& Zone) const
{
	const FZoneBuild* Z = ZoneFor(Zone);
	return Z ? Z->Pieces.Num() : 0;
}

int32 USVBuildSubsystem::CountBroken(const FZoneCoord& Zone) const
{
	const FZoneBuild* Z = ZoneFor(Zone);
	return Z ? Z->Broken.Num() : 0;
}

int32 USVBuildSubsystem::CountQueued(const FZoneCoord& Zone) const
{
	const FZoneBuild* Z = ZoneFor(Zone);
	return Z ? Z->Queue.Num() : 0;
}

bool USVBuildSubsystem::IsGrounded(const FZoneCoord& Coord, const FBox& Bounds) const
{
	const ASVZoneActor* Actor = ZoneActor(Coord);
	TSharedPtr<const FSVZoneLayout> Layout = Actor ? Actor->GetLayout() : nullptr;
	if (!Layout.IsValid())
	{
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FVector O = Actor->GetActorLocation();
	// Grounded if the piece's bottom is no higher than the ground somewhere under it (plus tolerance): it may sit into a slope.
	double Highest = TNumericLimits<double>::Lowest();
	for (int32 I = 0; I <= 2; ++I)
	{
		for (int32 J = 0; J <= 2; ++J)
		{
			const double X = FMath::Lerp(Bounds.Min.X, Bounds.Max.X, I * 0.5);
			const double Y = FMath::Lerp(Bounds.Min.Y, Bounds.Max.Y, J * 0.5);
			Highest = FMath::Max(Highest, O.Z + Layout->HeightAt((X - O.X) / Cm, (Y - O.Y) / Cm) * Cm);
		}
	}
	return Bounds.Min.Z <= Highest + Data.Building.GroundToleranceCm;
}

bool USVBuildSubsystem::Overlaps(const FSVPieceDef& Def, const FTransform& T, int32 IgnoreId) const
{
	const FSVGameData& Data = FSVGameData::Get();
	// Touching is fine (that is how pieces connect); only real overlap counts.
	const double Shrink = Data.Building.ConnectToleranceCm * 2.0;
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVBuildOverlap), false);
	for (const FSVPieceShape& Shape : Def.Shapes)
	{
		const FTransform W = SolarVoid::BuildRules::ShapeTransform(Shape, T);
		const FVector Half = (W.GetScale3D() * 50.0 - FVector(Shrink)).ComponentMax(FVector(1.0));
		const FBox Mine = FBox(FVector(-50.0), FVector(50.0)).TransformBy(W);
		TArray<FOverlapResult> Hits;
		GetWorld()->OverlapMultiByObjectType(Hits, W.GetLocation(), W.GetRotation(), Objects, FCollisionShape::MakeBox(Half), Params);
		for (const FOverlapResult& Hit : Hits)
		{
			const UPrimitiveComponent* Comp = Hit.GetComponent();
			// Terrain may run into a piece (foundations sit in slopes); buildings, props, pieces and people may not.
			if (!Comp || !(Comp->IsA<UInstancedStaticMeshComponent>() || Comp->GetCollisionObjectType() == ECC_Pawn))
			{
				continue;
			}
			// A piece being moved does not block its own new spot.
			const ASVStructureActor* SA = Cast<ASVStructureActor>(Hit.GetActor());
			if (IgnoreId != INDEX_NONE && SA && SA->PieceAt(Comp, Hit.ItemIndex) == IgnoreId)
			{
				continue;
			}
			// Two player pieces (all turned in quarter turns, so their boxes are axis-aligned) may share a thin column:
			// walls meeting at a corner overlap by half their thickness both ways.
			const UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(Comp);
			FTransform Other;
			if (Ism && SA && Ism->GetInstanceTransform(Hit.ItemIndex, Other, true))
			{
				const FBox Theirs = FBox(FVector(-50.0), FVector(50.0)).TransformBy(Other);
				const FVector Size = Mine.Overlap(Theirs).GetSize();
				const double Thin = Data.Building.CornerOverlapCm;
				const int32 ThinSides = (Size.X <= Thin ? 1 : 0) + (Size.Y <= Thin ? 1 : 0) + (Size.Z <= Thin ? 1 : 0);
				if (ThinSides >= 2)
				{
					continue;
				}
			}
			return true;
		}
	}
	return false;
}

bool USVBuildSubsystem::HasRoof(const FVector& WorldCm, const AActor* Ignore) const
{
	const FSVGameData& Data = FSVGameData::Get();
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVRoofCheck), false, Ignore);
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FHitResult Hit;
	return GetWorld()->LineTraceSingleByObjectType(Hit, WorldCm, WorldCm + FVector(0.0, 0.0, Data.Building.RoofCheckM * Cm), Objects, Params);
}

bool USVBuildSubsystem::PlotOwnerOf(const FZoneBuild& Z, const FSVPlacedPiece& Piece, FString& OutOwner) const
{
	OutOwner.Reset();
	if (!Z.bAnchor || Piece.Plot == INDEX_NONE)
	{
		return false;
	}
	if (const FSVPlotState* Plot = Z.Plots.Find(Piece.Plot))
	{
		OutOwner = Plot->Owner;
	}
	return true;
}

bool USVBuildSubsystem::NearestAnchorCore(const FVector& AtCm, FVector& OutCm) const
{
	if (!Zones.IsValid())
	{
		return false;
	}
	const FZoneBuild* Z = ZoneFor(Zones->ZoneAt(AtCm));
	if (!Z || !Z->bAnchor)
	{
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	double Best = TNumericLimits<double>::Max();
	for (const TPair<int32, FSVPlacedPiece>& P : Z->Pieces)
	{
		const FSVPieceDef* Def = Data.Building.FindPiece(P.Value.Piece);
		if (Def && Def->Kind == ESVPieceKind::Core)
		{
			const double D = FVector::DistSquared2D(P.Value.Transform.GetLocation(), AtCm);
			if (D < Best)
			{
				Best = D;
				OutCm = P.Value.Transform.GetLocation();
			}
		}
	}
	return Best < TNumericLimits<double>::Max();
}

ESVStation USVBuildSubsystem::StationNear(const FString& Player, const FVector& AtCm, double ReachCm) const
{
	ESVStation Best = ESVStation::Hand;
	if (!Zones.IsValid())
	{
		return Best;
	}
	const FZoneBuild* Z = ZoneFor(Zones->ZoneAt(AtCm));
	if (!Z || !Z->bAnchor)
	{
		return Best;
	}
	// M6.4: a Workbench or Workshop within reach, on a plot this player owns (GAME_SPEC 8 crafting levels).
	const FSVGameData& Data = FSVGameData::Get();
	for (const TPair<int32, FSVPlacedPiece>& P : Z->Pieces)
	{
		const FSVPieceDef* Def = Data.Building.FindPiece(P.Value.Piece);
		if (!Def || !Def->IsStation() || FVector::Dist(P.Value.Transform.GetLocation(), AtCm) > ReachCm + Def->LocalBoundsM().GetExtent().Size2D() * Cm)
		{
			continue;
		}
		const FSVPlotState* Plot = Z->Plots.Find(P.Value.Plot);
		if (!Plot || Plot->Owner != Player)
		{
			continue;
		}
		const ESVStation Level = Def->Kind == ESVPieceKind::Workshop ? ESVStation::Workshop : ESVStation::Workbench;
		Best = uint8(Level) > uint8(Best) ? Level : Best;
	}
	return Best;
}

int32 USVBuildSubsystem::CoreIn(const FZoneBuild& Z, int32 Plot, int32 Except)
{
	if (Plot == INDEX_NONE)
	{
		return INDEX_NONE;
	}
	const FSVGameData& Data = FSVGameData::Get();
	for (const TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
	{
		const FSVPieceDef* Def = P.Key != Except && P.Value.Plot == Plot ? Data.Building.FindPiece(P.Value.Piece) : nullptr;
		if (Def && Def->Kind == ESVPieceKind::Core)
		{
			return P.Key;
		}
	}
	return INDEX_NONE;
}

int32 USVBuildSubsystem::CoreOf(const FZoneCoord& Zone, int32 Plot) const
{
	const FZoneBuild* Z = ZoneFor(Zone);
	return Z ? CoreIn(*Z, Plot) : INDEX_NONE;
}

bool USVBuildSubsystem::CanPlace(const FString& Builder, FName PieceId, const FVector& AimCm, double YawDeg, const FVector& BuilderCm, FString& OutWhy, FTransform& OutTransform, bool bAdmin,
	int32 MovingId) const
{
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef* Def = Data.Building.FindPiece(PieceId);
	if (!Def)
	{
		OutWhy = TEXT("Unknown piece");
		return false;
	}
	OutTransform = SolarVoid::BuildRules::Snap(Data.Building, *Def, AimCm, YawDeg);
	const FBox Bounds = SolarVoid::BuildRules::PieceBoundsCm(*Def, OutTransform);
	if (!bAdmin && FVector::Dist(Bounds.GetClosestPointTo(BuilderCm), BuilderCm) > Data.Building.BuildReachM * Cm)
	{
		OutWhy = TEXT("Too far away");
		return false;
	}
	const FZoneCoord Coord = Zones->ZoneAt(OutTransform.GetLocation());
	const FZoneBuild* Z = ZoneFor(Coord);
	const ASVZoneActor* Actor = ZoneActor(Coord);
	if (!Z || !Actor || Zones->ZoneAt(Bounds.Min) != Coord || Zones->ZoneAt(Bounds.Max) != Coord)
	{
		OutWhy = TEXT("Cannot build across a zone edge");
		return false;
	}
	const FSVZoneRuntimeState* State = Zones->GetZoneState(Coord);
	if (!State || !SolarVoid::ZoneClock::IsActive(State->State) || State->DeadZone != EDeadZone::None)
	{
		OutWhy = TEXT("Nothing can be built in this zone");
		return false;
	}
	const double SizeM = Data.Server.ZoneSizeMeters;
	if (Z->bAnchor && !bAdmin)
	{
		// GAME_SPEC 9.3: in an Anchor, only on your own plot; the Claim Marker claims a free one.
		const FBox2D Local = Flat(Bounds, Actor->GetActorLocation());
		const int32 Plot = SolarVoid::BuildRules::PlotAt(Data.Building, SizeM, Local.GetCenter());
		if (Plot == INDEX_NONE || !SolarVoid::BuildRules::BoxInPlot(Data.Building, SizeM, Plot, Local))
		{
			OutWhy = TEXT("In an Anchor you can only build inside a plot");
			return false;
		}
		const FSVPlotState* State2 = Z->Plots.Find(Plot);
		const bool bOwned = State2 && State2->IsOwned();
		if (Def->Kind == ESVPieceKind::ClaimMarker)
		{
			if (bOwned)
			{
				OutWhy = State2->Owner == Builder ? TEXT("You already own this plot") : FString::Printf(TEXT("This plot belongs to %s"), *State2->OwnerName);
				return false;
			}
			for (const TPair<FZoneCoord, FZoneBuild>& Other : ZoneBuilds)
			{
				for (const TPair<int32, FSVPlotState>& P : Other.Value.Plots)
				{
					if (P.Value.Owner == Builder)
					{
						OutWhy = TEXT("You already own a plot");
						return false;
					}
				}
			}
		}
		else if (!bOwned || State2->Owner != Builder)
		{
			OutWhy = bOwned ? FString::Printf(TEXT("This plot belongs to %s"), *State2->OwnerName) : TEXT("Claim this plot first (Claim Marker)");
			return false;
		}
		// Owner ruling: one Core per plot, built before anything else; a Core being moved stays on its own plot.
		const FSVPlacedPiece* Moving = MovingId != INDEX_NONE ? Z->Pieces.Find(MovingId) : nullptr;
		if (Moving && Moving->Plot != Plot)
		{
			OutWhy = TEXT("The Core must stay on its plot");
			return false;
		}
		if (!Moving && !SolarVoid::BuildRules::CoreAllows(Def->Kind, CoreIn(*Z, Plot) != INDEX_NONE, OutWhy))
		{
			return false;
		}
	}
	else if (Def->Kind == ESVPieceKind::ClaimMarker && !Z->bAnchor)
	{
		OutWhy = TEXT("Plots can only be claimed in an Anchor");
		return false;
	}
	if (Def->Kind == ESVPieceKind::Core && !Z->bAnchor)
	{
		OutWhy = TEXT("A Core belongs on a claimed plot in an Anchor");
		return false;
	}
	if (Def->IsStation() && !Z->bAnchor)
	{
		// M6.4 (owner ruling): crafting stations go on your own plot in an Anchor.
		OutWhy = FString::Printf(TEXT("A %s belongs on your plot in an Anchor"), *Def->Name);
		return false;
	}
	if (Overlaps(*Def, OutTransform, MovingId))
	{
		OutWhy = TEXT("Something is in the way");
		return false;
	}
	if (Def->Kind == ESVPieceKind::Bank && HasRoof(FVector(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Max.Z + 5.0)))
	{
		// Owner ruling: a Bank cannot be built with a roof over it.
		OutWhy = TEXT("A Bank needs open sky above it");
		return false;
	}
	// Support: the new piece must stand, and must not bring anything else down.
	FSVStructure Trial = Z->Player;
	if (MovingId != INDEX_NONE)
	{
		Trial.Remove(MovingId); // the moved piece leaves its old spot (nothing may rest on it there)
	}
	const bool bGround = IsGrounded(Coord, Bounds);
	Trial.Add(TNumericLimits<int32>::Max(), SolarVoid::BuildRules::PieceFor(Data.Building, *Def, OutTransform, bGround));
	const TArray<int32> Failing = Trial.Evaluate().Failing();
	if (Failing.Contains(TNumericLimits<int32>::Max()))
	{
		OutWhy = TEXT("Nothing holds it up");
		return false;
	}
	if (!Failing.IsEmpty())
	{
		OutWhy = TEXT("Too heavy: something below would give way");
		return false;
	}
	return true;
}

bool USVBuildSubsystem::PlacePiece(const FString& Builder, const FString& BuilderName, FName PieceId, const FVector& AimCm, double YawDeg, const FVector& BuilderCm,
	FString& OutWhy, int32& OutId, FZoneCoord& OutZone, bool bAdmin)
{
	FTransform T;
	if (!bRunning || !CanPlace(Builder, PieceId, AimCm, YawDeg, BuilderCm, OutWhy, T, bAdmin))
	{
		++Stats.Refused;
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef* Def = Data.Building.FindPiece(PieceId);
	OutZone = Zones->ZoneAt(T.GetLocation());
	FZoneBuild& Z = *ZoneFor(OutZone);
	FSVPlacedPiece P;
	P.Id = Z.NextPieceId++;
	P.Piece = PieceId;
	P.Transform = T;
	P.Builder = Builder;
	if (Z.bAnchor)
	{
		const ASVZoneActor* Actor = ZoneActor(OutZone);
		P.Plot = SolarVoid::BuildRules::PlotAt(Data.Building, Data.Server.ZoneSizeMeters, Flat(SolarVoid::BuildRules::PieceBoundsCm(*Def, T), Actor->GetActorLocation()).GetCenter());
		if (Def->Kind == ESVPieceKind::ClaimMarker && P.Plot != INDEX_NONE)
		{
			FSVPlotState& Plot = Z.Plots.FindOrAdd(P.Plot);
			Plot.Owner = Builder;
			Plot.OwnerName = BuilderName;
			Plot.ClaimedTicks = NowTicks();
			Plot.EmptySinceTicks = 0;
			++Stats.Claims;
			UE_LOG(LogSolarVoidBuild, Log, TEXT("SVPlot: %s claimed plot %d in %s"), *Builder, P.Plot, *OutZone.ToString());
		}
	}
	AddPieceInternal(OutZone, Z, P, false);
	OutId = P.Id;
	++Stats.Placed;
	UE_LOG(LogSolarVoidBuild, Log, TEXT("SVBuildPlace: %s placed %s #%d in %s at %s yaw %.0f"), *Builder, *PieceId.ToString(), P.Id, *OutZone.ToString(),
		*T.GetLocation().ToCompactString(), T.Rotator().Yaw);
	return true;
}

bool USVBuildSubsystem::CanMoveCore(const FString& Who, const FZoneCoord& Coord, int32 Id, const FVector& AimCm, double YawDeg, const FVector& WhoCm, FString& OutWhy,
	FTransform& OutTransform) const
{
	const FZoneBuild* Z = ZoneFor(Coord);
	const FSVPlacedPiece* P = Z ? Z->Pieces.Find(Id) : nullptr;
	const FSVPieceDef* Def = P ? FSVGameData::Get().Building.FindPiece(P->Piece) : nullptr;
	if (!Def || Def->Kind != ESVPieceKind::Core)
	{
		OutWhy = TEXT("That is not a Core");
		return false;
	}
	FString PlotOwner;
	PlotOwnerOf(*Z, *P, PlotOwner);
	if (PlotOwner != Who)
	{
		OutWhy = TEXT("Not your Core");
		return false;
	}
	if (!CanPlace(Who, P->Piece, AimCm, YawDeg, WhoCm, OutWhy, OutTransform, false, Id))
	{
		return false;
	}
	if (Zones->ZoneAt(OutTransform.GetLocation()) != Coord)
	{
		OutWhy = TEXT("The Core must stay on its plot");
		return false;
	}
	return true;
}

bool USVBuildSubsystem::MoveCore(const FString& Who, const FZoneCoord& Coord, int32 Id, const FVector& AimCm, double YawDeg, const FVector& WhoCm, FString& OutWhy)
{
	FTransform T;
	if (!bRunning || !CanMoveCore(Who, Coord, Id, AimCm, YawDeg, WhoCm, OutWhy, T))
	{
		return false;
	}
	// The move happens in one step: the Core never leaves its old spot until the new one is accepted.
	FZoneBuild& Z = *ZoneFor(Coord);
	FSVPlacedPiece& P = Z.Pieces[Id];
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef& Def = *Data.Building.FindPiece(P.Piece);
	const FVector From = P.Transform.GetLocation();
	P.Transform = T;
	P.bGrounded = IsGrounded(Coord, SolarVoid::BuildRules::PieceBoundsCm(Def, T));
	FSVStructPiece S = SolarVoid::BuildRules::PieceFor(Data.Building, Def, T, P.bGrounded);
	S.Health = FMath::Clamp(P.Health, 0.0, S.MaxHealth);
	Z.Player.Remove(Id);
	Z.Player.Add(Id, S);
	EnsureActor(Coord, Z)->ServerSetPiece(Id, P.Piece, T, FMath::Max(0.0, P.Health) / P.MaxHealth);
	Z.bNavDirty = true;
	++Stats.CoresMoved;
	UE_LOG(LogSolarVoidBuild, Log, TEXT("SVCoreMoved: %s moved Core #%d of plot %d in %s from %s to %s"), *Who, Id, P.Plot, *Coord.ToString(), *From.ToCompactString(),
		*T.GetLocation().ToCompactString());
	EvaluateAndQueue(Z, INDEX_NONE);
	return true;
}

void USVBuildSubsystem::AddPieceInternal(const FZoneCoord& Coord, FZoneBuild& Z, const FSVPlacedPiece& InPiece, bool bRestored)
{
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef& Def = *Data.Building.FindPiece(InPiece.Piece);
	FSVPlacedPiece P = InPiece;
	const FBox Bounds = SolarVoid::BuildRules::PieceBoundsCm(Def, P.Transform);
	P.bGrounded = IsGrounded(Coord, Bounds);
	FSVStructPiece S = SolarVoid::BuildRules::PieceFor(Data.Building, Def, P.Transform, P.bGrounded);
	P.MaxHealth = S.MaxHealth;
	if (!bRestored)
	{
		P.Health = S.MaxHealth;
	}
	P.Health = FMath::Clamp(P.Health, 0.0, S.MaxHealth);
	S.Health = P.Health;
	Z.Player.Add(P.Id, S);
	Z.Pieces.Add(P.Id, P);
	EnsureActor(Coord, Z)->ServerSetPiece(P.Id, P.Piece, P.Transform, P.Health / P.MaxHealth);
	if (BlocksNav(Def) && P.bGrounded)
	{
		Z.bNavDirty = true;
	}
	if (P.Plot != INDEX_NONE)
	{
		Z.bPlotsDirty = true;
		FSVPlotState* Plot = Z.Plots.Find(P.Plot);
		if (!bRestored && Def.Kind == ESVPieceKind::Core && Plot && SolarVoid::BuildRules::OnCoreBuilt(*Plot))
		{
			++Stats.CoresRestored;
			UE_LOG(LogSolarVoidBuild, Log, TEXT("SVCore: new Core #%d on plot %d in %s: the base of %s stops falling apart"), P.Id, P.Plot, *Coord.ToString(), *Plot->Owner);
			OnCoreRestored.Broadcast(Coord, P.Plot, Plot->Owner, 0.0);
		}
	}
	OnPieceAdded.Broadcast(Coord, P, Def, ESVPieceGone::Destroyed);
}

void USVBuildSubsystem::RemovePiece(const FZoneCoord& Coord, FZoneBuild& Z, int32 Id, ESVPieceGone Why)
{
	FSVPlacedPiece P;
	if (!Z.Pieces.RemoveAndCopyValue(Id, P))
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef* Def = Data.Building.FindPiece(P.Piece);
	Z.Player.Remove(Id);
	Z.QueuedKeys.Remove(QueueKey(INDEX_NONE, Id));
	if (Z.Actor.IsValid())
	{
		Z.Actor->ServerRemovePiece(Id);
	}
	if (Def && BlocksNav(*Def) && P.bGrounded)
	{
		Z.bNavDirty = true;
	}
	if (P.Plot != INDEX_NONE)
	{
		Z.bPlotsDirty = true;
	}
	if (Def)
	{
		OnPieceRemoved.Broadcast(Coord, P, *Def, Why);
	}
	// Owner ruling: a broken Core starts the whole base falling apart.
	FSVPlotState* Plot = P.Plot != INDEX_NONE ? Z.Plots.Find(P.Plot) : nullptr;
	if (Def && Def->Kind == ESVPieceKind::Core && Why == ESVPieceGone::Destroyed && Plot && Plot->IsOwned() && !Plot->IsFallingApart())
	{
		const FSVGameData& GameData = FSVGameData::Get();
		SolarVoid::BuildRules::OnCoreLost(*Plot, NowTicks());
		++Stats.CoresLost;
		const double Left = SolarVoid::BuildRules::CoreFallApartSeconds(GameData);
		UE_LOG(LogSolarVoidBuild, Log, TEXT("SVCore: Core #%d of plot %d in %s broke: the base of %s falls apart within %.0f s"), Id, P.Plot, *Coord.ToString(), *Plot->Owner, Left);
		OnCoreLost.Broadcast(Coord, P.Plot, Plot->Owner, Left);
	}
}

void USVBuildSubsystem::HandlePieceHit(ASVStructureActor& Actor, int32 Id, const FSVHit& Hit)
{
	const FName Source = Hit.StructureSource.IsNone() ? FName(TEXT("melee")) : Hit.StructureSource;
	DamagePiece(Actor.GetCoord(), Id, Hit.Damage, Source, Hit.InstigatorKey);
}

double USVBuildSubsystem::DamagePiece(const FZoneCoord& Coord, int32 Id, double Raw, FName Source, const FString& AttackerKey)
{
	FZoneBuild* Z = ZoneFor(Coord);
	FSVPlacedPiece* P = Z ? Z->Pieces.Find(Id) : nullptr;
	// Already broken and waiting for its collapse wave: further blows land on nothing (found by the wipe test: three Echo
	// blows in one frame logged the Core broken three times).
	if (!P || P->Health <= 0.0)
	{
		return 0.0;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FString PlotOwner;
	PlotOwnerOf(*Z, *P, PlotOwner);
	// Owner ruling: in an Anchor a player may damage only unowned structures and their own.
	if (!SolarVoid::BuildRules::CanDamage(Z->bAnchor, AttackerKey, PlotOwner))
	{
		++Stats.DeniedHits;
		UE_LOG(LogSolarVoidBuild, Verbose, TEXT("SVBuildHit: %s may not damage #%d in %s (plot of %s)"), *AttackerKey, Id, *Coord.ToString(), *PlotOwner);
		return 0.0;
	}
	const double Damage = SolarVoid::BuildRules::StructureDamage(Data.Building, Source, Raw, Z->bAnchor);
	P->Health -= Damage;
	if (AttackerKey.IsEmpty())
	{
		++Stats.EchoHits;
	}
	Z->Player.SetHealth(Id, P->Health);
	if (Z->Actor.IsValid())
	{
		Z->Actor->ServerSetHealth(Id, FMath::Max(0.0, P->Health) / P->MaxHealth);
	}
	UE_LOG(LogSolarVoidBuild, Verbose, TEXT("SVBuildHit: #%d %s in %s %s %.1f -> %.1f left"), Id, *P->Piece.ToString(), *Coord.ToString(), *Source.ToString(), Damage, P->Health);
	if (P->Health <= 0.0)
	{
		UE_LOG(LogSolarVoidBuild, Log, TEXT("SVBuildBroken: #%d %s in %s broken by %s (%s)"), Id, *P->Piece.ToString(), *Coord.ToString(), *Source.ToString(),
			AttackerKey.IsEmpty() ? TEXT("no player") : *AttackerKey);
		Enqueue(*Z, INDEX_NONE, Id);
		Z->NextWaveAt = FMath::Min(Z->NextWaveAt, ServerTime());
	}
	else
	{
		EvaluateAndQueue(*Z, INDEX_NONE);
	}
	return Damage;
}

bool USVBuildSubsystem::SalvagePiece(const FString& Who, const FZoneCoord& Coord, int32 Id, const FVector& WhoCm, FString& OutWhy, TArray<FSVItemCost>& OutItems)
{
	FZoneBuild* Z = ZoneFor(Coord);
	const FSVPlacedPiece* P = Z ? Z->Pieces.Find(Id) : nullptr;
	if (!P)
	{
		OutWhy = TEXT("Nothing to salvage");
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef* Def = Data.Building.FindPiece(P->Piece);
	FString PlotOwner;
	PlotOwnerOf(*Z, *P, PlotOwner);
	if (Z->bAnchor && PlotOwner != Who)
	{
		OutWhy = TEXT("Not your plot");
		return false;
	}
	if (FVector::Dist(SolarVoid::BuildRules::PieceBoundsCm(*Def, P->Transform).GetClosestPointTo(WhoCm), WhoCm) > Data.Building.BuildReachM * Cm)
	{
		OutWhy = TEXT("Too far away");
		return false;
	}
	if (Def->Kind == ESVPieceKind::ClaimMarker)
	{
		// Taking the marker gives the plot up, so only once nothing else stands on it.
		for (const TPair<int32, FSVPlacedPiece>& Other : Z->Pieces)
		{
			if (Other.Key != Id && Other.Value.Plot == P->Plot)
			{
				OutWhy = TEXT("Take everything else off the plot first");
				return false;
			}
		}
	}
	if (Def->Kind == ESVPieceKind::Core)
	{
		// Taking the Core down would bring the base down: only once nothing but the Claim Marker is left. Move it instead.
		for (const TPair<int32, FSVPlacedPiece>& Other : Z->Pieces)
		{
			const FSVPieceDef* OtherDef = Other.Key != Id && Other.Value.Plot == P->Plot ? Data.Building.FindPiece(Other.Value.Piece) : nullptr;
			if (OtherDef && OtherDef->Kind != ESVPieceKind::ClaimMarker)
			{
				OutWhy = TEXT("Take everything else off the plot first (press H to move the Core)");
				return false;
			}
		}
	}
	if (Def->IsStorage() || Def->Kind == ESVPieceKind::Bank)
	{
		// The game mode empties chests onto the ground (OnPieceRemoved, Salvaged); a Bank's items are the players' own, untouched.
	}
	OutItems = SolarVoid::BuildRules::Salvage(Data.Building, *Def, P->Health / P->MaxHealth);
	const int32 Plot = P->Plot;
	RemovePiece(Coord, *Z, Id, ESVPieceGone::Salvaged);
	if (Def->Kind == ESVPieceKind::ClaimMarker && Z->Plots.Contains(Plot))
	{
		UE_LOG(LogSolarVoidBuild, Log, TEXT("SVPlot: %s gave up plot %d in %s"), *Who, Plot, *Coord.ToString());
		Z->Plots.Remove(Plot);
		Z->bPlotsDirty = true;
	}
	EvaluateAndQueue(*Z, INDEX_NONE);
	++Stats.Salvaged;
	UE_LOG(LogSolarVoidBuild, Log, TEXT("SVBuildSalvage: %s took #%d %s in %s"), *Who, Id, *Def->Id.ToString(), *Coord.ToString());
	return true;
}

bool USVBuildSubsystem::RepairCost(const FString& Who, const FZoneCoord& Coord, int32 Id, const FVector& WhoCm, FString& OutWhy, TArray<FSVItemCost>& OutCost) const
{
	const FZoneBuild* Z = ZoneFor(Coord);
	const FSVPlacedPiece* P = Z ? Z->Pieces.Find(Id) : nullptr;
	if (!P)
	{
		OutWhy = TEXT("Nothing to repair");
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef* Def = Data.Building.FindPiece(P->Piece);
	FString PlotOwner;
	PlotOwnerOf(*Z, *P, PlotOwner);
	if (Z->bAnchor && PlotOwner != Who)
	{
		OutWhy = TEXT("Not your plot");
		return false;
	}
	if (FVector::Dist(SolarVoid::BuildRules::PieceBoundsCm(*Def, P->Transform).GetClosestPointTo(WhoCm), WhoCm) > Data.Building.BuildReachM * Cm)
	{
		OutWhy = TEXT("Too far away");
		return false;
	}
	if (P->Health >= P->MaxHealth)
	{
		OutWhy = TEXT("Not damaged");
		return false;
	}
	OutCost = SolarVoid::BuildRules::RepairCost(*Def, P->Health / P->MaxHealth);
	return true;
}

void USVBuildSubsystem::Repair(const FZoneCoord& Coord, int32 Id)
{
	FZoneBuild* Z = ZoneFor(Coord);
	FSVPlacedPiece* P = Z ? Z->Pieces.Find(Id) : nullptr;
	if (!P)
	{
		return;
	}
	P->Health = P->MaxHealth;
	Z->Player.SetHealth(Id, P->Health);
	if (Z->Actor.IsValid())
	{
		Z->Actor->ServerSetHealth(Id, 1.0);
	}
	++Stats.Repaired;
}

bool USVBuildSubsystem::PieceInFront(const FVector& EyeCm, const FVector& Dir, double ReachCm, FZoneCoord& OutZone, int32& OutId) const
{
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVBuildAim), false);
	FHitResult Hit;
	if (!GetWorld()->LineTraceSingleByObjectType(Hit, EyeCm, EyeCm + Dir * ReachCm, Objects, Params))
	{
		return false;
	}
	const ASVStructureActor* Actor = Cast<ASVStructureActor>(Hit.GetActor());
	const int32 Id = Actor ? Actor->PieceAt(Hit.GetComponent(), Hit.Item) : INDEX_NONE;
	if (Id == INDEX_NONE)
	{
		return false;
	}
	OutZone = Actor->GetCoord();
	OutId = Id;
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Area damage and Echoes

int32 USVBuildSubsystem::Explode(const FVector& CenterCm, double RadiusCm, double Damage, const FString& AttackerKey)
{
	USVCueSubsystem::Send(this, SolarVoid::Cues::Explosion, CenterCm); // M6.8
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVExplode), false);
	TArray<FOverlapResult> Hits;
	GetWorld()->OverlapMultiByObjectType(Hits, CenterCm, FQuat::Identity, Objects, FCollisionShape::MakeSphere(float(RadiusCm)), Params);
	TSet<TPair<const UPrimitiveComponent*, int32>> Done;
	int32 Count = 0;
	int32 Protected = 0;
	for (const FOverlapResult& O : Hits)
	{
		const UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(O.GetComponent());
		if (!Ism || Done.Contains(TPair<const UPrimitiveComponent*, int32>(Ism, O.ItemIndex)))
		{
			continue;
		}
		Done.Add(TPair<const UPrimitiveComponent*, int32>(Ism, O.ItemIndex));
		FTransform T;
		if (!Ism->GetInstanceTransform(O.ItemIndex, T, true))
		{
			continue;
		}
		const FBox Box = FBox(FVector(-50.0), FVector(50.0)).TransformBy(T);
		// Full damage at the centre, half at the edge.
		const double Hit = SolarVoid::BuildRules::ExplosionDamageAt(Damage, RadiusCm, FMath::Min(RadiusCm, FMath::Sqrt(Box.ComputeSquaredDistanceToPoint(CenterCm))));
		if (const ASVStructureActor* SA = Cast<ASVStructureActor>(O.GetActor()))
		{
			const int32 Id = SA->PieceAt(Ism, O.ItemIndex);
			if (Id == INDEX_NONE)
			{
				continue;
			}
			// Owner ruling: explosives never damage structures in Anchors.
			if (!SolarVoid::BuildRules::ExplosiveDamagesStructure(IsAnchor(SA->GetCoord())))
			{
				++Protected;
			}
			else if (DamagePiece(SA->GetCoord(), Id, Hit, TEXT("explosive"), AttackerKey) > 0.0)
			{
				++Count;
			}
		}
		else if (const ASVZoneActor* ZA = Cast<ASVZoneActor>(O.GetActor()))
		{
			const int32 Packed = ZA->CellAt(Ism, O.ItemIndex);
			if (Packed == INDEX_NONE)
			{
				continue;
			}
			if (!SolarVoid::BuildRules::ExplosiveDamagesStructure(IsAnchor(ZA->GetPublicState().Coord)))
			{
				++Protected;
			}
			else if (DamageCell(ZA->GetPublicState().Coord, Packed, Hit, TEXT("explosive"), AttackerKey) > 0.0)
			{
				++Count;
			}
		}
	}
	Stats.AnchorBlastsBlocked += Protected;
	UE_LOG(LogSolarVoidBuild, Log, TEXT("SVExplode: %s at %s radius %.0f m: %d structure part(s) hit, %d in an Anchor untouched"), AttackerKey.IsEmpty() ? TEXT("world") : *AttackerKey,
		*CenterCm.ToCompactString(), RadiusCm / Cm, Count, Protected);
	return Count;
}

bool USVBuildSubsystem::FindStructureNear(const FVector& FromCm, double ReachCm, FVector& OutPointCm) const
{
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVEchoStructure), false);
	TArray<FOverlapResult> Hits;
	GetWorld()->OverlapMultiByObjectType(Hits, FromCm, FQuat::Identity, Objects, FCollisionShape::MakeSphere(float(ReachCm)), Params);
	double Best = TNumericLimits<double>::Max();
	for (const FOverlapResult& O : Hits)
	{
		const UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(O.GetComponent());
		const ISVHittable* Hittable = Cast<ISVHittable>(O.GetActor());
		FTransform T;
		if (!Ism || !Hittable || !Hittable->SVIsHittablePart(Ism, O.ItemIndex) || !Ism->GetInstanceTransform(O.ItemIndex, T, true))
		{
			continue;
		}
		const FVector Point = FBox(FVector(-50.0), FVector(50.0)).TransformBy(T).GetClosestPointTo(FromCm);
		const double D = FVector::DistSquared(Point, FromCm);
		if (D < Best)
		{
			Best = D;
			OutPointCm = Point;
		}
	}
	return Best < TNumericLimits<double>::Max();
}

bool USVBuildSubsystem::EchoAttack(const FVector& FromCm, double ReachCm, double Damage)
{
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVEchoStructure), false);
	TArray<FOverlapResult> Hits;
	GetWorld()->OverlapMultiByObjectType(Hits, FromCm, FQuat::Identity, Objects, FCollisionShape::MakeSphere(float(ReachCm)), Params);
	double Best = TNumericLimits<double>::Max();
	const FOverlapResult* Target = nullptr;
	for (const FOverlapResult& O : Hits)
	{
		const UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(O.GetComponent());
		const ISVHittable* Hittable = Cast<ISVHittable>(O.GetActor());
		FTransform T;
		if (!Ism || !Hittable || !Hittable->SVIsHittablePart(Ism, O.ItemIndex) || !Ism->GetInstanceTransform(O.ItemIndex, T, true))
		{
			continue;
		}
		const double D = FBox(FVector(-50.0), FVector(50.0)).TransformBy(T).ComputeSquaredDistanceToPoint(FromCm);
		if (D < Best)
		{
			Best = D;
			Target = &O;
		}
	}
	if (!Target)
	{
		return false;
	}
	const UPrimitiveComponent* Comp = Target->GetComponent();
	if (const ASVStructureActor* SA = Cast<ASVStructureActor>(Target->GetActor()))
	{
		return DamagePiece(SA->GetCoord(), SA->PieceAt(Comp, Target->ItemIndex), Damage, TEXT("echo"), FString()) > 0.0;
	}
	if (const ASVZoneActor* ZA = Cast<ASVZoneActor>(Target->GetActor()))
	{
		return DamageCell(ZA->GetPublicState().Coord, ZA->CellAt(Comp, Target->ItemIndex), Damage, TEXT("echo"), FString()) > 0.0;
	}
	return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// Collapse

void USVBuildSubsystem::Enqueue(FZoneBuild& Z, int32 Building, int32 Id)
{
	const int64 Key = QueueKey(Building, Id);
	if (Z.QueuedKeys.Contains(Key))
	{
		return;
	}
	Z.QueuedKeys.Add(Key);
	FQueued Q;
	Q.Building = Building;
	Q.Id = Id;
	Z.Queue.Add(Q);
	PeakQueue = FMath::Max(PeakQueue, Z.Queue.Num());
	if (Z.Queue.Num() == 1)
	{
		Z.NextWaveAt = FMath::Max(Z.NextWaveAt, ServerTime() + FSVGameData::Get().Building.CollapseWaveS);
	}
}

void USVBuildSubsystem::EvaluateAndQueue(FZoneBuild& Z, int32 Building)
{
	auto Check = [this, &Z](int32 B, const FSVStructure& S)
	{
		for (const int32 Id : S.Evaluate().Failing())
		{
			Enqueue(Z, B, Id);
		}
	};
	if (Building == INDEX_NONE)
	{
		Check(INDEX_NONE, Z.Player);
	}
	else if (const FSVStructure* S = Z.Buildings.Find(Building))
	{
		Check(Building, *S);
	}
}

void USVBuildSubsystem::RunWave(const FZoneCoord& Coord, FZoneBuild& Z)
{
	const FSVGameData& Data = FSVGameData::Get();
	const int32 Take = Data.Building.MaxBreaksPerWave > 0 ? FMath::Min(Data.Building.MaxBreaksPerWave, Z.Queue.Num()) : Z.Queue.Num();
	TArray<FQueued> Now(Z.Queue.GetData(), Take);
	Z.Queue.RemoveAt(0, Take);
	TArray<int32> Cells;
	TSet<int32> Touched;
	FBox Area(ForceInit);
	ASVZoneActor* Actor = ZoneActor(Coord);
	for (const FQueued& Q : Now)
	{
		Z.QueuedKeys.Remove(QueueKey(Q.Building, Q.Id));
		if (Q.Building == INDEX_NONE)
		{
			if (const FSVPlacedPiece* P = Z.Pieces.Find(Q.Id))
			{
				Area += P->Transform.GetLocation();
				RemovePiece(Coord, Z, Q.Id, ESVPieceGone::Destroyed);
				++Stats.PiecesBroken;
			}
			Touched.Add(INDEX_NONE);
			continue;
		}
		const int32 Packed = ASVZoneActor::PackCell(Q.Building, Q.Id);
		if (Z.Broken.Contains(Packed))
		{
			continue;
		}
		if (FSVStructure* S = Z.Buildings.Find(Q.Building))
		{
			S->Remove(Q.Id);
		}
		Z.Broken.Add(Packed);
		Z.CellHealth.Remove(Packed);
		Cells.Add(Packed);
		Touched.Add(Q.Building);
		bool bGround = false;
		if (Actor)
		{
			Area += CellBounds(*Actor, Packed, &bGround);
		}
		if (bGround)
		{
			Z.bNavDirty = true;
		}
		++Stats.CellsBroken;
	}
	if (Actor && !Cells.IsEmpty())
	{
		Actor->ServerBreakCells(Cells);
	}
	for (const int32 B : Touched)
	{
		EvaluateAndQueue(Z, B);
	}
	++Stats.Waves;
	Z.NextWaveAt = ServerTime() + Data.Building.CollapseWaveS;
	// GAME_SPEC 4.4: a collapse is loud.
	if (Area.IsValid && Data.Building.CollapseNoiseRadiusM > 0.0)
	{
		if (USVNoiseSubsystem* Noise = GetWorld()->GetSubsystem<USVNoiseSubsystem>())
		{
			Noise->ReportNoise(Area.GetCenter(), float(Data.Building.CollapseNoiseRadiusM * Cm), nullptr, TEXT("building_collapse"));
		}
	}
	UE_LOG(LogSolarVoidBuild, Log, TEXT("SVCollapseWave: %s broke %d (%d cell(s)), %d still queued"), *Coord.ToString(), Now.Num(), Cells.Num(), Z.Queue.Num());
}

// ---------------------------------------------------------------------------------------------------------------------
// Plots

int32 USVBuildSubsystem::PlotAt(const FVector& WorldCm, FZoneCoord* OutZone) const
{
	if (!Zones.IsValid())
	{
		return INDEX_NONE;
	}
	const FZoneCoord Coord = Zones->ZoneAt(WorldCm);
	const ASVZoneActor* Actor = ZoneActor(Coord);
	if (!Actor || !IsAnchor(Coord))
	{
		return INDEX_NONE;
	}
	if (OutZone)
	{
		*OutZone = Coord;
	}
	const FSVGameData& Data = FSVGameData::Get();
	return SolarVoid::BuildRules::PlotAt(Data.Building, Data.Server.ZoneSizeMeters, FVector2D((WorldCm - Actor->GetActorLocation()) / Cm));
}

const FSVPlotState* USVBuildSubsystem::FindPlot(const FZoneCoord& Zone, int32 Index) const
{
	const FZoneBuild* Z = ZoneFor(Zone);
	return Z ? Z->Plots.Find(Index) : nullptr;
}

bool USVBuildSubsystem::HomeOf(const FString& Owner, FVector& OutCm) const
{
	if (Owner.IsEmpty())
	{
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	for (const TPair<FZoneCoord, FZoneBuild>& Z : ZoneBuilds)
	{
		const ASVZoneActor* Actor = ZoneActor(Z.Key);
		for (const TPair<int32, FSVPlotState>& P : Z.Value.Plots)
		{
			if (P.Value.Owner != Owner || !Actor)
			{
				continue;
			}
			for (const TPair<int32, FSVPlacedPiece>& Piece : Z.Value.Pieces)
			{
				const FSVPieceDef* Def = Data.Building.FindPiece(Piece.Value.Piece);
				if (Def && Def->Kind == ESVPieceKind::Core && Piece.Value.Plot == P.Key)
				{
					OutCm = Piece.Value.Transform.GetLocation();
					return true;
				}
			}
			const FBox2D Bounds = SolarVoid::BuildRules::PlotBoundsM(Data.Building, Data.Server.ZoneSizeMeters, P.Key);
			OutCm = Actor->GetActorLocation() + FVector(Bounds.GetCenter() * 100.0, 0.0);
			return true;
		}
	}
	return false;
}

TArray<TTuple<FZoneCoord, int32, double>> USVBuildSubsystem::PlotsOf(const FString& Owner) const
{
	TArray<TTuple<FZoneCoord, int32, double>> Out;
	const FSVGameData& Data = FSVGameData::Get();
	const int64 Ticks = NowTicks();
	for (const TPair<FZoneCoord, FZoneBuild>& Z : ZoneBuilds)
	{
		for (const TPair<int32, FSVPlotState>& P : Z.Value.Plots)
		{
			if (P.Value.Owner == Owner)
			{
				Out.Add(MakeTuple(Z.Key, P.Key, SolarVoid::BuildRules::PlotSecondsLeft(Data, P.Value, Ticks)));
			}
		}
	}
	return Out;
}

void USVBuildSubsystem::UpdatePlotTimers(const FZoneCoord& Coord, FZoneBuild& Z)
{
	if (!Z.bAnchor || Z.Plots.IsEmpty())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const int64 Ticks = NowTicks();
	TMap<int32, int32> Built;
	TMap<int32, int32> Standing;
	for (const TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
	{
		const FSVPieceDef* Def = Data.Building.FindPiece(P.Value.Piece);
		if (Def && P.Value.Plot != INDEX_NONE)
		{
			Standing.FindOrAdd(P.Value.Plot)++;
			if (CountsAsBuilt(*Def))
			{
				Built.FindOrAdd(P.Value.Plot)++;
			}
		}
	}
	TArray<int32> Lost;
	TSet<int32> FellApart;
	for (TPair<int32, FSVPlotState>& P : Z.Plots)
	{
		// Owner ruling: once a falling base has nothing left standing, the owner loses the plot at once.
		if (SolarVoid::BuildRules::LostToFallingApart(P.Value, Standing.FindRef(P.Key)))
		{
			Lost.Add(P.Key);
			FellApart.Add(P.Key);
			continue;
		}
		if (P.Value.IsFallingApart())
		{
			continue; // the empty-plot timer waits: the base is going anyway unless a Core is rebuilt
		}
		const int32 Count = Built.FindRef(P.Key);
		const int64 WasEmptySince = P.Value.EmptySinceTicks;
		if (SolarVoid::BuildRules::UpdatePlotTimer(P.Value, Count, Ticks))
		{
			const double Left = SolarVoid::BuildRules::PlotSecondsLeft(Data, P.Value, Ticks);
			UE_LOG(LogSolarVoidBuild, Log, TEXT("SVPlot: plot %d in %s of %s is empty: lost in %.0f s unless built on"), P.Key, *Coord.ToString(), *P.Value.Owner, Left);
			OnPlotTimerStarted.Broadcast(Coord, P.Key, P.Value.Owner, Left);
		}
		if (WasEmptySince != P.Value.EmptySinceTicks)
		{
			Z.bPlotsDirty = true;
		}
		if (SolarVoid::BuildRules::PlotExpired(Data, P.Value, Ticks))
		{
			Lost.Add(P.Key);
		}
	}
	for (const int32 Index : Lost)
	{
		FSVPlotState Plot;
		Z.Plots.RemoveAndCopyValue(Index, Plot);
		TArray<int32> Ids;
		for (const TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
		{
			if (P.Value.Plot == Index)
			{
				Ids.Add(P.Key);
			}
		}
		for (const int32 Id : Ids)
		{
			RemovePiece(Coord, Z, Id, ESVPieceGone::Expired);
		}
		++Stats.PlotsLost;
		Z.bPlotsDirty = true;
		if (FellApart.Contains(Index))
		{
			++Stats.FellApart;
			UE_LOG(LogSolarVoidBuild, Log, TEXT("SVPlot: plot %d in %s fell apart after its Core broke; %s lost it"), Index, *Coord.ToString(), *Plot.Owner);
			OnPlotLost.Broadcast(Coord, Index, Plot.Owner, -1.0); // -1: fell apart (not expired)
		}
		else
		{
			UE_LOG(LogSolarVoidBuild, Log, TEXT("SVPlot: plot %d in %s expired; %s lost it"), Index, *Coord.ToString(), *Plot.Owner);
			OnPlotLost.Broadcast(Coord, Index, Plot.Owner, 0.0);
		}
	}
}

void USVBuildSubsystem::PublishPlots(const FZoneCoord& Coord, FZoneBuild& Z)
{
	Z.bPlotsDirty = false;
	if (!Z.bAnchor)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const int64 Ticks = NowTicks();
	const double Now = ServerTime();
	TArray<FSVPlotRep> Reps;
	for (const TPair<int32, FSVPlotState>& P : Z.Plots)
	{
		FSVPlotRep R;
		R.Index = P.Key;
		R.OwnerName = P.Value.OwnerName;
		R.ExpiresAt = P.Value.EmptySinceTicks != 0 ? Now + SolarVoid::BuildRules::PlotSecondsLeft(Data, P.Value, Ticks) : 0.0;
		Reps.Add(R);
	}
	Reps.Sort([](const FSVPlotRep& A, const FSVPlotRep& B) { return A.Index < B.Index; });
	EnsureActor(Coord, Z)->ServerSetPlots(Reps);
}

void USVBuildSubsystem::PublishObstacles(const FZoneCoord& Coord, FZoneBuild& Z)
{
	Z.bNavDirty = false;
	const ASVZoneActor* Actor = ZoneActor(Coord);
	if (!Actor)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FVector O = Actor->GetActorLocation();
	TArray<FBox2D> Blocked;
	TArray<FBox2D> Cleared;
	for (const TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
	{
		const FSVPieceDef* Def = Data.Building.FindPiece(P.Value.Piece);
		if (Def && BlocksNav(*Def) && P.Value.bGrounded)
		{
			Blocked.Add(Flat(SolarVoid::BuildRules::PieceBoundsCm(*Def, P.Value.Transform), O));
		}
	}
	for (const int32 Packed : Z.Broken)
	{
		bool bGround = false;
		const FBox Box = CellBounds(*Actor, Packed, &bGround);
		if (bGround && Box.IsValid)
		{
			Cleared.Add(Flat(Box, O));
		}
	}
	OnObstaclesChanged.Broadcast(Coord, Blocked, Cleared);
}

// ---------------------------------------------------------------------------------------------------------------------
// Tick, decay

void USVBuildSubsystem::TickDecay(double Seconds)
{
	const FSVGameData& Data = FSVGameData::Get();
	for (TPair<FZoneCoord, FZoneBuild>& Pair : ZoneBuilds)
	{
		FZoneBuild& Z = Pair.Value;
		if (Z.Pieces.IsEmpty())
		{
			continue;
		}
		bool bChanged = false;
		for (TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
		{
			// GAME_SPEC 9.1: everything built decays, slowly in Anchors.
			const double Loss = SolarVoid::BuildRules::DecayPerSecond(Data, Z.bAnchor, P.Value.MaxHealth) * Seconds;
			if (Loss <= 0.0)
			{
				continue;
			}
			P.Value.Health -= Loss;
			Z.Player.SetHealth(P.Key, P.Value.Health);
			if (Z.Actor.IsValid())
			{
				Z.Actor->ServerSetHealth(P.Key, FMath::Max(0.0, P.Value.Health) / P.Value.MaxHealth);
			}
			if (P.Value.Health <= 0.0)
			{
				Enqueue(Z, INDEX_NONE, P.Key);
				++Stats.Decayed;
			}
			bChanged = true;
		}
		if (bChanged)
		{
			EvaluateAndQueue(Z, INDEX_NONE);
		}
	}
}

void USVBuildSubsystem::TickFallApart(double Seconds)
{
	const FSVGameData& Data = FSVGameData::Get();
	for (TPair<FZoneCoord, FZoneBuild>& Pair : ZoneBuilds)
	{
		FZoneBuild& Z = Pair.Value;
		bool bChanged = false;
		for (TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
		{
			const FSVPlotState* Plot = P.Value.Plot != INDEX_NONE ? Z.Plots.Find(P.Value.Plot) : nullptr;
			if (!Plot || !Plot->IsFallingApart())
			{
				continue;
			}
			// Owner ruling: every piece of a base whose Core broke loses its full health over core_fall_apart_hours.
			P.Value.Health -= SolarVoid::BuildRules::FallApartPerSecond(Data, P.Value.MaxHealth) * Seconds;
			Z.Player.SetHealth(P.Key, P.Value.Health);
			if (Z.Actor.IsValid())
			{
				Z.Actor->ServerSetHealth(P.Key, FMath::Max(0.0, P.Value.Health) / P.Value.MaxHealth);
			}
			if (P.Value.Health <= 0.0)
			{
				Enqueue(Z, INDEX_NONE, P.Key);
			}
			bChanged = true;
		}
		if (bChanged)
		{
			EvaluateAndQueue(Z, INDEX_NONE);
		}
	}
}

void USVBuildSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bRunning)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const double Now = ServerTime();
	for (TPair<FZoneCoord, FZoneBuild>& Pair : ZoneBuilds)
	{
		FZoneBuild& Z = Pair.Value;
		if (!Z.Queue.IsEmpty() && Now >= Z.NextWaveAt)
		{
			RunWave(Pair.Key, Z);
		}
	}
	DecayAccum += DeltaTime;
	if (DecayAccum >= FMath::Max(0.1, Data.Building.DecayIntervalS))
	{
		TickDecay(DecayAccum);
		DecayAccum = 0.0;
	}
	PlotAccum += DeltaTime;
	if (PlotAccum >= 1.0)
	{
		TickFallApart(PlotAccum);
		PlotAccum = 0.0;
		for (TPair<FZoneCoord, FZoneBuild>& Pair : ZoneBuilds)
		{
			UpdatePlotTimers(Pair.Key, Pair.Value);
		}
	}
	for (TPair<FZoneCoord, FZoneBuild>& Pair : ZoneBuilds)
	{
		if (Pair.Value.bPlotsDirty)
		{
			PublishPlots(Pair.Key, Pair.Value);
		}
		if (Pair.Value.bNavDirty)
		{
			PublishObstacles(Pair.Key, Pair.Value);
		}
	}
	if (bHashLog)
	{
		HashWatcher.Tick(*GetWorld(), DeltaTime, TEXT("server"));
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Save

void USVBuildSubsystem::SaveNow() const
{
	const FString Path = SavePath();
	if (!bRunning || Path.IsEmpty())
	{
		return;
	}
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), SaveVersion);
	TArray<TSharedPtr<FJsonValue>> ZoneList;
	auto WriteZone = [&ZoneList](const FZoneCoord& Coord, const FZoneBuild& Z)
	{
		if (Z.Pieces.IsEmpty() && Z.Broken.IsEmpty() && Z.Plots.IsEmpty() && Z.CellHealth.IsEmpty())
		{
			return;
		}
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetNumberField(TEXT("x"), Coord.X);
		O->SetNumberField(TEXT("y"), Coord.Y);
		O->SetNumberField(TEXT("generation"), Z.Generation);
		O->SetNumberField(TEXT("next_id"), Z.NextPieceId);
		TArray<TSharedPtr<FJsonValue>> Broken;
		for (const int32 B : Z.Broken)
		{
			Broken.Add(MakeShared<FJsonValueNumber>(B));
		}
		O->SetArrayField(TEXT("broken"), Broken);
		TSharedRef<FJsonObject> Cells = MakeShared<FJsonObject>();
		for (const TPair<int32, double>& C : Z.CellHealth)
		{
			Cells->SetNumberField(FString::FromInt(C.Key), C.Value);
		}
		O->SetObjectField(TEXT("cell_health"), Cells);
		TArray<TSharedPtr<FJsonValue>> Pieces;
		for (const TPair<int32, FSVPlacedPiece>& P : Z.Pieces)
		{
			TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetNumberField(TEXT("id"), P.Key);
			J->SetStringField(TEXT("piece"), P.Value.Piece.ToString());
			const FVector L = P.Value.Transform.GetLocation();
			J->SetNumberField(TEXT("x"), L.X);
			J->SetNumberField(TEXT("y"), L.Y);
			J->SetNumberField(TEXT("z"), L.Z);
			J->SetNumberField(TEXT("yaw"), P.Value.Transform.Rotator().Yaw);
			J->SetNumberField(TEXT("health"), P.Value.Health);
			J->SetStringField(TEXT("builder"), P.Value.Builder);
			J->SetNumberField(TEXT("plot"), P.Value.Plot);
			Pieces.Add(MakeShared<FJsonValueObject>(J));
		}
		O->SetArrayField(TEXT("pieces"), Pieces);
		TArray<TSharedPtr<FJsonValue>> Plots;
		for (const TPair<int32, FSVPlotState>& P : Z.Plots)
		{
			TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetNumberField(TEXT("index"), P.Key);
			J->SetStringField(TEXT("owner"), P.Value.Owner);
			J->SetStringField(TEXT("owner_name"), P.Value.OwnerName);
			J->SetStringField(TEXT("claimed"), LexToString(P.Value.ClaimedTicks));
			J->SetStringField(TEXT("empty_since"), LexToString(P.Value.EmptySinceTicks));
			J->SetStringField(TEXT("core_lost"), LexToString(P.Value.CoreLostTicks));
			Plots.Add(MakeShared<FJsonValueObject>(J));
		}
		O->SetArrayField(TEXT("plots"), Plots);
		ZoneList.Add(MakeShared<FJsonValueObject>(O));
	};
	for (const TPair<FZoneCoord, FZoneBuild>& Z : ZoneBuilds)
	{
		WriteZone(Z.Key, Z.Value);
	}
	// Zones not rebuilt yet since the restart keep their saved state.
	for (const TPair<FZoneCoord, TSharedPtr<FJsonObject>>& P : PendingRestore)
	{
		if (!ZoneBuilds.Contains(P.Key) && P.Value.IsValid())
		{
			ZoneList.Add(MakeShared<FJsonValueObject>(P.Value));
		}
	}
	Root->SetArrayField(TEXT("zones"), ZoneList);
	FString Error;
	if (!SolarVoid::SaveFile::Write(Path, Root, Error))
	{
		UE_LOG(LogSolarVoidBuild, Error, TEXT("SVBuild: save failed: %s"), *Error);
	}
}

void USVBuildSubsystem::Load()
{
	PendingRestore.Reset();
	const FString Path = SavePath();
	if (Path.IsEmpty())
	{
		return;
	}
	TSharedPtr<FJsonObject> Json;
	FString Error;
	FString Aside;
	const SolarVoid::SaveFile::EReadResult Result = SolarVoid::SaveFile::Read(Path, Json, Error, &Aside);
	if (Result == SolarVoid::SaveFile::EReadResult::Missing)
	{
		return;
	}
	if (Result == SolarVoid::SaveFile::EReadResult::Bad || !Json.IsValid())
	{
		UE_LOG(LogSolarVoidBuild, Error, TEXT("SVBuild: save unreadable (%s); moved to %s; starting with no structures"), *Error, *Aside);
		return;
	}
	if (SolarVoid::SaveFile::VersionOf(*Json) != SaveVersion)
	{
		UE_LOG(LogSolarVoidBuild, Error, TEXT("SVBuild: save version %d unknown; moved to %s"), SolarVoid::SaveFile::VersionOf(*Json), *SolarVoid::SaveFile::MoveAside(Path));
		return;
	}
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (Json->TryGetArrayField(TEXT("zones"), List))
	{
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			if (O.IsValid())
			{
				FZoneCoord C;
				C.X = int32(O->GetNumberField(TEXT("x")));
				C.Y = int32(O->GetNumberField(TEXT("y")));
				PendingRestore.Add(C, O);
			}
		}
	}
}

TArray<FString> USVBuildSubsystem::SnapshotLines() const
{
	TArray<FString> Lines;
	TArray<FZoneCoord> Coords;
	ZoneBuilds.GetKeys(Coords);
	Coords.Sort([](const FZoneCoord& L, const FZoneCoord& R) { return L.Y != R.Y ? L.Y < R.Y : L.X < R.X; });
	for (const FZoneCoord& C : Coords)
	{
		const FZoneBuild& Z = ZoneBuilds[C];
		if (Z.Pieces.IsEmpty() && Z.Broken.IsEmpty() && Z.Plots.IsEmpty())
		{
			continue;
		}
		TArray<int32> Ids;
		Z.Pieces.GetKeys(Ids);
		Ids.Sort();
		TArray<FString> Pieces;
		for (const int32 Id : Ids)
		{
			const FSVPlacedPiece& P = Z.Pieces[Id];
			const FVector L = P.Transform.GetLocation();
			Pieces.Add(FString::Printf(TEXT("%s#%d@%.0f,%.0f,%.0f/%.0f:%s"), *P.Piece.ToString(), Id, L.X, L.Y, L.Z, P.Transform.Rotator().Yaw, *P.Builder));
		}
		TArray<int32> PlotIds;
		Z.Plots.GetKeys(PlotIds);
		PlotIds.Sort();
		TArray<FString> Plots;
		for (const int32 I : PlotIds)
		{
			Plots.Add(FString::Printf(TEXT("%d:%s"), I, *Z.Plots[I].Owner));
		}
		TArray<int32> Broken = Z.Broken;
		Broken.Sort();
		Lines.Add(FString::Printf(TEXT("build %d,%d gen=%d broken=%d/%08x pieces=[%s] plots=[%s]"), C.X, C.Y, Z.Generation, Broken.Num(),
			Broken.IsEmpty() ? 0u : FCrc::MemCrc32(Broken.GetData(), Broken.Num() * sizeof(int32)), *FString::Join(Pieces, TEXT(";")), *FString::Join(Plots, TEXT(";"))));
	}
	return Lines;
}

TArray<FString> USVBuildSubsystem::DebugLines() const
{
	TArray<FString> Lines;
	for (const TPair<FZoneCoord, FZoneBuild>& Z : ZoneBuilds)
	{
		if (Z.Value.Pieces.IsEmpty() && Z.Value.Broken.IsEmpty() && Z.Value.Plots.IsEmpty())
		{
			continue;
		}
		Lines.Add(FString::Printf(TEXT("%s gen %d%s: %d piece(s), %d broken cell(s), %d queued, %d plot(s)"), *Z.Key.ToString(), Z.Value.Generation,
			Z.Value.bAnchor ? TEXT(" Anchor") : TEXT(""), Z.Value.Pieces.Num(), Z.Value.Broken.Num(), Z.Value.Queue.Num(), Z.Value.Plots.Num()));
	}
	return Lines;
}
