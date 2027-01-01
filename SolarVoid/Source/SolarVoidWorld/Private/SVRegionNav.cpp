#include "SVRegionNav.h"
#include "SVGameData.h"
#include "SVSeed.h"

namespace
{
	constexpr double CmPerM = 100.0;
	// Directions 0..7: E, NE, N, NW, W, SW, S, SE.
	const int32 DX[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
	const int32 DY[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
	constexpr uint8 PassBit = 0x80;
}

void FSVRegionNav::Init(const FSVGameData& Data, const FZoneCoord& MinCoord, int32 Width, int32 Height)
{
	Grid = FSVZoneGrid::FromSettings(Data.Server);
	MinZone = MinCoord;
	ZonesW = FMath::Max(1, Width);
	ZonesH = FMath::Max(1, Height);
	CellM = Data.Zones.Generation.CellSizeM > 0.0 ? Data.Zones.Generation.CellSizeM : 2.0;
	N = FMath::RoundToInt(Data.Server.ZoneSizeMeters / CellM) + 1;
	K = FMath::Max(1, FMath::RoundToInt(Data.Echoes.Sim.CoarseCellM / CellM));
	if ((N - 1) % K != 0)
	{
		K = 1;
	}
	MaxWaterDepthM = Data.Echoes.Sim.MaxWaterDepthM;
	MaxBorderStepM = Data.Echoes.Sim.MaxStepM;
	MaxSlopeStepM = FMath::Tan(FMath::DegreesToRadians(Data.Zones.Generation.MaxWalkSlopeDeg)) * CellM;
	VertsW = ZonesW * (N - 1) + 1;
	VertsH = ZonesH * (N - 1) + 1;
	CoarseW = (VertsW - 1) / K + 1;
	CoarseH = (VertsH - 1) / K + 1;
	Zones.Reset();
	Zones.SetNum(ZonesW * ZonesH);
	CoarsePassable.Init(0, CoarseW * CoarseH);
	CoarseEdges.Init(0, CoarseW * CoarseH);
	++Version;
}

bool FSVRegionNav::InRegion(const FZoneCoord& Coord) const
{
	return Coord.X >= MinZone.X && Coord.Y >= MinZone.Y && Coord.X < MinZone.X + ZonesW && Coord.Y < MinZone.Y + ZonesH;
}

const FSVRegionNav::FZoneSlot* FSVRegionNav::Slot(int32 ZX, int32 ZY) const
{
	if (ZX < 0 || ZY < 0 || ZX >= ZonesW || ZY >= ZonesH)
	{
		return nullptr;
	}
	return &Zones[ZX + ZY * ZonesW];
}

void FSVRegionNav::SetZone(const FZoneCoord& Coord, TSharedPtr<const FSVZoneLayout> Layout, bool bOpen)
{
	const FIntRect Range = SetZoneDeferred(Coord, Layout, bOpen);
	if (Range.Max.X >= Range.Min.X)
	{
		RebuildCoarseRows(Range, Range.Min.Y, Range.Max.Y);
	}
}

void FSVRegionNav::RebuildCoarseRows(const FIntRect& Range, int32 FromRow, int32 ToRow)
{
	RebuildCoarse(Range.Min.X, FMath::Max(FromRow, Range.Min.Y), Range.Max.X, FMath::Min(ToRow, Range.Max.Y));
	++Version;
}

FIntRect FSVRegionNav::SetZoneDeferred(const FZoneCoord& Coord, TSharedPtr<const FSVZoneLayout> Layout, bool bOpen)
{
	if (!InRegion(Coord))
	{
		return FIntRect(0, 0, -1, -1);
	}
	const int32 ZX = Coord.X - MinZone.X;
	const int32 ZY = Coord.Y - MinZone.Y;
	FZoneSlot& S = Zones[ZX + ZY * ZonesW];
	if (S.Layout != Layout)
	{
		S.Blocked.Reset();
		S.Cleared.Reset();
	}
	S.Layout = Layout;
	S.bOpen = bOpen && Layout.IsValid() && Layout->N == N && Layout->DeadZone != EDeadZone::Black;
	S.Passable.Reset();
	if (S.bOpen)
	{
		const FSVZoneLayout& L = *Layout;
		S.Passable.SetNumZeroed(N * N);
		for (int32 Idx = 0; Idx < N * N; ++Idx)
		{
			const bool bReach = L.Reachable.IsValidIndex(Idx) && L.Reachable[Idx] != 0;
			const double Depth = L.bHasWater ? L.WaterLevelM - L.Heights[Idx] : -1.0;
			S.Passable[Idx] = bReach && Depth <= MaxWaterDepthM ? 1 : 0;
		}
		S.BasePassable = S.Passable;
		S.GroundOk.SetNumZeroed(N * N);
		for (int32 Idx = 0; Idx < N * N; ++Idx)
		{
			const double Depth = L.bHasWater ? L.WaterLevelM - L.Heights[Idx] : -1.0;
			S.GroundOk[Idx] = Depth <= MaxWaterDepthM ? 1 : 0;
		}
		ApplyObstacles(S);
	}
	// Coarse nodes of this zone and one ring around it (its borders are shared).
	const int32 PerZone = (N - 1) / K;
	++Version;
	return FIntRect(ZX * PerZone - 1, ZY * PerZone - 1, (ZX + 1) * PerZone + 1, (ZY + 1) * PerZone + 1);
}

void FSVRegionNav::ApplyObstacles(FZoneSlot& S) const
{
	if (!S.bOpen || S.BasePassable.Num() != N * N)
	{
		return;
	}
	S.Passable = S.BasePassable;
	auto ForVertices = [this](const FBox2D& Box, TFunctionRef<void(int32)> Fn)
	{
		const int32 I0 = FMath::Clamp(FMath::CeilToInt(Box.Min.X / CellM), 0, N - 1);
		const int32 I1 = FMath::Clamp(FMath::FloorToInt(Box.Max.X / CellM), 0, N - 1);
		const int32 J0 = FMath::Clamp(FMath::CeilToInt(Box.Min.Y / CellM), 0, N - 1);
		const int32 J1 = FMath::Clamp(FMath::FloorToInt(Box.Max.Y / CellM), 0, N - 1);
		for (int32 J = J0; J <= J1; ++J)
		{
			for (int32 I = I0; I <= I1; ++I)
			{
				Fn(I + J * N);
			}
		}
	};
	for (const FBox2D& Box : S.Cleared)
	{
		ForVertices(Box, [&S](int32 Idx) { S.Passable[Idx] = S.GroundOk[Idx]; });
	}
	for (const FBox2D& Box : S.Blocked)
	{
		ForVertices(Box, [&S](int32 Idx) { S.Passable[Idx] = 0; });
	}
}

void FSVRegionNav::SetZoneObstacles(const FZoneCoord& Coord, const TArray<FBox2D>& BlockedM, const TArray<FBox2D>& ClearedM)
{
	if (!InRegion(Coord))
	{
		return;
	}
	const int32 ZX = Coord.X - MinZone.X;
	const int32 ZY = Coord.Y - MinZone.Y;
	FZoneSlot& S = Zones[ZX + ZY * ZonesW];
	S.Blocked = BlockedM;
	S.Cleared = ClearedM;
	if (!S.bOpen)
	{
		return;
	}
	ApplyObstacles(S);
	const int32 PerZone = (N - 1) / K;
	RebuildCoarse(ZX * PerZone - 1, ZY * PerZone - 1, (ZX + 1) * PerZone + 1, (ZY + 1) * PerZone + 1);
	++Version;
}

bool FSVRegionNav::IsZoneOpen(const FZoneCoord& Coord) const
{
	const FZoneSlot* S = InRegion(Coord) ? Slot(Coord.X - MinZone.X, Coord.Y - MinZone.Y) : nullptr;
	return S && S->bOpen;
}

TSharedPtr<const FSVZoneLayout> FSVRegionNav::GetLayout(const FZoneCoord& Coord) const
{
	const FZoneSlot* S = InRegion(Coord) ? Slot(Coord.X - MinZone.X, Coord.Y - MinZone.Y) : nullptr;
	return S ? S->Layout : nullptr;
}

bool FSVRegionNav::VertexPassable(int32 GX, int32 GY, double* OutHeightM) const
{
	// The Region's outer edge is closed: nothing walks off the map, and no point on it counts as outside.
	if (GX <= 0 || GY <= 0 || GX >= VertsW - 1 || GY >= VertsH - 1)
	{
		return false;
	}
	const int32 Span = N - 1;
	int32 ZXs[2] = { FMath::Min(GX / Span, ZonesW - 1), INDEX_NONE };
	int32 ZYs[2] = { FMath::Min(GY / Span, ZonesH - 1), INDEX_NONE };
	// A vertex on a zone border belongs to both zones.
	if (GX % Span == 0 && GX > 0 && GX / Span < ZonesW) { ZXs[1] = GX / Span - 1; }
	if (GY % Span == 0 && GY > 0 && GY / Span < ZonesH) { ZYs[1] = GY / Span - 1; }
	double MinH = TNumericLimits<double>::Max();
	double MaxH = TNumericLimits<double>::Lowest();
	for (int32 A = 0; A < 2; ++A)
	{
		for (int32 B = 0; B < 2; ++B)
		{
			if (ZXs[A] == INDEX_NONE || ZYs[B] == INDEX_NONE)
			{
				continue;
			}
			const FZoneSlot* S = Slot(ZXs[A], ZYs[B]);
			if (!S || !S->bOpen)
			{
				return false;
			}
			const int32 I = GX - ZXs[A] * Span;
			const int32 J = GY - ZYs[B] * Span;
			const int32 Idx = I + J * N;
			if (!S->Passable[Idx])
			{
				return false;
			}
			const double H = S->Layout->Heights[Idx];
			MinH = FMath::Min(MinH, H);
			MaxH = FMath::Max(MaxH, H);
		}
	}
	if (MaxH - MinH > MaxBorderStepM)
	{
		return false; // a cliff between neighbouring zones
	}
	if (OutHeightM)
	{
		*OutHeightM = MinH;
	}
	return true;
}

bool FSVRegionNav::StepClear(int32 AX, int32 AY, int32 BX, int32 BY) const
{
	double HA = 0.0;
	double HB = 0.0;
	if (!VertexPassable(AX, AY, &HA) || !VertexPassable(BX, BY, &HB))
	{
		return false;
	}
	const double Run = (AX != BX && AY != BY) ? UE_SQRT_2 : 1.0;
	return FMath::Abs(HA - HB) <= FMath::Max(MaxSlopeStepM * Run, MaxBorderStepM);
}

FVector FSVRegionNav::VertexWorld(int32 GX, int32 GY, double HeightM) const
{
	return Grid.ZoneOrigin(MinZone) + FVector(GX * CellM, GY * CellM, HeightM) * CmPerM;
}

bool FSVRegionNav::WorldToVertex(const FVector& WorldCm, int32& OutGX, int32& OutGY) const
{
	const FVector Local = (WorldCm - Grid.ZoneOrigin(MinZone)) / CmPerM;
	OutGX = FMath::RoundToInt(Local.X / CellM);
	OutGY = FMath::RoundToInt(Local.Y / CellM);
	return OutGX >= 0 && OutGY >= 0 && OutGX < VertsW && OutGY < VertsH;
}

bool FSVRegionNav::IsPassable(const FVector& WorldCm) const
{
	int32 GX, GY;
	return WorldToVertex(WorldCm, GX, GY) && VertexPassable(GX, GY);
}

bool FSVRegionNav::IsDeepWaterAt(const FVector& WorldCm) const
{
	const FZoneCoord Coord = Grid.WorldToZone(WorldCm);
	const FZoneSlot* S = InRegion(Coord) ? Slot(Coord.X - MinZone.X, Coord.Y - MinZone.Y) : nullptr;
	if (!S || !S->Layout.IsValid())
	{
		return true;
	}
	const FSVZoneLayout& L = *S->Layout;
	if (!L.bHasWater)
	{
		return false;
	}
	const FVector Local = (WorldCm - Grid.ZoneOrigin(Coord)) / CmPerM;
	return L.WaterLevelM - L.HeightAt(Local.X, Local.Y) > MaxWaterDepthM;
}

bool FSVRegionNav::GroundZ(const FVector& WorldCm, double& OutZ) const
{
	const FZoneCoord Coord = Grid.WorldToZone(WorldCm);
	const FZoneSlot* S = InRegion(Coord) ? Slot(Coord.X - MinZone.X, Coord.Y - MinZone.Y) : nullptr;
	if (!S || !S->Layout.IsValid())
	{
		return false;
	}
	const FVector Local = (WorldCm - Grid.ZoneOrigin(Coord)) / CmPerM;
	OutZ = S->Layout->HeightAt(FMath::Clamp(Local.X, 0.0, S->Layout->SizeM), FMath::Clamp(Local.Y, 0.0, S->Layout->SizeM)) * CmPerM;
	return true;
}

bool FSVRegionNav::LineClear(const FVector& A, const FVector& B) const
{
	int32 PX, PY;
	if (!WorldToVertex(A, PX, PY) || !VertexPassable(PX, PY))
	{
		return false;
	}
	const double Length = FVector::Dist2D(A, B);
	const int32 Samples = FMath::Max(1, FMath::CeilToInt(Length / (CellM * CmPerM * 0.5)));
	for (int32 S = 1; S <= Samples; ++S)
	{
		int32 X, Y;
		if (!WorldToVertex(FMath::Lerp(A, B, double(S) / Samples), X, Y))
		{
			return false;
		}
		if (X != PX || Y != PY)
		{
			// Moving across a cell corner: both side cells must be open too, so a line never slips between blocked vertices.
			if (X != PX && Y != PY && (!VertexPassable(X, PY) || !VertexPassable(PX, Y)))
			{
				return false;
			}
			if (!StepClear(PX, PY, X, Y))
			{
				return false;
			}
			PX = X;
			PY = Y;
		}
	}
	return true;
}

bool FSVRegionNav::NearestPassable(const FVector& At, double MaxRadiusCm, FVector& Out) const
{
	int32 CX, CY;
	WorldToVertex(At, CX, CY);
	const int32 MaxRing = FMath::CeilToInt(MaxRadiusCm / (CellM * CmPerM));
	for (int32 Ring = 0; Ring <= MaxRing; ++Ring)
	{
		double BestD = TNumericLimits<double>::Max();
		for (int32 Y = CY - Ring; Y <= CY + Ring; ++Y)
		{
			for (int32 X = CX - Ring; X <= CX + Ring; ++X)
			{
				if (FMath::Max(FMath::Abs(X - CX), FMath::Abs(Y - CY)) != Ring)
				{
					continue;
				}
				double H = 0.0;
				if (VertexPassable(X, Y, &H))
				{
					const FVector P = VertexWorld(X, Y, H);
					const double D = FVector::DistSquared2D(P, At);
					if (D < BestD)
					{
						BestD = D;
						Out = P;
					}
				}
			}
		}
		if (BestD < TNumericLimits<double>::Max())
		{
			return true;
		}
	}
	return false;
}

bool FSVRegionNav::RandomPassableNear(const FVector& At, double RadiusCm, FSVRandom& Rng, FVector& Out) const
{
	for (int32 Try = 0; Try < 12; ++Try)
	{
		const double Angle = Rng.NextUnit() * UE_TWO_PI;
		const double R = FMath::Sqrt(Rng.NextUnit()) * RadiusCm;
		int32 X, Y;
		double H = 0.0;
		if (WorldToVertex(At + FVector(FMath::Cos(Angle) * R, FMath::Sin(Angle) * R, 0.0), X, Y) && VertexPassable(X, Y, &H))
		{
			Out = VertexWorld(X, Y, H);
			return true;
		}
	}
	return false;
}

bool FSVRegionNav::CoarseEdge(int32 CX, int32 CY, int32 Dir) const
{
	const int32 NX = CX + DX[Dir];
	const int32 NY = CY + DY[Dir];
	if (NX < 0 || NY < 0 || NX >= CoarseW || NY >= CoarseH)
	{
		return false;
	}
	if (!(CoarsePassable[CX + CY * CoarseW] & PassBit) || !(CoarsePassable[NX + NY * CoarseW] & PassBit))
	{
		return false;
	}
	// The straight fine line between the two nodes, K steps.
	for (int32 S = 0; S < K; ++S)
	{
		const int32 AX = CX * K + DX[Dir] * S;
		const int32 AY = CY * K + DY[Dir] * S;
		const int32 BX = AX + DX[Dir];
		const int32 BY = AY + DY[Dir];
		if (DX[Dir] != 0 && DY[Dir] != 0 && (!VertexPassable(BX, AY) || !VertexPassable(AX, BY)))
		{
			return false;
		}
		if (!StepClear(AX, AY, BX, BY))
		{
			return false;
		}
	}
	return true;
}

void FSVRegionNav::RebuildCoarse(int32 MinCX, int32 MinCY, int32 MaxCX, int32 MaxCY)
{
	MinCX = FMath::Clamp(MinCX, 0, CoarseW - 1);
	MinCY = FMath::Clamp(MinCY, 0, CoarseH - 1);
	MaxCX = FMath::Clamp(MaxCX, 0, CoarseW - 1);
	MaxCY = FMath::Clamp(MaxCY, 0, CoarseH - 1);
	for (int32 CY = MinCY; CY <= MaxCY; ++CY)
	{
		for (int32 CX = MinCX; CX <= MaxCX; ++CX)
		{
			CoarsePassable[CX + CY * CoarseW] = VertexPassable(CX * K, CY * K) ? PassBit : 0;
		}
	}
	// Edges of the range and of the ring just outside it (their edges point into the range).
	for (int32 CY = FMath::Max(0, MinCY - 1); CY <= FMath::Min(CoarseH - 1, MaxCY + 1); ++CY)
	{
		for (int32 CX = FMath::Max(0, MinCX - 1); CX <= FMath::Min(CoarseW - 1, MaxCX + 1); ++CX)
		{
			uint8 Mask = 0;
			for (int32 D = 0; D < 8; ++D)
			{
				Mask |= CoarseEdge(CX, CY, D) ? uint8(1u << D) : 0;
			}
			CoarseEdges[CX + CY * CoarseW] = Mask;
		}
	}
}

int32 FSVRegionNav::NearestCoarse(const FVector& WorldCm, bool bNeedLine) const
{
	const FVector Local = (WorldCm - Grid.ZoneOrigin(MinZone)) / CmPerM;
	const double Step = CellM * K;
	const int32 CX = FMath::RoundToInt(Local.X / Step);
	const int32 CY = FMath::RoundToInt(Local.Y / Step);
	int32 Best = INDEX_NONE;
	double BestD = TNumericLimits<double>::Max();
	for (int32 Ring = 0; Ring <= 3 && Best == INDEX_NONE; ++Ring)
	{
		for (int32 Y = CY - Ring; Y <= CY + Ring; ++Y)
		{
			for (int32 X = CX - Ring; X <= CX + Ring; ++X)
			{
				if (X < 0 || Y < 0 || X >= CoarseW || Y >= CoarseH || !(CoarsePassable[X + Y * CoarseW] & PassBit))
				{
					continue;
				}
				double H = 0.0;
				VertexPassable(X * K, Y * K, &H);
				const FVector P = VertexWorld(X * K, Y * K, H);
				const double D = FVector::DistSquared2D(P, WorldCm);
				if (D < BestD && (!bNeedLine || LineClear(WorldCm, P)))
				{
					BestD = D;
					Best = X + Y * CoarseW;
				}
			}
		}
	}
	return Best;
}

bool FSVRegionNav::FindPath(const FVector& From, const FVector& To, int32 MaxNodes, TArray<FVector>& OutPoints) const
{
	OutPoints.Reset();
	FVector Goal = To;
	if (!IsPassable(Goal) && !NearestPassable(To, CellM * K * 2.0 * CmPerM, Goal))
	{
		return false;
	}
	double GZ = 0.0;
	if (GroundZ(Goal, GZ))
	{
		Goal.Z = GZ;
	}
	if (LineClear(From, Goal))
	{
		OutPoints.Add(Goal);
		return true;
	}
	const int32 Start = NearestCoarse(From, true);
	const int32 End = NearestCoarse(Goal, false);
	if (Start == INDEX_NONE || End == INDEX_NONE)
	{
		return false;
	}
	// Different connected areas: no search could succeed, so do not spend MaxNodes finding that out.
	EnsureAreas();
	if (Areas[Start] != Areas[End])
	{
		return false;
	}

	// A* over the coarse graph, octile distance.
	struct FOpen
	{
		float F;
		int32 Node;
		bool operator<(const FOpen& O) const { return F < O.F; }
	};
	TMap<int32, float> GCost;
	TMap<int32, int32> CameFrom;
	TArray<FOpen> Heap;
	GCost.Reserve(256);
	CameFrom.Reserve(256);
	Heap.Reserve(256);
	auto H = [this, End](int32 Node)
	{
		const int32 AX = FMath::Abs(Node % CoarseW - End % CoarseW);
		const int32 AY = FMath::Abs(Node / CoarseW - End / CoarseW);
		return float(FMath::Max(AX, AY) + (UE_SQRT_2 - 1.0) * FMath::Min(AX, AY));
	};
	GCost.Add(Start, 0.0f);
	Heap.HeapPush({ H(Start), Start });
	int32 Expanded = 0;
	bool bFound = false;
	while (!Heap.IsEmpty() && Expanded < MaxNodes)
	{
		FOpen Top;
		Heap.HeapPop(Top);
		if (Top.Node == End)
		{
			bFound = true;
			break;
		}
		const float G = GCost.FindChecked(Top.Node);
		if (Top.F > G + H(Top.Node) + 0.001f)
		{
			continue; // stale entry
		}
		++Expanded;
		const uint8 Mask = CoarseEdges[Top.Node];
		for (int32 D = 0; D < 8; ++D)
		{
			if (!(Mask & (1u << D)))
			{
				continue;
			}
			const int32 Next = (Top.Node % CoarseW + DX[D]) + (Top.Node / CoarseW + DY[D]) * CoarseW;
			const float NG = G + ((D & 1) ? float(UE_SQRT_2) : 1.0f);
			float* Old = GCost.Find(Next);
			if (!Old || NG < *Old)
			{
				GCost.Add(Next, NG);
				CameFrom.Add(Next, Top.Node);
				Heap.HeapPush({ NG + H(Next), Next });
			}
		}
	}
	if (!bFound)
	{
		return false;
	}
	TArray<int32> Nodes;
	for (int32 Node = End; Node != Start; Node = CameFrom.FindChecked(Node))
	{
		Nodes.Add(Node);
	}
	Nodes.Add(Start);
	Algo::Reverse(Nodes);

	TArray<FVector> Raw;
	for (const int32 Node : Nodes)
	{
		double HM = 0.0;
		VertexPassable((Node % CoarseW) * K, (Node / CoarseW) * K, &HM);
		Raw.Add(VertexWorld((Node % CoarseW) * K, (Node / CoarseW) * K, HM));
	}
	if (LineClear(Raw.Last(), Goal))
	{
		Raw.Add(Goal);
	}
	// String-pull: from each point, jump to the furthest later point still in a clear line.
	FVector Current = From;
	int32 Index = 0;
	while (Index < Raw.Num())
	{
		int32 Furthest = Index;
		for (int32 Ahead = FMath::Min(Raw.Num() - 1, Index + 12); Ahead > Index; --Ahead)
		{
			if (LineClear(Current, Raw[Ahead]))
			{
				Furthest = Ahead;
				break;
			}
		}
		OutPoints.Add(Raw[Furthest]);
		Current = Raw[Furthest];
		Index = Furthest + 1;
	}
	return true;
}

void FSVRegionNav::EnsureAreas() const
{
	if (AreasVersion == Version && Areas.Num() == CoarseW * CoarseH)
	{
		return;
	}
	AreasVersion = Version;
	Areas.Init(INDEX_NONE, CoarseW * CoarseH);
	TArray<int32> Stack;
	int32 Next = 0;
	for (int32 Seed = 0; Seed < Areas.Num(); ++Seed)
	{
		if (Areas[Seed] != INDEX_NONE || !(CoarsePassable[Seed] & PassBit))
		{
			continue;
		}
		const int32 Area = Next++;
		Areas[Seed] = Area;
		Stack.Reset();
		Stack.Add(Seed);
		while (!Stack.IsEmpty())
		{
			const int32 Node = Stack.Pop(EAllowShrinking::No);
			const uint8 Mask = CoarseEdges[Node];
			for (int32 D = 0; D < 8; ++D)
			{
				if (!(Mask & (1u << D)))
				{
					continue;
				}
				const int32 X = Node % CoarseW + DX[D];
				const int32 Y = Node / CoarseW + DY[D];
				if (X < 0 || Y < 0 || X >= CoarseW || Y >= CoarseH)
				{
					continue;
				}
				const int32 Other = X + Y * CoarseW;
				if (Areas[Other] == INDEX_NONE)
				{
					Areas[Other] = Area;
					Stack.Add(Other);
				}
			}
		}
	}
}

bool FSVRegionNav::MaybeConnected(const FVector& A, const FVector& B) const
{
	if (LineClear(A, B))
	{
		return true;
	}
	const int32 Start = NearestCoarse(A, false);
	const int32 End = NearestCoarse(B, false);
	if (Start == INDEX_NONE || End == INDEX_NONE)
	{
		return false;
	}
	EnsureAreas();
	return Areas[Start] == Areas[End];
}