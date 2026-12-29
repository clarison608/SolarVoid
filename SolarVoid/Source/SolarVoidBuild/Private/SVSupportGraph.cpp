#include "SVSupportGraph.h"

FSVSupportGraph::FPieceId FSVSupportGraph::AddPiece(bool bGrounded)
{
	const FPieceId Id = NextId++;
	Pieces.Add(Id).bGrounded = bGrounded;
	return Id;
}

void FSVSupportGraph::Connect(FPieceId A, FPieceId B)
{
	FPiece* PA = Pieces.Find(A);
	FPiece* PB = Pieces.Find(B);
	if (PA && PB && A != B)
	{
		PA->Links.Add(B);
		PB->Links.Add(A);
	}
}

void FSVSupportGraph::RemovePiece(FPieceId Id)
{
	if (const FPiece* Piece = Pieces.Find(Id))
	{
		for (const FPieceId Other : Piece->Links)
		{
			if (FPiece* OtherPiece = Pieces.Find(Other))
			{
				OtherPiece->Links.Remove(Id);
			}
		}
		Pieces.Remove(Id);
	}
}

TArray<FSVSupportGraph::FPieceId> FSVSupportGraph::FindUnsupported() const
{
	// Flood out from every grounded piece; whatever is not reached has no support.
	TSet<FPieceId> Supported;
	TArray<FPieceId> Frontier;
	for (const TPair<FPieceId, FPiece>& Pair : Pieces)
	{
		if (Pair.Value.bGrounded)
		{
			Supported.Add(Pair.Key);
			Frontier.Add(Pair.Key);
		}
	}
	while (!Frontier.IsEmpty())
	{
		const FPieceId Current = Frontier.Pop(EAllowShrinking::No);
		for (const FPieceId Next : Pieces[Current].Links)
		{
			if (!Supported.Contains(Next))
			{
				Supported.Add(Next);
				Frontier.Add(Next);
			}
		}
	}

	TArray<FPieceId> Unsupported;
	for (const TPair<FPieceId, FPiece>& Pair : Pieces)
	{
		if (!Supported.Contains(Pair.Key))
		{
			Unsupported.Add(Pair.Key);
		}
	}
	Unsupported.Sort();
	return Unsupported;
}
