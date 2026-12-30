#include "SVStructure.h"

namespace
{
	constexpr double BucketCm = 400.0;

	double Overlap(double AMin, double AMax, double BMin, double BMax)
	{
		return FMath::Min(AMax, BMax) - FMath::Max(AMin, BMin);
	}
}

void FSVStructure::BucketKeys(const FBox& Box, TArray<FIntVector>& Out) const
{
	const FBox B = Box.ExpandBy(ToleranceCm);
	const FIntVector Lo(FMath::FloorToInt(B.Min.X / BucketCm), FMath::FloorToInt(B.Min.Y / BucketCm), FMath::FloorToInt(B.Min.Z / BucketCm));
	const FIntVector Hi(FMath::FloorToInt(B.Max.X / BucketCm), FMath::FloorToInt(B.Max.Y / BucketCm), FMath::FloorToInt(B.Max.Z / BucketCm));
	for (int32 X = Lo.X; X <= Hi.X; ++X)
	{
		for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
		{
			for (int32 Z = Lo.Z; Z <= Hi.Z; ++Z)
			{
				Out.Add(FIntVector(X, Y, Z));
			}
		}
	}
}

bool FSVStructure::Touch(const FBox& A, const FBox& B, ELink& OutKind) const
{
	const double T = ToleranceCm;
	const double OX = Overlap(A.Min.X, A.Max.X, B.Min.X, B.Max.X);
	const double OY = Overlap(A.Min.Y, A.Max.Y, B.Min.Y, B.Max.Y);
	const double OZ = Overlap(A.Min.Z, A.Max.Z, B.Min.Z, B.Max.Z);
	// Stacked: one's bottom meets the other's top, with a real footprint overlap.
	if (OX > T && OY > T && FMath::Abs(OZ) <= T)
	{
		OutKind = B.Min.Z >= A.Min.Z ? ELink::Carries : ELink::RestsOn; // from A's point of view
		return true;
	}
	// Side by side (or slightly inside each other, as walls meeting at a corner): real height overlap and touching footprints.
	if (OZ > T && OX >= -T && OY >= -T)
	{
		OutKind = ELink::Sideways;
		return true;
	}
	return false;
}

void FSVStructure::Add(int32 Id, const FSVStructPiece& Piece)
{
	if (Pieces.Contains(Id))
	{
		Remove(Id);
	}
	FEntry& Entry = Pieces.Add(Id);
	Entry.Piece = Piece;
	Entry.Piece.Health = FMath::Clamp(Piece.Health, 0.0, Piece.MaxHealth);
	TArray<FIntVector> Keys;
	BucketKeys(Piece.BoundsCm, Keys);
	TSet<int32> Seen;
	for (const FIntVector& Key : Keys)
	{
		TArray<int32>& Bucket = Buckets.FindOrAdd(Key);
		for (const int32 Other : Bucket)
		{
			if (Seen.Contains(Other))
			{
				continue;
			}
			Seen.Add(Other);
			FEntry& O = Pieces[Other];
			ELink Kind;
			if (Touch(Piece.BoundsCm, O.Piece.BoundsCm, Kind))
			{
				Pieces[Id].Links.Add({ Other, Kind });
				const ELink Back = Kind == ELink::Carries ? ELink::RestsOn : Kind == ELink::RestsOn ? ELink::Carries : ELink::Sideways;
				O.Links.Add({ Id, Back });
			}
		}
		Bucket.Add(Id);
	}
}

void FSVStructure::Remove(int32 Id)
{
	const FEntry* Entry = Pieces.Find(Id);
	if (!Entry)
	{
		return;
	}
	for (const FLink& Link : Entry->Links)
	{
		if (FEntry* Other = Pieces.Find(Link.Other))
		{
			Other->Links.RemoveAll([Id](const FLink& L) { return L.Other == Id; });
		}
	}
	TArray<FIntVector> Keys;
	BucketKeys(Entry->Piece.BoundsCm, Keys);
	for (const FIntVector& Key : Keys)
	{
		if (TArray<int32>* Bucket = Buckets.Find(Key))
		{
			Bucket->Remove(Id);
			if (Bucket->IsEmpty())
			{
				Buckets.Remove(Key);
			}
		}
	}
	Pieces.Remove(Id);
}

TArray<int32> FSVStructure::Ids() const
{
	TArray<int32> Out;
	Pieces.GetKeys(Out);
	Out.Sort();
	return Out;
}

void FSVStructure::SetHealth(int32 Id, double Health)
{
	if (FEntry* E = Pieces.Find(Id))
	{
		E->Piece.Health = FMath::Clamp(Health, 0.0, E->Piece.MaxHealth);
	}
}

TArray<int32> FSVStructure::Neighbours(int32 Id) const
{
	TArray<int32> Out;
	if (const FEntry* E = Pieces.Find(Id))
	{
		for (const FLink& L : E->Links)
		{
			Out.AddUnique(L.Other);
		}
	}
	Out.Sort();
	return Out;
}

