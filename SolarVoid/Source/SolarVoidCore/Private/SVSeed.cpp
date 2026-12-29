#include "SVSeed.h"

namespace SolarVoid::Seed
{
	uint64 Mix(uint64 Value)
	{
		Value += 0x9E3779B97F4A7C15ull;
		Value = (Value ^ (Value >> 30)) * 0xBF58476D1CE4E5B9ull;
		Value = (Value ^ (Value >> 27)) * 0x94D049BB133111EBull;
		return Value ^ (Value >> 31);
	}

	uint64 Combine(uint64 Hash, uint64 Value)
	{
		return Mix(Hash ^ Mix(Value));
	}

	static uint64 ToU64(int32 Value)
	{
		// Sign-extend through int64 so negative coordinates hash consistently.
		return static_cast<uint64>(static_cast<int64>(Value));
	}

	uint64 ZoneSeed(uint64 WorldSeed, const FZoneCoord& Coord, int32 Generation)
	{
		uint64 Hash = Mix(WorldSeed);
		Hash = Combine(Hash, ToU64(Coord.X));
		Hash = Combine(Hash, ToU64(Coord.Y));
		Hash = Combine(Hash, ToU64(Generation));
		return Hash;
	}

	uint64 StreamSeed(uint64 InZoneSeed, EStream Stream)
	{
		return Combine(InZoneSeed, 0x5354524541ull + static_cast<uint64>(Stream)); // "STREA" + index
	}

	uint64 BorderSeed(uint64 WorldSeed, const FZoneCoord& A, const FZoneCoord& B)
	{
		// Sort the pair so (A, B) and (B, A) give the same seed.
		const bool bASmaller = (A.X < B.X) || (A.X == B.X && A.Y <= B.Y);
		const FZoneCoord& First = bASmaller ? A : B;
		const FZoneCoord& Second = bASmaller ? B : A;

		uint64 Hash = Combine(Mix(WorldSeed), 0x424F52444552ull); // "BORDER"
		Hash = Combine(Hash, ToU64(First.X));
		Hash = Combine(Hash, ToU64(First.Y));
		Hash = Combine(Hash, ToU64(Second.X));
		Hash = Combine(Hash, ToU64(Second.Y));
		return Hash;
	}
}

uint64 FSVRandom::NextU64()
{
	State += 0x9E3779B97F4A7C15ull;
	uint64 Z = State;
	Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
	Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
	return Z ^ (Z >> 31);
}

double FSVRandom::NextUnit()
{
	// 53 random bits -> [0, 1)
	return static_cast<double>(NextU64() >> 11) * (1.0 / 9007199254740992.0);
}

int32 FSVRandom::RangeInt(int32 Min, int32 Max)
{
	if (Max <= Min)
	{
		return Min;
	}
	const uint64 Span = static_cast<uint64>(static_cast<int64>(Max) - static_cast<int64>(Min) + 1);
	return static_cast<int32>(static_cast<int64>(Min) + static_cast<int64>(NextU64() % Span));
}
