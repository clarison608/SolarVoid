#include "SVBlockHash.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "SVStructureActor.h"
#include "SVZoneActor.h"

namespace
{
	/** A zone must stay unchanged this long before its hash is logged (collapse waves and replication settle). */
	constexpr double StableSeconds = 3.0;
	constexpr double CheckEvery = 0.5;

	ASVZoneActor* ZoneActorOf(UWorld& World, const FZoneCoord& Coord)
	{
		for (TActorIterator<ASVZoneActor> It(&World); It; ++It)
		{
			if (It->GetPublicState().Coord == Coord)
			{
				return *It;
			}
		}
		return nullptr;
	}
}

FSVZoneBlocking SolarVoid::BlockHash::Measure(UWorld& World, const FZoneCoord& Coord, bool bWithHash)
{
	FSVZoneBlocking Out;
	ASVZoneActor* Zone = ZoneActorOf(World, Coord);
	if (!Zone || !Zone->HasWorld())
	{
		return Out;
	}
	Out.bReady = true;
	const FSVBrokenCells& Broken = Zone->GetBrokenCells();
	Out.Broken = Broken.Generation == Zone->GetPublicState().Generation ? Broken.Cells.Num() : 0;
	Out.Debris = Zone->NumDebris();
	const ASVStructureActor* Structure = nullptr;
	for (TActorIterator<ASVStructureActor> It(&World); It; ++It)
	{
		if (IsValid(*It) && It->GetCoord() == Coord)
		{
			Structure = *It;
			break;
		}
	}
	Out.Pieces = Structure ? Structure->GetPieces().Num() : 0;
	if (bWithHash)
	{
		int32 ZoneShapes = 0;
		int32 PieceShapes = 0;
		const uint64 A = Zone->BlockingHash(&ZoneShapes);
		const uint64 B = Structure ? Structure->BlockingHash(&PieceShapes) : 0;
		Out.Shapes = ZoneShapes + PieceShapes;
		Out.Hash = HashCombineFast(uint32(A), uint32(A >> 32)) | (uint64(HashCombineFast(uint32(B), uint32(B >> 32))) << 32);
	}
	return Out;
}

void FSVBlockHashWatcher::Tick(UWorld& World, float DeltaSeconds, const TCHAR* Label)
{
	if (bChanging)
	{
		LongestChangingMs = FMath::Max(LongestChangingMs, DeltaSeconds * 1000.0);
	}
	Accum += DeltaSeconds;
	if (Accum < CheckEvery)
	{
		return;
	}
	const double Step = Accum;
	Accum = 0.0;
	// Zones worth watching: any with built pieces or broken cells.
	TSet<FZoneCoord> Interesting;
	for (TActorIterator<ASVStructureActor> It(&World); It; ++It)
	{
		if (IsValid(*It) && It->GetPieces().Num() > 0)
		{
			Interesting.Add(It->GetCoord());
		}
	}
	for (TActorIterator<ASVZoneActor> It(&World); It; ++It)
	{
		if (It->GetBrokenCells().Cells.Num() > 0 || It->NumDebris() > 0)
		{
			Interesting.Add(It->GetPublicState().Coord);
		}
		MaxDebris = FMath::Max(MaxDebris, It->NumDebris());
	}
	for (const TPair<FZoneCoord, FZoneWatch>& Z : Zones)
	{
		Interesting.Add(Z.Key);
	}
	bChanging = false;
	for (const FZoneCoord& Coord : Interesting)
	{
		const FSVZoneBlocking Now = SolarVoid::BlockHash::Measure(World, Coord, false);
		FZoneWatch& W = Zones.FindOrAdd(Coord);
		if (!Now.bReady || Now.Pieces != W.Pieces || Now.Broken != W.Broken || Now.Debris > 0)
		{
			W.Pieces = Now.Pieces;
			W.Broken = Now.Broken;
			W.StableFor = 0.0;
			bChanging = true;
			continue;
		}
		W.StableFor += Step;
		bChanging |= W.StableFor < StableSeconds;
		if (W.StableFor >= StableSeconds && (W.LoggedPieces != W.Pieces || W.LoggedBroken != W.Broken))
		{
			const FSVZoneBlocking Full = SolarVoid::BlockHash::Measure(World, Coord, true);
			W.LoggedPieces = W.Pieces;
			W.LoggedBroken = W.Broken;
			UE_LOG(LogSolarVoidBuild, Display, TEXT("SVBlockHash: %s zone %d,%d pieces=%d broken=%d shapes=%d hash=%016llx"), Label, Coord.X, Coord.Y,
				Full.Pieces, Full.Broken, Full.Shapes, Full.Hash);
		}
	}
	if (!bChanging && LongestChangingMs > LoggedLongestMs)
	{
		LoggedLongestMs = LongestChangingMs;
		UE_LOG(LogSolarVoidBuild, Display, TEXT("SVBuildFrame: %s longest frame while structures changed %.1f ms"), Label, LongestChangingMs);
	}
	if (MaxDebris != LoggedMaxDebris && MaxDebris > 0)
	{
		LoggedMaxDebris = MaxDebris;
		UE_LOG(LogSolarVoidBuild, Display, TEXT("SVDebrisMax: %s %d chunk(s) at once"), Label, MaxDebris);
	}
}
