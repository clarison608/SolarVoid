#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"

/**
 * Deterministic seeding (GAME_SPEC 4.1).
 * Uses its own fixed hash (SplitMix64) rather than GetTypeHash, which is free to change between engine versions.
 * Never use FMath::Rand or time-based randomness in generation.
 */
namespace SolarVoid::Seed
{
	/** One independent stream per generation subsystem, so changing one does not reshuffle the others. */
	enum class EStream : uint8
	{
		Terrain,
		Roads,
		Buildings,
		Props,
		Loot,
		Spawns,
	};

	/** SplitMix64 finaliser: a fixed, well-mixed 64-bit hash. */
	SOLARVOIDCORE_API uint64 Mix(uint64 Value);

	/** Combines a running hash with one more value. */
	SOLARVOIDCORE_API uint64 Combine(uint64 Hash, uint64 Value);

	/** ZoneSeed = Hash(WorldSeed, X, Y, Generation). */
	SOLARVOIDCORE_API uint64 ZoneSeed(uint64 WorldSeed, const FZoneCoord& Coord, int32 Generation);

	/** Seed of one subsystem stream within a zone generation. */
	SOLARVOIDCORE_API uint64 StreamSeed(uint64 ZoneSeed, EStream Stream);

	/** Seed of the border shared by two neighbouring zones. Independent of order and of either zone's generation (GAME_SPEC 4.4). */
	SOLARVOIDCORE_API uint64 BorderSeed(uint64 WorldSeed, const FZoneCoord& A, const FZoneCoord& B);
}

/** Small deterministic random stream (SplitMix64 sequence). Same seed, same sequence, on every platform. */
class SOLARVOIDCORE_API FSVRandom
{
public:
	explicit FSVRandom(uint64 InSeed) : State(InSeed) {}

	uint64 NextU64();

	/** Uniform in [0, 1). */
	double NextUnit();

	/** Uniform integer in [Min, Max] inclusive. Returns Min if Max < Min. */
	int32 RangeInt(int32 Min, int32 Max);

private:
	uint64 State;
};
