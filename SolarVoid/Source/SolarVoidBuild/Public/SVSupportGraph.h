#pragma once

#include "CoreMinimal.h"

/**
 * Structural support graph (GAME_SPEC 9.1, 9.2). Pieces with no path to the ground collapse.
 * Pure logic: the server owns it; clients only see which pieces broke.
 */
class SOLARVOIDBUILD_API FSVSupportGraph
{
public:
	using FPieceId = int32;

	/** Adds a piece. Grounded pieces (foundations, terrain-anchored cells) support everything connected to them. */
	FPieceId AddPiece(bool bGrounded);

	/** Connects two pieces so they support each other. */
	void Connect(FPieceId A, FPieceId B);

	/** Removes a piece and its connections (destroyed). */
	void RemovePiece(FPieceId Id);

	bool Contains(FPieceId Id) const { return Pieces.Contains(Id); }
	int32 Num() const { return Pieces.Num(); }

	/** Pieces that have no path to any grounded piece, sorted by id. These must collapse. */
	TArray<FPieceId> FindUnsupported() const;

private:
	struct FPiece
	{
		bool bGrounded = false;
		TSet<FPieceId> Links;
	};

	TMap<FPieceId, FPiece> Pieces;
	FPieceId NextId = 1;
};
