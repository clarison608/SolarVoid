#include "SVSupportGraph.h"

FSVSupportGraph::FPieceId FSVSupportGraph::AddPiece(bool bGrounded)
{
	const FPieceId Id = NextId++;
	Pieces.Add(Id).bGrounded = bGrounded;
	return Id;
}

void FSVSupportGraph::Connect(FPieceId A, FPieceId B, ELink Link)
{
	FPiece* PA = Pieces.Find(A);
	FPiece* PB = Pieces.Find(B);
	if (!PA || !PB || A == B)
	{
		return;
	}
	const bool bVertical = Link == ELink::Vertical;
	PA->Links.Add({ B, bVertical, bVertical });
	PB->Links.Add({ A, false, bVertical });
}

void FSVSupportGraph::RemovePiece(FPieceId Id)
{
	if (const FPiece* Piece = Pieces.Find(Id))
	{
		for (const FLinkTo& Link : Piece->Links)
		{
			if (FPiece* Other = Pieces.Find(Link.Other))
			{
				Other->Links.RemoveAll([Id](const FLinkTo& L) { return L.Other == Id; });
			}
		}
		Pieces.Remove(Id);
	}
}

void FSVSupportGraph::SetGrounded(FPieceId Id, bool bGrounded)
{
	if (FPiece* Piece = Pieces.Find(Id))
	{
		Piece->bGrounded = bGrounded;
	}
}

TArray<FSVSupportGraph::FPieceId> FSVSupportGraph::FindUnsupported(int32 MaxHorizontalSpan) const
{
	// Best (smallest) span per piece: 0 when grounded; resting on a piece inherits its span; each horizontal or
	// hanging step adds 1. Costs are 0 or 1, so processing in increasing span order (Dijkstra) is exact.
	using FEntry = TPair<int32, FPieceId>;
	auto Less = [](const FEntry& A, const FEntry& B) { return A.Key < B.Key; };

	TMap<FPieceId, int32> Span;
	TArray<FEntry> Heap;
	for (const TPair<FPieceId, FPiece>& Pair : Pieces)
	{
		if (Pair.Value.bGrounded)
		{
			Span.Add(Pair.Key, 0);
			Heap.HeapPush(FEntry(0, Pair.Key), Less);
		}
	}
	while (!Heap.IsEmpty())
	{
		FEntry Top;
		Heap.HeapPop(Top, Less, EAllowShrinking::No);
		const int32* Current = Span.Find(Top.Value);
		if (!Current || *Current != Top.Key)
		{
			continue; // stale entry
		}
		for (const FLinkTo& Link : Pieces[Top.Value].Links)
		{
			const bool bRestsOnTop = Link.bVertical && Link.bOtherIsAbove;
			if (!bRestsOnTop && Top.Key >= MaxHorizontalSpan)
			{
				continue;
			}
			const int32 Candidate = bRestsOnTop ? Top.Key : Top.Key + 1;
			const int32* Existing = Span.Find(Link.Other);
			if (!Existing || Candidate < *Existing)
			{
				Span.Add(Link.Other, Candidate);
				Heap.HeapPush(FEntry(Candidate, Link.Other), Less);
			}
		}
	}

	TArray<FPieceId> Unsupported;
	for (const TPair<FPieceId, FPiece>& Pair : Pieces)
	{
		if (!Span.Contains(Pair.Key))
		{
			Unsupported.Add(Pair.Key);
		}
	}
	Unsupported.Sort();
	return Unsupported;
}
