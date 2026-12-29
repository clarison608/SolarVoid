#pragma once

#include "CoreMinimal.h"

/**
 * Structural support graph (GAME_SPEC 9.1, 9.2). Pieces with no path to the ground collapse.
 * Pure logic in Core so both border collapses (World) and building/destruction (Build) use it.
 *
 * Vertical links carry load straight down. Horizontal links can only hold a piece out a limited
 * number of steps from the nearest vertically supported piece (cantilever span).
 */
class SOLARVOIDCORE_API FSVSupportGraph
{
public:
	using FPieceId = int32;

	enum class ELink : uint8
	{
		/** Connect(Lower, Upper, Vertical): Upper rests on Lower. */
		Vertical,
		/** Side by side; each step away from vertical support counts against the span. */
		Horizontal,
	};

	/** Adds a piece. Grounded pieces (foundations, terrain-anchored cells) support everything connected to them. */
	FPieceId AddPiece(bool bGrounded);

	/** Connects two pieces. For Vertical, A is the lower piece and B rests on it. */
	void Connect(FPieceId A, FPieceId B, ELink Link = ELink::Vertical);

	/** Removes a piece and its connections (destroyed). */
	void RemovePiece(FPieceId Id);

	/** Changes whether a piece touches the ground (for example when its foundation is cut). */
	void SetGrounded(FPieceId Id, bool bGrounded);

	bool Contains(FPieceId Id) const { return Pieces.Contains(Id); }
	int32 Num() const { return Pieces.Num(); }

	/**
	 * Pieces that must collapse, sorted by id. Every piece's load path to the ground may include at most
	 * MaxHorizontalSpan horizontal or hanging steps (resting on top of a piece is free).
	 * With no limit this is plain connectivity.
	 */
	TArray<FPieceId> FindUnsupported(int32 MaxHorizontalSpan = MAX_int32) const;

private:
	struct FLinkTo
	{
		FPieceId Other = 0;
		/** True if Other rests on this piece (moving along the link goes up). */
		bool bOtherIsAbove = false;
		bool bVertical = false;
	};

	struct FPiece
	{
		bool bGrounded = false;
		TArray<FLinkTo> Links;
	};

	TMap<FPieceId, FPiece> Pieces;
	FPieceId NextId = 1;
};
