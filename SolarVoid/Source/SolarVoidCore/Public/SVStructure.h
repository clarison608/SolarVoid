#pragma once

#include "CoreMinimal.h"

/**
 * One group of touching structure pieces: a generated building or the pieces players built in one zone (GAME_SPEC 9.1, 9.2).
 * Pure rules, no actors. Pieces are axis-aligned boxes in centimetres; touching boxes link themselves:
 * - a piece whose bottom meets another's top (overlapping from above) RESTS ON it;
 * - pieces whose sides meet (overlapping in height) hold each other SIDEWAYS.
 *
 * Support: a grounded piece stands. Resting on a standing piece is free; each sideways or hanging step adds 1 to a piece's
 * span, and a piece may not be further out than its own material's span. Pieces with no such path fall.
 *
 * Load: every standing piece passes its weight plus what it carries to what holds it: the pieces it rests on, or, if none,
 * the sideways neighbours that are one step nearer to vertical support. A piece whose load is above
 * capacity x health / max health is crushed. A damaged base therefore gives way under the floors above it, and losing a
 * column moves its load onto the neighbours: progressive collapse.
 */
struct SOLARVOIDCORE_API FSVStructPiece
{
	FBox BoundsCm = FBox(ForceInit);
	double MaxHealth = 1.0;
	double Health = 1.0;
	double Weight = 0.0;
	double Capacity = 0.0;
	int32 Span = 0;
	bool bGrounded = false;
};

class SOLARVOIDCORE_API FSVStructure
{
public:
	explicit FSVStructure(double InToleranceCm = 5.0) : ToleranceCm(InToleranceCm) {}

	/** Adds a piece under a caller-chosen id (unique in this structure) and links it to the pieces it touches. */
	void Add(int32 Id, const FSVStructPiece& Piece);
	void Remove(int32 Id);
	bool Contains(int32 Id) const { return Pieces.Contains(Id); }
	int32 Num() const { return Pieces.Num(); }
	const FSVStructPiece* Find(int32 Id) const { const FEntry* E = Pieces.Find(Id); return E ? &E->Piece : nullptr; }
	TArray<int32> Ids() const;

	/** Sets health (clamped to 0..max). */
	void SetHealth(int32 Id, double Health);

	struct SOLARVOIDCORE_API FEvaluation
	{
		/** No path to the ground within span. */
		TArray<int32> Unsupported;
		/** Carry more than their damaged capacity. */
		TArray<int32> Crushed;
		/** Load each standing piece carries (not counting its own weight). */
		TMap<int32, double> Load;
		/** Span of each standing piece. */
		TMap<int32, int32> SpanOf;

		/** Unsupported and crushed together, sorted, no duplicates. */
		TArray<int32> Failing() const;
	};
	FEvaluation Evaluate() const;

	/** Pieces linked to Id (rests-on, carries and sideways), for tests. */
	TArray<int32> Neighbours(int32 Id) const;

private:
	enum class ELink : uint8
	{
		/** The other piece rests on this one. */
		Carries,
		/** This piece rests on the other. */
		RestsOn,
		Sideways,
	};

	struct FLink
	{
		int32 Other = 0;
		ELink Kind = ELink::Sideways;
	};

	struct FEntry
	{
		FSVStructPiece Piece;
		TArray<FLink> Links;
	};

	/** How Other touches Piece, if at all. */
	bool Touch(const FBox& A, const FBox& B, ELink& OutKind) const;
	void BucketKeys(const FBox& Box, TArray<FIntVector>& Out) const;

	double ToleranceCm = 5.0;
	TMap<int32, FEntry> Pieces;
	/** Spatial hash of piece ids by 4 m buckets, for linking. */
	TMap<FIntVector, TArray<int32>> Buckets;
};