TArray<int32> FSVStructure::FEvaluation::Failing() const
{
	TArray<int32> Out = Unsupported;
	for (const int32 Id : Crushed)
	{
		Out.AddUnique(Id);
	}
	Out.Sort();
	return Out;
}

FSVStructure::FEvaluation FSVStructure::Evaluate() const
{
	FEvaluation Result;

	// 1. Span from the ground (0/1 steps, so Dijkstra in increasing span is exact).
	using FItem = TPair<int32, int32>; // span, id
	auto Less = [](const FItem& A, const FItem& B) { return A.Key < B.Key || (A.Key == B.Key && A.Value < B.Value); };
	TArray<FItem> Heap;
	TMap<int32, int32>& Span = Result.SpanOf;
	for (const TPair<int32, FEntry>& P : Pieces)
	{
		if (P.Value.Piece.bGrounded)
		{
			Span.Add(P.Key, 0);
			Heap.HeapPush(FItem(0, P.Key), Less);
		}
	}
	while (!Heap.IsEmpty())
	{
		FItem Top;
		Heap.HeapPop(Top, Less, EAllowShrinking::No);
		if (Span.FindChecked(Top.Value) != Top.Key)
		{
			continue;
		}
		for (const FLink& L : Pieces[Top.Value].Links)
		{
			const FEntry& Other = Pieces[L.Other];
			// Other resting on this piece is free; sideways or hanging below costs a step within Other's span.
			const bool bFree = L.Kind == ELink::Carries;
			const int32 Candidate = bFree ? Top.Key : Top.Key + 1;
			if (!bFree && Candidate > Other.Piece.Span)
			{
				continue;
			}
			const int32* Existing = Span.Find(L.Other);
			if (!Existing || Candidate < *Existing)
			{
				Span.Add(L.Other, Candidate);
				Heap.HeapPush(FItem(Candidate, L.Other), Less);
			}
		}
	}
	for (const TPair<int32, FEntry>& P : Pieces)
	{
		if (!Span.Contains(P.Key))
		{
			Result.Unsupported.Add(P.Key);
		}
	}
	Result.Unsupported.Sort();

	// 2. Who holds each standing piece: what it rests on, else the neighbours one step nearer to vertical support.
	TMap<int32, TArray<int32>> Supporters;
	TMap<int32, int32> Dependents;
	for (const TPair<int32, int32>& S : Span)
	{
		const FEntry& E = Pieces[S.Key];
		if (E.Piece.bGrounded)
		{
			continue; // the ground holds it
		}
		TArray<int32> Under;
		for (const FLink& L : E.Links)
		{
			if (L.Kind == ELink::RestsOn && Span.Contains(L.Other))
			{
				Under.AddUnique(L.Other);
			}
		}
		if (Under.IsEmpty())
		{
			for (const FLink& L : E.Links)
			{
				const int32* OS = Span.Find(L.Other);
				if (L.Kind != ELink::RestsOn && OS && *OS + 1 == S.Value)
				{
					Under.AddUnique(L.Other);
				}
			}
		}
		for (const int32 U : Under)
		{
			Dependents.FindOrAdd(U) += 1;
		}
		Supporters.Add(S.Key, MoveTemp(Under));
	}

	// 3. Pass loads down, from pieces nothing rests on (Kahn's order on the support DAG).
	TArray<int32> Ready;
	for (const TPair<int32, int32>& S : Span)
	{
		Result.Load.Add(S.Key, 0.0);
		if (!Dependents.Contains(S.Key))
		{
			Ready.Add(S.Key);
		}
	}
	Ready.Sort();
	for (int32 Head = 0; Head < Ready.Num(); ++Head)
	{
		const int32 Id = Ready[Head];
		const TArray<int32>* Under = Supporters.Find(Id);
		if (!Under || Under->IsEmpty())
		{
			continue;
		}
		const double Pass = (Pieces[Id].Piece.Weight + Result.Load[Id]) / Under->Num();
		for (const int32 U : *Under)
		{
			Result.Load[U] += Pass;
			if (--Dependents[U] == 0)
			{
				Ready.Add(U);
			}
		}
	}

	// 4. Crushed: more load than the damaged piece can carry.
	for (const TPair<int32, double>& L : Result.Load)
	{
		const FSVStructPiece& P = Pieces[L.Key].Piece;
		const double Capacity = P.Capacity * (P.MaxHealth > 0.0 ? P.Health / P.MaxHealth : 0.0);
		if (L.Value > Capacity + KINDA_SMALL_NUMBER || P.Health <= 0.0)
		{
			Result.Crushed.Add(L.Key);
		}
	}
	Result.Crushed.Sort();
	return Result;
}
