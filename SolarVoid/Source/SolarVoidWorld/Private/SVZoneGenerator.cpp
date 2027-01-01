#include "SVZoneGenerator.h"

#include "HAL/PlatformTime.h"
#include "SVGameData.h"
#include "SVSeed.h"
#include "SVSupportGraph.h"

namespace
{
	using namespace SolarVoid;
	using Seed::EStream;

	enum class EFail : uint8
	{
		None,
		/** Terrain or crossings failed: a run of these ends in a Black Zone. */
		Ground,
		/** Buildings, loot, paths or budgets failed: ends in a Grey Zone. */
		Content,
	};

	double Smooth01(double T)
	{
		T = FMath::Clamp(T, 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	/** Lattice value in [-1, 1) from a fixed hash: identical on every machine. */
	double Lattice(uint64 S, int64 I, int64 J)
	{
		const uint64 H = Seed::Mix(Seed::Combine(Seed::Combine(S, uint64(I)), uint64(J)));
		return double(H >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0;
	}

	double ValueNoise(uint64 S, double X, double Y, double Wavelength)
	{
		const double FX = X / Wavelength;
		const double FY = Y / Wavelength;
		const double X0 = FMath::FloorToDouble(FX);
		const double Y0 = FMath::FloorToDouble(FY);
		const int64 I = int64(X0);
		const int64 J = int64(Y0);
		const double TX = Smooth01(FX - X0);
		const double TY = Smooth01(FY - Y0);
		const double A = FMath::Lerp(Lattice(S, I, J), Lattice(S, I + 1, J), TX);
		const double B = FMath::Lerp(Lattice(S, I, J + 1), Lattice(S, I + 1, J + 1), TX);
		return FMath::Lerp(A, B, TY);
	}

	int64 Quant(double V)
	{
		return int64(FMath::FloorToDouble(V * 1000.0 + 0.5));
	}

	struct FHasher
	{
		uint64 H = 0x5356'5A4F'4E45ull; // "SVZONE"
		void Add(uint64 V) { H = Seed::Combine(H, V); }
		void AddD(double V) { Add(uint64(Quant(V))); }
		void AddV(const FVector& V) { AddD(V.X); AddD(V.Y); AddD(V.Z); }
		void AddR(const FRotator& R) { AddD(R.Pitch); AddD(R.Yaw); AddD(R.Roll); }
		void AddName(FName Name)
		{
			for (const TCHAR Ch : Name.ToString())
			{
				Add(uint64(Ch));
			}
			Add(0);
		}
	};

	double RandRange(FSVRandom& Rng, double Min, double Max)
	{
		return Min + (Max - Min) * Rng.NextUnit();
	}

	/** Position along an edge (from its low end) and depth into the zone from it. */
	void AlongDepth(ESVEdge Edge, double X, double Y, double Size, double& Along, double& Depth)
	{
		switch (Edge)
		{
		case ESVEdge::South: Along = X; Depth = Y; break;
		case ESVEdge::North: Along = X; Depth = Size - Y; break;
		case ESVEdge::West: Along = Y; Depth = X; break;
		default: Along = Y; Depth = Size - X; break;
		}
	}

	FVector2D FromAlongDepth(ESVEdge Edge, double Along, double Depth, double Size)
	{
		switch (Edge)
		{
		case ESVEdge::South: return FVector2D(Along, Depth);
		case ESVEdge::North: return FVector2D(Along, Size - Depth);
		case ESVEdge::West: return FVector2D(Depth, Along);
		default: return FVector2D(Size - Depth, Along);
		}
	}

	struct FRect
	{
		double X0 = 0.0, Y0 = 0.0, X1 = 0.0, Y1 = 0.0;

		static FRect FromPoints(const FVector2D& A, const FVector2D& B)
		{
			return { FMath::Min(A.X, B.X), FMath::Min(A.Y, B.Y), FMath::Max(A.X, B.X), FMath::Max(A.Y, B.Y) };
		}
		bool Overlaps(const FRect& O, double Gap) const
		{
			return X0 < O.X1 + Gap && O.X0 < X1 + Gap && Y0 < O.Y1 + Gap && O.Y0 < Y1 + Gap;
		}
		bool Contains(double X, double Y, double Pad = 0.0) const
		{
			return X >= X0 - Pad && X <= X1 + Pad && Y >= Y0 - Pad && Y <= Y1 + Pad;
		}
	};

	struct FEdgeInfo
	{
		ESVEdge Edge = ESVEdge::South;
		FSVBorder Border;
		double Lo = 0.0;
		double Hi = 0.0;
	};

	/** Everything one generation call shares between attempts. */
	struct FGenContext
	{
		const FSVGameData& Data;
		const FSVGenerationSettings& G;
		const FSVGenRequest& Req;
		double Size = 0.0;
		double Cell = 0.0;
		int32 N = 0;
		FEdgeInfo Edges[4];
		TArray<FRect> Keepouts;
		/** M6.7: a zone larger than the settlement square gets its settlement in the middle and countryside round it. */
		bool bLarge = false;
		/** Where the settlement goes: the central square in a large zone, else the whole zone. */
		FRect Settle;
		/** Settlement counts are multiplied by this (the square's area over the reference zone's). */
		double Scale = 1.0;

		int32 Scaled(int32 Count) const { return bLarge ? FMath::RoundToInt(Count * Scale) : Count; }
		bool InSettlement(double X, double Y, double Pad = 0.0) const { return bLarge && Settle.Contains(X, Y, Pad); }
		double OutskirtKm2() const { return bLarge ? (Size * Size - (Settle.X1 - Settle.X0) * (Settle.Y1 - Settle.Y0)) / 1.0e6 : 0.0; }

		FGenContext(const FSVGameData& InData, const FSVGenRequest& InReq)
			: Data(InData), G(InData.Zones.Generation), Req(InReq)
		{
			Size = Data.Server.ZoneSizeMeters;
			Cell = G.CellSizeM;
			N = FMath::RoundToInt(Size / Cell) + 1;
			const double S = G.SettlementMaxM;
			bLarge = S > 0.0 && Size > S + 1e-6;
			Settle = bLarge ? FRect{ (Size - S) * 0.5, (Size - S) * 0.5, (Size + S) * 0.5, (Size + S) * 0.5 } : FRect{ 0.0, 0.0, Size, Size };
			Scale = bLarge ? FMath::Square(S / G.ReferenceZoneM) : 1.0;
			for (int32 E = 0; E < 4; ++E)
			{
				const ESVEdge Edge = ESVEdge(E);
				FEdgeInfo& Info = Edges[E];
				Info.Edge = Edge;
				Info.Border = FSVZoneGenerator::ComputeBorder(Data, Req.WorldSeed, Req.Coord, FSVZoneGenerator::Neighbour(Req.Coord, Edge));
				FSVZoneGenerator::EdgeRange(Data, Info.Border, Info.Lo, Info.Hi);
				for (FSVCrossing& Crossing : Info.Border.Crossings)
				{
					Crossing.Edge = Edge;
					const double Half = Crossing.WidthM * 0.5 + G.CrossingKeepoutM;
					Keepouts.Add(FRect::FromPoints(
						FromAlongDepth(Edge, Crossing.CenterM - Half, -Size, Size),
						FromAlongDepth(Edge, Crossing.CenterM + Half, G.CrossingDepthM + G.CrossingKeepoutM, Size)));
				}
			}
		}

		bool InKeepout(double X, double Y, double Pad = 0.0) const
		{
			for (const FRect& R : Keepouts)
			{
				if (R.Contains(X, Y, Pad))
				{
					return true;
				}
			}
			return false;
		}

		int32 EdgeVertex(ESVEdge Edge, int32 K) const
		{
			switch (Edge)
			{
			case ESVEdge::South: return K;
			case ESVEdge::North: return K + (N - 1) * N;
			case ESVEdge::West: return K * N;
			default: return (N - 1) + K * N;
			}
		}

		int32 CrossingVertex(const FSVCrossing& Crossing) const
		{
			return EdgeVertex(Crossing.Edge, FMath::Clamp(FMath::RoundToInt(Crossing.CenterM / Cell), 0, N - 1));
		}

		int32 NearestVertex(double X, double Y) const
		{
			const int32 I = FMath::Clamp(FMath::RoundToInt(X / Cell), 0, N - 1);
			const int32 J = FMath::Clamp(FMath::RoundToInt(Y / Cell), 0, N - 1);
			return I + J * N;
		}
	};

	void InitLayout(const FGenContext& C, FSVZoneLayout& L, int32 Attempt)
	{
		L.Coord = C.Req.Coord;
		L.ProfileType = C.Req.ProfileType;
		L.Generation = C.Req.Generation;
		L.GeneratorVersion = FSVZoneGenerator::Version;
		L.Attempt = Attempt;
		L.SizeM = C.Size;
		L.CellM = C.Cell;
		L.N = C.N;
		L.BuildingCellHalf = FVector(C.G.SupportCellM * 0.5, C.G.SupportCellM * 0.5, C.G.FloorHeightM * 0.5);
		L.Crossings.Reset();
		for (const FEdgeInfo& Edge : C.Edges)
		{
			L.Crossings.Append(Edge.Border.Crossings);
		}
	}

	/** Heightfield with border bands and flattened crossings (GAME_SPEC 4.3 steps 1-2, 4.4). */
	void BuildTerrain(const FGenContext& C, FSVZoneLayout& L, uint64 TerrainSeed, double Broad, double Detail)
	{
		const FSVGenerationSettings& G = C.G;
		const uint64 BroadSeed = Seed::Combine(TerrainSeed, 1);
		const uint64 DetailSeed = Seed::Combine(TerrainSeed, 2);
		L.Heights.SetNumUninitialized(C.N * C.N);
		for (int32 J = 0; J < C.N; ++J)
		{
			for (int32 I = 0; I < C.N; ++I)
			{
				const double X = I * C.Cell;
				const double Y = J * C.Cell;
				double H = G.RegionBaseHeightM
					+ Broad * ValueNoise(BroadSeed, X, Y, G.NoiseBroadWavelengthM)
					+ Detail * ValueNoise(DetailSeed, X, Y, G.NoiseDetailWavelengthM);

				// Near each edge, pull heights into the range both zones of that border share.
				for (const FEdgeInfo& Edge : C.Edges)
				{
					double Along = 0.0;
					double Depth = 0.0;
					AlongDepth(Edge.Edge, X, Y, C.Size, Along, Depth);
					if (Depth < G.BorderBandM)
					{
						H = FMath::Lerp(FMath::Clamp(H, Edge.Lo, Edge.Hi), H, Smooth01(Depth / G.BorderBandM));
					}
				}
				// Crossings: flat at the agreed height, with a linear ramp into the zone.
				for (const FEdgeInfo& Edge : C.Edges)
				{
					double Along = 0.0;
					double Depth = 0.0;
					AlongDepth(Edge.Edge, X, Y, C.Size, Along, Depth);
					for (const FSVCrossing& Crossing : Edge.Border.Crossings)
					{
						const double OutAlong = FMath::Max(0.0, FMath::Abs(Along - Crossing.CenterM) - Crossing.WidthM * 0.5);
						const double OutDepth = FMath::Max(0.0, Depth - G.CrossingDepthM);
						const double D = FMath::Max(OutAlong, OutDepth);
						if (D < G.CrossingRampM)
						{
							H = FMath::Lerp(H, Crossing.HeightM, 1.0 - D / G.CrossingRampM);
						}
					}
				}
				L.Heights[I + J * C.N] = float(H);
			}
		}
		L.Road.SetNumZeroed(C.N * C.N);
		L.bHasWater = false;
		L.WaterLevelM = 0.0;
	}

	void AddWater(const FGenContext& C, FSVZoneLayout& L, FSVRandom& Rng, double Chance)
	{
		const double Roll = Rng.NextUnit();
		if (Roll >= Chance)
		{
			return;
		}
		double MinH = TNumericLimits<double>::Max();
		for (const float H : L.Heights)
		{
			MinH = FMath::Min(MinH, double(H));
		}
		double MinCrossing = TNumericLimits<double>::Max();
		for (const FSVCrossing& Crossing : L.Crossings)
		{
			MinCrossing = FMath::Min(MinCrossing, Crossing.HeightM);
		}
		const double Level = FMath::Min(MinH + (MinCrossing - MinH) * C.G.WaterDepthFraction, MinCrossing - C.G.WaterCrossingClearanceM);
		for (const float H : L.Heights)
		{
			if (H < Level)
			{
				L.bHasWater = true;
				L.WaterLevelM = Level;
				return;
			}
		}
	}

	/** Players can step between neighbouring vertices whose height differs by at most MaxStep. */
	TArray<uint8> Flood(const FSVZoneLayout& L, const TArray<uint8>& Blocked, int32 Start, double MaxStep)
	{
		TArray<uint8> Reach;
		Reach.SetNumZeroed(L.N * L.N);
		if (!Blocked.IsValidIndex(Start) || Blocked[Start])
		{
			return Reach;
		}
		TArray<int32> Queue;
		Queue.Reserve(L.N * L.N);
		Queue.Add(Start);
		Reach[Start] = 1;
		for (int32 Head = 0; Head < Queue.Num(); ++Head)
		{
			const int32 Idx = Queue[Head];
			const int32 I = Idx % L.N;
			const int32 J = Idx / L.N;
			const int32 Next[4] = { I > 0 ? Idx - 1 : -1, I < L.N - 1 ? Idx + 1 : -1, J > 0 ? Idx - L.N : -1, J < L.N - 1 ? Idx + L.N : -1 };
			for (const int32 Other : Next)
			{
				if (Other >= 0 && !Reach[Other] && !Blocked[Other] && FMath::Abs(L.Heights[Other] - L.Heights[Idx]) <= MaxStep)
				{
					Reach[Other] = 1;
					Queue.Add(Other);
				}
			}
		}
		return Reach;
	}

	/** Marks vertices covered by a box's yawed footprint, grown by the player's radius. Only boxes standing on the ground block. */
	void MarkBox(const FSVZoneLayout& L, TArray<uint8>& Blocked, const FVector& Center, const FVector& Half, double YawDeg, double Clear)
	{
		if (Center.Z - Half.Z > L.HeightAt(Center.X, Center.Y) + 2.0)
		{
			return;
		}
		const double Reach = FMath::Sqrt(Half.X * Half.X + Half.Y * Half.Y) + Clear;
		const int32 I0 = FMath::Max(0, FMath::FloorToInt((Center.X - Reach) / L.CellM));
		const int32 I1 = FMath::Min(L.N - 1, FMath::CeilToInt((Center.X + Reach) / L.CellM));
		const int32 J0 = FMath::Max(0, FMath::FloorToInt((Center.Y - Reach) / L.CellM));
		const int32 J1 = FMath::Min(L.N - 1, FMath::CeilToInt((Center.Y + Reach) / L.CellM));
		const double Rad = FMath::DegreesToRadians(YawDeg);
		const double Cos = FMath::Cos(Rad);
		const double Sin = FMath::Sin(Rad);
		for (int32 J = J0; J <= J1; ++J)
		{
			for (int32 I = I0; I <= I1; ++I)
			{
				const double DX = I * L.CellM - Center.X;
				const double DY = J * L.CellM - Center.Y;
				const double LX = DX * Cos + DY * Sin;
				const double LY = -DX * Sin + DY * Cos;
				if (FMath::Abs(LX) <= Half.X + Clear && FMath::Abs(LY) <= Half.Y + Clear)
				{
					Blocked[I + J * L.N] = 1;
				}
			}
		}
	}

	TArray<uint8> BuildBlocked(const FGenContext& C, const FSVZoneLayout& L)
	{
		TArray<uint8> Blocked;
		Blocked.SetNumZeroed(L.N * L.N);
		const double Clear = C.Data.Player.CapsuleRadiusCm / 100.0;
		for (const FSVBuilding& Building : L.Buildings)
		{
			for (const FSVBuildingCell& Cell : Building.Cells)
			{
				if (Cell.bStanding && Cell.Cell.Z == 0)
				{
					MarkBox(L, Blocked, Cell.Center, L.BuildingCellHalf, 0.0, Clear);
				}
			}
		}
		for (const FSVBox& Box : L.Props)
		{
			if (Box.bBlocking)
			{
				MarkBox(L, Blocked, Box.Center, Box.HalfExtent, Box.Rotation.Yaw, Clear);
			}
		}
		for (const FSVRubblePiece& Piece : L.Rubble)
		{
			MarkBox(L, Blocked, Piece.FinalCenter, Piece.HalfExtent, Piece.FinalRotation.Yaw, Clear);
		}
		return Blocked;
	}

	/** True if every crossing can be reached from the first. */
	bool CrossingsConnected(const FGenContext& C, const FSVZoneLayout& L, const TArray<uint8>& Reach, FString& OutWhy)
	{
		for (const FSVCrossing& Crossing : L.Crossings)
		{
			if (!Reach[C.CrossingVertex(Crossing)])
			{
				OutWhy = FString::Printf(TEXT("crossing on %s edge at %.0f m cannot be reached"), FSVZoneGenerator::EdgeName(Crossing.Edge), Crossing.CenterM);
				return false;
			}
		}
		return true;
	}

	double MaxStep(const FGenContext& C)
	{
		return FMath::Tan(FMath::DegreesToRadians(C.G.MaxWalkSlopeDeg)) * C.Cell;
	}

	/** GAME_SPEC 4.4 checks that need only the ground. */
	bool ValidateGround(const FGenContext& C, FSVZoneLayout& L, FString& OutWhy)
	{
		constexpr double Epsilon = 1e-3;
		for (const FEdgeInfo& Edge : C.Edges)
		{
			for (int32 K = 0; K < C.N; ++K)
			{
				const double H = L.Heights[C.EdgeVertex(Edge.Edge, K)];
				if (H < Edge.Lo - Epsilon || H > Edge.Hi + Epsilon)
				{
					OutWhy = FString::Printf(TEXT("%s edge height %.2f outside %.2f-%.2f"), FSVZoneGenerator::EdgeName(Edge.Edge), H, Edge.Lo, Edge.Hi);
					return false;
				}
			}
			for (const FSVCrossing& Crossing : Edge.Border.Crossings)
			{
				int32 Flat = 0;
				for (int32 K = 0; K < C.N; ++K)
				{
					if (FMath::Abs(K * C.Cell - Crossing.CenterM) <= Crossing.WidthM * 0.5 + Epsilon)
					{
						if (FMath::Abs(L.Heights[C.EdgeVertex(Edge.Edge, K)] - Crossing.HeightM) > C.G.CrossingHeightToleranceM)
						{
							OutWhy = TEXT("crossing is not flat at the agreed height");
							return false;
						}
						++Flat;
					}
				}
				if ((Flat - 1) * C.Cell < Crossing.WidthM - Epsilon - C.Cell)
				{
					OutWhy = TEXT("crossing narrower than its width");
					return false;
				}
				if (L.bHasWater && Crossing.HeightM <= L.WaterLevelM)
				{
					OutWhy = TEXT("crossing under water");
					return false;
				}
			}
		}
		TArray<uint8> Open;
		Open.SetNumZeroed(C.N * C.N);
		if (L.Crossings.IsEmpty())
		{
			OutWhy = TEXT("no crossings");
			return false;
		}
		const TArray<uint8> Reach = Flood(L, Open, C.CrossingVertex(L.Crossings[0]), MaxStep(C));
		return CrossingsConnected(C, L, Reach, OutWhy);
	}

	struct FSegment
	{
		FVector2D A;
		FVector2D B;
	};

	double DistToSegment(const FVector2D& P, const FSegment& S)
	{
		const FVector2D AB = S.B - S.A;
		const double LenSq = AB.SizeSquared();
		const double T = LenSq > 0.0 ? FMath::Clamp(FVector2D::DotProduct(P - S.A, AB) / LenSq, 0.0, 1.0) : 0.0;
		return FVector2D::Distance(P, S.A + AB * T);
	}

	/** Roads from every crossing to a hub, plus dead-end streets (GAME_SPEC 4.3 step 3). */
	TArray<FSegment> BuildRoads(const FGenContext& C, FSVZoneLayout& L, FSVRandom& Rng, const FSVZoneGenParams& P)
	{
		TArray<FSegment> Segments;
		const int32 Streets = Rng.RangeInt(P.Streets.Min, P.Streets.Max);
		if (Streets <= 0)
		{
			return Segments;
		}
		const FSVGenerationSettings& G = C.G;
		const double Jitter = G.HubJitterFraction * (C.bLarge ? C.Settle.X1 - C.Settle.X0 : C.Size);
		const FVector2D Hub(C.Size * 0.5 + RandRange(Rng, -Jitter, Jitter), C.Size * 0.5 + RandRange(Rng, -Jitter, Jitter));

		TArray<FVector2D> Targets;
		for (const FSVCrossing& Crossing : L.Crossings)
		{
			const FVector2D Edge = FromAlongDepth(Crossing.Edge, Crossing.CenterM, 0.0, C.Size);
			const FVector2D Inner = FromAlongDepth(Crossing.Edge, Crossing.CenterM, G.CrossingDepthM * 0.5, C.Size);
			Segments.Add({ Edge, Inner });
			Targets.Add(Inner);
		}
		const double Margin = G.CornerMarginM;
		if (!C.bLarge)
		{
			for (int32 K = L.Crossings.Num(); K < Streets; ++K)
			{
				Targets.Add(FVector2D(RandRange(Rng, Margin, C.Size - Margin), RandRange(Rng, Margin, C.Size - Margin)));
			}
		}
		else
		{
			// M6.7: dead-end streets stay in the settlement; there are more of them in a bigger settlement.
			const int32 DeadEnds = FMath::RoundToInt(FMath::Max(0, Streets - L.Crossings.Num()) * FMath::Sqrt(C.Scale));
			const double In = 20.0;
			for (int32 K = 0; K < DeadEnds; ++K)
			{
				Targets.Add(FVector2D(RandRange(Rng, C.Settle.X0 + In, C.Settle.X1 - In), RandRange(Rng, C.Settle.Y0 + In, C.Settle.Y1 - In)));
			}
		}
		for (const FVector2D& Target : Targets)
		{
			const FVector2D Dir = (Target - Hub).GetSafeNormal();
			const FVector2D Mid = (Hub + Target) * 0.5 + FVector2D(-Dir.Y, Dir.X) * RandRange(Rng, -G.RoadBendM, G.RoadBendM);
			Segments.Add({ Hub, Mid });
			Segments.Add({ Mid, Target });
		}

		const double HalfWidth = G.RoadWidthM * 0.5;
		for (const FSegment& Segment : Segments)
		{
			const int32 I0 = FMath::Max(0, FMath::FloorToInt((FMath::Min(Segment.A.X, Segment.B.X) - HalfWidth) / C.Cell));
			const int32 I1 = FMath::Min(C.N - 1, FMath::CeilToInt((FMath::Max(Segment.A.X, Segment.B.X) + HalfWidth) / C.Cell));
			const int32 J0 = FMath::Max(0, FMath::FloorToInt((FMath::Min(Segment.A.Y, Segment.B.Y) - HalfWidth) / C.Cell));
			const int32 J1 = FMath::Min(C.N - 1, FMath::CeilToInt((FMath::Max(Segment.A.Y, Segment.B.Y) + HalfWidth) / C.Cell));
			for (int32 J = J0; J <= J1; ++J)
			{
				for (int32 I = I0; I <= I1; ++I)
				{
					if (DistToSegment(FVector2D(I * C.Cell, J * C.Cell), Segment) <= HalfWidth)
					{
						L.Road[I + J * C.N] = 1;
					}
				}
			}
		}
		// Smooth the road surface once; edge vertices keep their border heights.
		const TArray<float> Before = L.Heights;
		for (int32 J = 1; J < C.N - 1; ++J)
		{
			for (int32 I = 1; I < C.N - 1; ++I)
			{
				if (!L.Road[I + J * C.N])
				{
					continue;
				}
				double Sum = 0.0;
				for (int32 DJ = -1; DJ <= 1; ++DJ)
				{
					for (int32 DI = -1; DI <= 1; ++DI)
					{
						Sum += Before[(I + DI) + (J + DJ) * C.N];
					}
				}
				L.Heights[I + J * C.N] = float(Sum / 9.0);
			}
		}
		return Segments;
	}

	/** Lays out one building's cells and works out which fall after the border cut (GAME_SPEC 4.4, 9.2). */
	void BuildCells(const FGenContext& C, FSVBuilding& Building, ESVEdge CutEdge)
	{
		const FSVGenerationSettings& G = C.G;
		const double SC = G.SupportCellM;
		FSVSupportGraph Graph;
		TMap<FIntVector, FSVSupportGraph::FPieceId> Ids;
		TArray<FSVSupportGraph::FPieceId> CellIds;
		for (int32 F = 0; F < Building.Floors; ++F)
		{
			for (int32 Y = 0; Y < Building.SizeY; ++Y)
			{
				for (int32 X = 0; X < Building.SizeX; ++X)
				{
					const FVector Center(Building.Origin.X + (X + 0.5) * SC, Building.Origin.Y + (Y + 0.5) * SC, Building.BaseM + (F + 0.5) * G.FloorHeightM);
					if (Center.X <= 0.0 || Center.X >= C.Size || Center.Y <= 0.0 || Center.Y >= C.Size)
					{
						continue; // beyond the border: that part of the building is gone
					}
					bool bGrounded = F == 0;
					if (Building.bCut && bGrounded)
					{
						double Along = 0.0;
						double Depth = 0.0;
						AlongDepth(CutEdge, Center.X, Center.Y, C.Size, Along, Depth);
						bGrounded = FMath::FloorToInt(Depth / SC) >= G.FoundationBreakCells;
					}
					const FSVSupportGraph::FPieceId Id = Graph.AddPiece(bGrounded);
					Ids.Add(FIntVector(X, Y, F), Id);
					CellIds.Add(Id);
					FSVBuildingCell& Cell = Building.Cells.AddDefaulted_GetRef();
					Cell.Cell = FIntVector(X, Y, F);
					Cell.Center = Center;
				}
			}
		}
		for (const TPair<FIntVector, FSVSupportGraph::FPieceId>& Pair : Ids)
		{
			const FIntVector& P = Pair.Key;
			if (const FSVSupportGraph::FPieceId* Below = Ids.Find(FIntVector(P.X, P.Y, P.Z - 1)))
			{
				Graph.Connect(*Below, Pair.Value, FSVSupportGraph::ELink::Vertical);
			}
			if (const FSVSupportGraph::FPieceId* West = Ids.Find(FIntVector(P.X - 1, P.Y, P.Z)))
			{
				Graph.Connect(*West, Pair.Value, FSVSupportGraph::ELink::Horizontal);
			}
			if (const FSVSupportGraph::FPieceId* South = Ids.Find(FIntVector(P.X, P.Y - 1, P.Z)))
			{
				Graph.Connect(*South, Pair.Value, FSVSupportGraph::ELink::Horizontal);
			}
		}
		const TSet<FSVSupportGraph::FPieceId> Fallen(Graph.FindUnsupported(G.MaxCantileverCells));
		for (int32 K = 0; K < Building.Cells.Num(); ++K)
		{
			Building.Cells[K].bStanding = !Fallen.Contains(CellIds[K]);
		}
	}

	/** Final resting places of a cut building's fallen cells, from the seed (GAME_SPEC 4.4). */
	void BuildRubble(const FGenContext& C, FSVZoneLayout& L, int32 BuildingIndex, uint64 BuildSeed)
	{
		const FSVGenerationSettings& G = C.G;
		const FSVBuilding& Building = L.Buildings[BuildingIndex];
		const FName Visual(*FString::Printf(TEXT("building_%s"), *Building.Material.ToString()));
		const FVector& Hc = L.BuildingCellHalf;
		FSVRandom Rng(Seed::Combine(BuildSeed, 0x5255'4242ull + uint64(BuildingIndex)));
		for (const FSVBuildingCell& Cell : Building.Cells)
		{
			if (Cell.bStanding)
			{
				continue;
			}
			for (int32 K = 0; K < G.RubbleChunksPerCell; ++K)
			{
				FSVRubblePiece& Piece = L.Rubble.AddDefaulted_GetRef();
				Piece.Building = BuildingIndex;
				Piece.Visual = Visual;
				Piece.HalfExtent = FVector(
					Hc.X * RandRange(Rng, G.RubbleChunkMin, G.RubbleChunkMax),
					Hc.Y * RandRange(Rng, G.RubbleChunkMin, G.RubbleChunkMax),
					Hc.Z * RandRange(Rng, G.RubbleChunkMin, G.RubbleChunkMax));
				Piece.StartCenter = Cell.Center + FVector(
					RandRange(Rng, -0.5, 0.5) * (Hc.X - Piece.HalfExtent.X),
					RandRange(Rng, -0.5, 0.5) * (Hc.Y - Piece.HalfExtent.Y),
					RandRange(Rng, -0.5, 0.5) * (Hc.Z - Piece.HalfExtent.Z));
				const double Angle = Rng.NextUnit() * 2.0 * PI;
				const double Radius = FMath::Sqrt(Rng.NextUnit()) * G.RubbleScatterM;
				const double Margin = FMath::Max(Piece.HalfExtent.X, Piece.HalfExtent.Y) + 0.5;
				const double X = FMath::Clamp(Cell.Center.X + FMath::Cos(Angle) * Radius, Margin, C.Size - Margin);
				const double Y = FMath::Clamp(Cell.Center.Y + FMath::Sin(Angle) * Radius, Margin, C.Size - Margin);
				Piece.FinalCenter = FVector(X, Y, L.HeightAt(X, Y) + Piece.HalfExtent.Z * 0.8);
				Piece.FinalRotation = FRotator(
					RandRange(Rng, -G.RubbleTiltDeg, G.RubbleTiltDeg),
					RandRange(Rng, 0.0, 360.0),
					RandRange(Rng, -G.RubbleTiltDeg, G.RubbleTiltDeg));
				Piece.DelayS = Rng.NextUnit() * G.CollapseStaggerS;
				const double Drop = FMath::Max(Piece.StartCenter.Z - Piece.FinalCenter.Z, 0.5);
				Piece.DurationS = FMath::Sqrt(2.0 * Drop / G.GravityMps2);
			}
		}
	}

	/** Places a building on rect R if the spot is free, dry, off roads and flat enough; adds its foundation (and rubble if cut). */
	bool PlaceBuildingAt(const FGenContext& C, FSVZoneLayout& L, FSVBuilding& Building, const FRect& R, ESVEdge CutEdge, uint64 BuildSeed, TArray<FRect>& Taken)
	{
		const FSVGenerationSettings& G = C.G;
		bool bOk = true;
		for (const FRect& Other : Taken)
		{
			bOk &= !R.Overlaps(Other, G.BuildingGapM);
		}
		for (const FRect& Keepout : C.Keepouts)
		{
			bOk &= !R.Overlaps(Keepout, 0.0);
		}
		if (!bOk)
		{
			return false;
		}
		// Ground under the part inside the zone: no road, no water, flat enough.
		double MinH = TNumericLimits<double>::Max();
		double MaxH = -TNumericLimits<double>::Max();
		const int32 I0 = FMath::Max(0, FMath::FloorToInt(R.X0 / C.Cell));
		const int32 I1 = FMath::Min(C.N - 1, FMath::CeilToInt(R.X1 / C.Cell));
		const int32 J0 = FMath::Max(0, FMath::FloorToInt(R.Y0 / C.Cell));
		const int32 J1 = FMath::Min(C.N - 1, FMath::CeilToInt(R.Y1 / C.Cell));
		for (int32 J = J0; J <= J1 && bOk; ++J)
		{
			for (int32 I = I0; I <= I1 && bOk; ++I)
			{
				const int32 Idx = I + J * C.N;
				bOk = !L.Road[Idx] && !L.IsWater(I, J);
				MinH = FMath::Min(MinH, double(L.Heights[Idx]));
				MaxH = FMath::Max(MaxH, double(L.Heights[Idx]));
			}
		}
		if (!bOk || MaxH - MinH > G.MaxBuildingSlopeM)
		{
			return false;
		}

		Building.Origin = FVector2D(R.X0, R.Y0);
		Building.BaseM = MaxH;
		BuildCells(C, Building, CutEdge);
		const int32 Index = L.Buildings.Add(MoveTemp(Building));
		Taken.Add(R);

		// Foundation slab down to the lowest ground under the building.
		const double FX0 = FMath::Max(R.X0, 0.0);
		const double FX1 = FMath::Min(R.X1, C.Size);
		const double FY0 = FMath::Max(R.Y0, 0.0);
		const double FY1 = FMath::Min(R.Y1, C.Size);
		const double Bottom = MinH - 0.5;
		FSVBox& Foundation = L.Props.AddDefaulted_GetRef();
		Foundation.Center = FVector((FX0 + FX1) * 0.5, (FY0 + FY1) * 0.5, (Bottom + MaxH) * 0.5);
		Foundation.HalfExtent = FVector((FX1 - FX0) * 0.5, (FY1 - FY0) * 0.5, (MaxH - Bottom) * 0.5);
		Foundation.Visual = FName(*FString::Printf(TEXT("building_%s"), *L.Buildings[Index].Material.ToString()));

		if (L.Buildings[Index].bCut)
		{
			BuildRubble(C, L, Index, BuildSeed);
		}
		return true;
	}

	/** Places buildings on plots (GAME_SPEC 4.3 steps 4-5). Returns building rectangles for later steps. */
	TArray<FRect> BuildBuildings(const FGenContext& C, FSVZoneLayout& L, uint64 BuildSeed, const FSVZoneGenParams& P)
	{
		const FSVGenerationSettings& G = C.G;
		const double SC = G.SupportCellM;
		FSVRandom Rng(BuildSeed);
		TArray<FRect> Taken;
		const int32 BaseCount = Rng.RangeInt(P.Buildings.Min, P.Buildings.Max);
		const int32 Count = C.Scaled(BaseCount);
		for (int32 B = 0; B < Count && !P.Materials.IsEmpty(); ++B)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				FSVBuilding Building;
				Building.SizeX = Rng.RangeInt(P.FootprintCells.Min, P.FootprintCells.Max);
				Building.SizeY = Rng.RangeInt(P.FootprintCells.Min, P.FootprintCells.Max);
				Building.Floors = Rng.RangeInt(P.Floors.Min, P.Floors.Max);
				Building.Material = P.Materials[Rng.RangeInt(0, P.Materials.Num() - 1)];
				// M6.7: the extra buildings of a large settlement stand in the middle, so none of them is cut.
				Building.bCut = Rng.NextUnit() < P.CutBuildingChance && B < BaseCount;
				const double W = Building.SizeX * SC;
				const double D = Building.SizeY * SC;
				ESVEdge CutEdge = ESVEdge::South;
				FRect R;
				if (Building.bCut)
				{
					CutEdge = ESVEdge(Rng.RangeInt(0, 3));
					const bool bAlongX = CutEdge == ESVEdge::South || CutEdge == ESVEdge::North;
					const int32 Perp = bAlongX ? Building.SizeY : Building.SizeX;
					const double AlongLen = bAlongX ? W : D;
					const double Space = C.Size - 2.0 * G.CornerMarginM - AlongLen;
					if (Perp < 2 || Space <= 0.0)
					{
						continue;
					}
					const int32 Out = Rng.RangeInt(1, Perp - 1);
					const double Along0 = FMath::RoundToDouble((G.CornerMarginM + Rng.NextUnit() * Space) / C.Cell) * C.Cell;
					const double Depth0 = -Out * SC;
					R = FRect::FromPoints(FromAlongDepth(CutEdge, Along0, Depth0, C.Size), FromAlongDepth(CutEdge, Along0 + AlongLen, Depth0 + Perp * SC, C.Size));
				}
				else
				{
					const double M = G.BuildingEdgeMarginM;
					if (C.Size - 2.0 * M - W <= 0.0 || C.Size - 2.0 * M - D <= 0.0)
					{
						continue;
					}
					if (!C.bLarge)
					{
						R.X0 = FMath::RoundToDouble((M + Rng.NextUnit() * (C.Size - 2.0 * M - W)) / C.Cell) * C.Cell;
						R.Y0 = FMath::RoundToDouble((M + Rng.NextUnit() * (C.Size - 2.0 * M - D)) / C.Cell) * C.Cell;
					}
					else
					{
						R.X0 = FMath::RoundToDouble((C.Settle.X0 + Rng.NextUnit() * (C.Settle.X1 - C.Settle.X0 - W)) / C.Cell) * C.Cell;
						R.Y0 = FMath::RoundToDouble((C.Settle.Y0 + Rng.NextUnit() * (C.Settle.Y1 - C.Settle.Y0 - D)) / C.Cell) * C.Cell;
					}
					R.X1 = R.X0 + W;
					R.Y1 = R.Y0 + D;
				}

				if (PlaceBuildingAt(C, L, Building, R, CutEdge, BuildSeed, Taken))
				{
					break;
				}
			}
		}
		return Taken;
	}

	bool InAnyRect(const TArray<FRect>& Rects, double X, double Y, double Pad)
	{
		for (const FRect& R : Rects)
		{
			if (R.Contains(X, Y, Pad))
			{
				return true;
			}
		}
		return false;
	}

	/** Trees, vehicles and crates (GAME_SPEC 4.3 step 6). */
	void BuildProps(const FGenContext& C, FSVZoneLayout& L, uint64 PropSeed, const FSVZoneGenParams& P, const TArray<FRect>& Buildings, const TArray<FSegment>& Roads)
	{
		const FSVGenerationSettings& G = C.G;
		FSVRandom Rng(PropSeed);

		const int32 Trees = C.Scaled(Rng.RangeInt(P.Trees.Min, P.Trees.Max));
		// M6.7: in a large zone the settlement's own trees, props and features stay in its square.
		const int32 SI0 = C.bLarge ? FMath::Max(1, FMath::CeilToInt(C.Settle.X0 / C.Cell)) : 1;
		const int32 SI1 = C.bLarge ? FMath::Min(C.N - 2, FMath::FloorToInt(C.Settle.X1 / C.Cell)) : C.N - 2;
		const int32 SJ0 = C.bLarge ? FMath::Max(1, FMath::CeilToInt(C.Settle.Y0 / C.Cell)) : 1;
		const int32 SJ1 = C.bLarge ? FMath::Min(C.N - 2, FMath::FloorToInt(C.Settle.Y1 / C.Cell)) : C.N - 2;
		TArray<FVector2D> TreeSpots;
		for (int32 T = 0; T < Trees; ++T)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				const int32 I = Rng.RangeInt(SI0, SI1);
				const int32 J = Rng.RangeInt(SJ0, SJ1);
				const double X = (I + Rng.NextUnit() - 0.5) * C.Cell;
				const double Y = (J + Rng.NextUnit() - 0.5) * C.Cell;
				const double Height = Rng.RangeInt(G.TreeHeightM.Min, G.TreeHeightM.Max) + Rng.NextUnit();
				if (L.Road[I + J * C.N] || L.IsWater(I, J) || InAnyRect(Buildings, X, Y, 1.0) || C.InKeepout(X, Y))
				{
					continue;
				}
				bool bSpaced = true;
				for (const FVector2D& Other : TreeSpots)
				{
					bSpaced &= FVector2D::Distance(Other, FVector2D(X, Y)) >= G.TreeSpacingM;
				}
				if (!bSpaced)
				{
					continue;
				}
				TreeSpots.Add(FVector2D(X, Y));
				FSVBox& Tree = L.Props.AddDefaulted_GetRef();
				Tree.Center = FVector(X, Y, L.HeightAt(X, Y) + Height * 0.5 - 0.3);
				Tree.HalfExtent = FVector(G.TreeRadiusM, G.TreeRadiusM, Height * 0.5);
				Tree.Visual = TEXT("prop_tree");
				break;
			}
		}

		const int32 Props = C.Scaled(Rng.RangeInt(P.Props.Min, P.Props.Max));
		for (int32 K = 0; K < Props; ++K)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				FSVBox Box;
				const bool bVehicle = !Roads.IsEmpty() && Rng.NextUnit() < P.VehicleShare;
				if (bVehicle)
				{
					const FSegment& Road = Roads[Rng.RangeInt(0, Roads.Num() - 1)];
					const FVector2D Dir = (Road.B - Road.A).GetSafeNormal();
					const double Side = RandRange(Rng, -1.0, 1.0) * FMath::Max(0.0, G.RoadWidthM * 0.5 - G.VehicleSizeM.X * 0.5);
					const FVector2D At = FMath::Lerp(Road.A, Road.B, Rng.NextUnit()) + FVector2D(-Dir.Y, Dir.X) * Side;
					Box.HalfExtent = G.VehicleSizeM * 0.5;
					Box.Rotation = FRotator(0.0, FMath::RadiansToDegrees(FMath::Atan2(Dir.Y, Dir.X)) + 90.0 + RandRange(Rng, -20.0, 20.0), 0.0);
					Box.Center = FVector(At.X, At.Y, 0.0);
					Box.Visual = TEXT("prop_vehicle");
				}
				else
				{
					const double Half = G.CrateSizeM * 0.5;
					Box.HalfExtent = FVector(Half);
					Box.Rotation = FRotator(0.0, RandRange(Rng, 0.0, 90.0), 0.0);
					Box.Visual = TEXT("prop_crate");
					if (!Buildings.IsEmpty())
					{
						// Against a random wall, just outside it.
						const FRect& R = Buildings[Rng.RangeInt(0, Buildings.Num() - 1)];
						const int32 Side = Rng.RangeInt(0, 3);
						const double T = Rng.NextUnit();
						const double Out = Half + RandRange(Rng, 0.5, 1.5);
						const FVector2D At = Side == 0 ? FVector2D(FMath::Lerp(R.X0, R.X1, T), R.Y0 - Out)
							: Side == 1 ? FVector2D(FMath::Lerp(R.X0, R.X1, T), R.Y1 + Out)
							: Side == 2 ? FVector2D(R.X0 - Out, FMath::Lerp(R.Y0, R.Y1, T))
							: FVector2D(R.X1 + Out, FMath::Lerp(R.Y0, R.Y1, T));
						Box.Center = FVector(At.X, At.Y, 0.0);
					}
					else if (!C.bLarge)
					{
						Box.Center = FVector(RandRange(Rng, 2.0, C.Size - 2.0), RandRange(Rng, 2.0, C.Size - 2.0), 0.0);
					}
					else
					{
						Box.Center = FVector(RandRange(Rng, C.Settle.X0, C.Settle.X1), RandRange(Rng, C.Settle.Y0, C.Settle.Y1), 0.0);
					}
				}
				const double X = Box.Center.X;
				const double Y = Box.Center.Y;
				const int32 Idx = C.NearestVertex(X, Y);
				if (X < 1.0 || Y < 1.0 || X > C.Size - 1.0 || Y > C.Size - 1.0 || C.InKeepout(X, Y, 2.0)
					|| InAnyRect(Buildings, X, Y, 0.0) || L.IsWater(Idx % C.N, Idx / C.N))
				{
					continue;
				}
				Box.Center.Z = L.HeightAt(X, Y) + Box.HalfExtent.Z;
				// M6.5: vehicles are real (the server spawns a car or motorbike on each spot), so a spot is not a prop.
				(bVehicle ? L.VehicleSpots : L.Props).Add(Box);
				break;
			}
		}

		// M6.2 type character (GAME_SPEC 3.2 notes). A separate stream, so types without features keep their old layouts.
		FSVRandom FeatureRng(PropSeed ^ 0xFEA7u);
		auto Clear = [&](double X, double Y, double HalfX, double HalfY, double Pad)
		{
			for (double DX : { -HalfX, 0.0, HalfX })
			{
				for (double DY : { -HalfY, 0.0, HalfY })
				{
					const double PX = X + DX;
					const double PY = Y + DY;
					if (PX < 2.0 || PY < 2.0 || PX > C.Size - 2.0 || PY > C.Size - 2.0 || C.InKeepout(PX, PY, Pad) || InAnyRect(Buildings, PX, PY, Pad))
					{
						return false;
					}
					const int32 Idx = C.NearestVertex(PX, PY);
					if (L.Road[Idx] || L.IsWater(Idx % C.N, Idx / C.N))
					{
						return false;
					}
				}
			}
			return true;
		};
		// Rural farms: flat crop fields, walked over (they do not block).
		const int32 Fields = P.Fields.Max > 0 ? C.Scaled(FeatureRng.RangeInt(P.Fields.Min, P.Fields.Max)) : 0;
		for (int32 K = 0; K < Fields; ++K)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				const double W = FeatureRng.RangeInt(G.FieldSizeM.Min, G.FieldSizeM.Max);
				const double H = FeatureRng.RangeInt(G.FieldSizeM.Min, G.FieldSizeM.Max);
				const double X = RandRange(FeatureRng, W, C.Size - W);
				const double Y = RandRange(FeatureRng, H, C.Size - H);
				if (!Clear(X, Y, W * 0.5, H * 0.5, 1.0))
				{
					continue;
				}
				FSVBox& Field = L.Props.AddDefaulted_GetRef();
				Field.HalfExtent = FVector(W * 0.5, H * 0.5, 0.08);
				Field.Center = FVector(X, Y, L.HeightAt(X, Y) + 0.02);
				Field.Visual = TEXT("prop_field");
				Field.bBlocking = false;
				break;
			}
		}
		// Industrial fuel: storage tanks.
		const int32 Tanks = P.Tanks.Max > 0 ? C.Scaled(FeatureRng.RangeInt(P.Tanks.Min, P.Tanks.Max)) : 0;
		for (int32 K = 0; K < Tanks; ++K)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				const double R = G.TankDiameterM * 0.5;
				const double X = C.bLarge ? RandRange(FeatureRng, C.Settle.X0 + R, C.Settle.X1 - R) : RandRange(FeatureRng, R + 2.0, C.Size - R - 2.0);
				const double Y = C.bLarge ? RandRange(FeatureRng, C.Settle.Y0 + R, C.Settle.Y1 - R) : RandRange(FeatureRng, R + 2.0, C.Size - R - 2.0);
				if (!Clear(X, Y, R, R, 2.0))
				{
					continue;
				}
				FSVBox& Tank = L.Props.AddDefaulted_GetRef();
				Tank.HalfExtent = FVector(R, R, G.TankHeightM * 0.5);
				Tank.Center = FVector(X, Y, L.HeightAt(X, Y) + G.TankHeightM * 0.5 - 0.2);
				Tank.Visual = TEXT("prop_tank");
				break;
			}
		}
		// Military: a fence round the base, open where roads cross it and every fence_gate_every_m.
		if (P.bPerimeterFence && G.FenceInsetM > 0.0 && C.Size > G.FenceInsetM * 2.0 + G.FenceGateEveryM)
		{
			// M6.7: in a large zone the fence goes round the base in the middle.
			const double Lo = C.bLarge ? C.Settle.X0 - 10.0 : G.FenceInsetM;
			const double Hi = C.bLarge ? C.Settle.X1 + 10.0 : C.Size - G.FenceInsetM;
			const double Step = 2.0;
			for (int32 Side = 0; Side < 4; ++Side)
			{
				const bool bAlongX = Side < 2;
				const double Fixed = (Side % 2 == 0) ? Lo : Hi;
				double RunStart = -1.0;
				auto Flush = [&](double End)
				{
					if (RunStart >= 0.0 && End - RunStart >= Step)
					{
						const double Mid = (RunStart + End) * 0.5;
						const double X = bAlongX ? Mid : Fixed;
						const double Y = bAlongX ? Fixed : Mid;
						FSVBox& Fence = L.Props.AddDefaulted_GetRef();
						Fence.HalfExtent = bAlongX ? FVector((End - RunStart) * 0.5, G.FenceThicknessM * 0.5, G.FenceHeightM * 0.5)
							: FVector(G.FenceThicknessM * 0.5, (End - RunStart) * 0.5, G.FenceHeightM * 0.5);
						Fence.Center = FVector(X, Y, L.HeightAt(X, Y) + G.FenceHeightM * 0.5 - 0.3);
						Fence.Visual = TEXT("prop_fence");
					}
					RunStart = -1.0;
				};
				for (double T = Lo; T < Hi; T += Step)
				{
					const double X = bAlongX ? T : Fixed;
					const double Y = bAlongX ? Fixed : T;
					const int32 Idx = C.NearestVertex(X, Y);
					const double Along = T - Lo;
					const bool bGate = FMath::Fmod(Along, G.FenceGateEveryM) < G.FenceGateM;
					const bool bOpen = bGate || L.Road[Idx] || L.IsWater(Idx % C.N, Idx / C.N) || InAnyRect(Buildings, X, Y, 1.0) || C.InKeepout(X, Y, 1.0);
					// Long runs are cut into pieces of at most 12 m (a fence on uneven ground follows it piece by piece).
					if (bOpen)
					{
						Flush(T);
					}
					else if (RunStart < 0.0)
					{
						RunStart = T;
					}
					else if (T + Step - RunStart > 12.0)
					{
						Flush(T + Step);
					}
				}
				Flush(Hi);
			}
		}

		// M6.5 gas stations: a pump island beside a road (pumps block; the boxes near them come with the server content).
		// Own stream, so the layouts above stay as they were.
		FSVRandom FuelRng(PropSeed ^ 0xF0E1u);
		const int32 Stations = (P.FuelStations.Max > 0 && !Roads.IsEmpty())
			? FuelRng.RangeInt(P.FuelStations.Min, P.FuelStations.Max) * (C.bLarge ? FMath::RoundToInt(FMath::Sqrt(C.Scale)) : 1) : 0;
		for (int32 K = 0; K < Stations; ++K)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				const FSegment& Road = Roads[FuelRng.RangeInt(0, Roads.Num() - 1)];
				const FVector2D Dir = (Road.B - Road.A).GetSafeNormal();
				const FVector2D Away = FVector2D(-Dir.Y, Dir.X) * (FuelRng.NextUnit() < 0.5 ? -1.0 : 1.0);
				const FVector2D At = FMath::Lerp(Road.A, Road.B, RandRange(FuelRng, 0.2, 0.8)) + Away * (G.RoadWidthM * 0.5 + 5.0);
				if (!Clear(At.X, At.Y, 4.0, 4.0, 1.0)
					|| L.FuelStations.ContainsByPredicate([&At](const FSVBox& S) { return FVector2D::Distance(FVector2D(S.Center), At) < 30.0; }))
				{
					continue;
				}
				// X along the road, Y away from it.
				const FRotator Facing(0.0, FMath::RadiansToDegrees(FMath::Atan2(Dir.Y, Dir.X)), 0.0);
				FSVBox& Station = L.FuelStations.AddDefaulted_GetRef();
				Station.Center = FVector(At.X, At.Y, L.HeightAt(At.X, At.Y));
				Station.HalfExtent = FVector(4.0, 4.0, 1.0);
				Station.Rotation = Facing;
				Station.Visual = TEXT("fuel_station");
				// Rotation's Y axis must point away from the road.
				const FVector2D YAxis(FRotationMatrix(Facing).GetUnitAxis(EAxis::Y));
				if (FVector2D::DotProduct(YAxis, Away) < 0.0)
				{
					Station.Rotation.Yaw += 180.0;
				}
				for (const double Along : { -2.5, 2.5 })
				{
					const FVector2D PumpAt = At + Dir * Along;
					FSVBox& Pump = L.Props.AddDefaulted_GetRef();
					Pump.HalfExtent = FVector(0.35, 0.25, 0.85);
					Pump.Rotation = Facing;
					Pump.Center = FVector(PumpAt.X, PumpAt.Y, L.HeightAt(PumpAt.X, PumpAt.Y) + Pump.HalfExtent.Z);
					Pump.Visual = TEXT("prop_fuel_pump");
				}
				break;
			}
		}
	}

	/**
	 * M6.7 countryside round a large zone's settlement: farmhouses, trees, fields and crates, by area (owner ruling).
	 * Its own stream, so the settlement is the same with or without it. Returns the farmhouse rectangles.
	 */
	TArray<FRect> BuildOutskirts(const FGenContext& C, FSVZoneLayout& L, uint64 Seed, const FSVZoneGenParams& P, TArray<FRect>& Taken)
	{
		TArray<FRect> Farms;
		if (!C.bLarge)
		{
			return Farms;
		}
		const FSVGenerationSettings& G = C.G;
		const double Km2 = C.OutskirtKm2();
		const double SettleGap = 20.0;
		FSVRandom Rng(Seed);
		auto Open = [&](double X, double Y, double Pad)
		{
			if (X < 2.0 || Y < 2.0 || X > C.Size - 2.0 || Y > C.Size - 2.0 || C.InSettlement(X, Y, SettleGap) || C.InKeepout(X, Y, Pad) || InAnyRect(Taken, X, Y, Pad))
			{
				return false;
			}
			const int32 Idx = C.NearestVertex(X, Y);
			return !L.Road[Idx] && !L.IsWater(Idx % C.N, Idx / C.N);
		};

		// Farmhouses: small, whole (never cut), wood or brick.
		static const FName FarmMaterials[] = { TEXT("wood"), TEXT("brick") };
		const int32 Houses = FMath::RoundToInt(P.FarmhousesPerKm2 * Km2);
		const double SC = G.SupportCellM;
		for (int32 K = 0; K < Houses; ++K)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				FSVBuilding Building;
				Building.SizeX = Rng.RangeInt(2, 3);
				Building.SizeY = Rng.RangeInt(2, 3);
				Building.Floors = Rng.RangeInt(1, 2);
				Building.Material = FarmMaterials[Rng.RangeInt(0, 1)];
				Building.bCut = false;
				const double W = Building.SizeX * SC;
				const double D = Building.SizeY * SC;
				const double M = G.CornerMarginM;
				FRect R;
				R.X0 = FMath::RoundToDouble((M + Rng.NextUnit() * (C.Size - 2.0 * M - W)) / C.Cell) * C.Cell;
				R.Y0 = FMath::RoundToDouble((M + Rng.NextUnit() * (C.Size - 2.0 * M - D)) / C.Cell) * C.Cell;
				R.X1 = R.X0 + W;
				R.Y1 = R.Y0 + D;
				if (C.Settle.Overlaps(R, SettleGap))
				{
					continue;
				}
				if (PlaceBuildingAt(C, L, Building, R, ESVEdge::South, Seed, Taken))
				{
					Farms.Add(R);
					break;
				}
			}
		}

		// Trees, spaced apart (a grid of buckets keeps the spacing check cheap with hundreds of trees).
		TMap<FIntPoint, TArray<FVector2D>> Buckets;
		const double Bucket = FMath::Max(G.TreeSpacingM, 1.0);
		auto Spaced = [&](const FVector2D& At)
		{
			const FIntPoint B(FMath::FloorToInt(At.X / Bucket), FMath::FloorToInt(At.Y / Bucket));
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					if (const TArray<FVector2D>* Near = Buckets.Find(B + FIntPoint(DX, DY)))
					{
						for (const FVector2D& Other : *Near)
						{
							if (FVector2D::Distance(Other, At) < G.TreeSpacingM)
							{
								return false;
							}
						}
					}
				}
			}
			return true;
		};
		const int32 Trees = FMath::RoundToInt(P.OutskirtTreesPerKm2 * Km2);
		for (int32 T = 0; T < Trees; ++T)
		{
			for (int32 Try = 0; Try < 8; ++Try)
			{
				const FVector2D At(RandRange(Rng, 2.0, C.Size - 2.0), RandRange(Rng, 2.0, C.Size - 2.0));
				const double Height = Rng.RangeInt(G.TreeHeightM.Min, G.TreeHeightM.Max) + Rng.NextUnit();
				if (!Open(At.X, At.Y, 1.0) || !Spaced(At))
				{
					continue;
				}
				Buckets.FindOrAdd(FIntPoint(FMath::FloorToInt(At.X / Bucket), FMath::FloorToInt(At.Y / Bucket))).Add(At);
				FSVBox& Tree = L.Props.AddDefaulted_GetRef();
				Tree.Center = FVector(At.X, At.Y, L.HeightAt(At.X, At.Y) + Height * 0.5 - 0.3);
				Tree.HalfExtent = FVector(G.TreeRadiusM, G.TreeRadiusM, Height * 0.5);
				Tree.Visual = TEXT("prop_tree");
				break;
			}
		}

		// Crop fields (walked over).
		const int32 Fields = FMath::RoundToInt(P.OutskirtFieldsPerKm2 * Km2);
		for (int32 K = 0; K < Fields; ++K)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				const double W = Rng.RangeInt(G.FieldSizeM.Min, G.FieldSizeM.Max) * 1.5;
				const double H = Rng.RangeInt(G.FieldSizeM.Min, G.FieldSizeM.Max) * 1.5;
				const double X = RandRange(Rng, W, C.Size - W);
				const double Y = RandRange(Rng, H, C.Size - H);
				bool bClear = true;
				for (double DX : { -W * 0.5, 0.0, W * 0.5 })
				{
					for (double DY : { -H * 0.5, 0.0, H * 0.5 })
					{
						bClear &= Open(X + DX, Y + DY, 1.0);
					}
				}
				if (!bClear)
				{
					continue;
				}
				FSVBox& Field = L.Props.AddDefaulted_GetRef();
				Field.HalfExtent = FVector(W * 0.5, H * 0.5, 0.08);
				Field.Center = FVector(X, Y, L.HeightAt(X, Y) + 0.02);
				Field.Visual = TEXT("prop_field");
				Field.bBlocking = false;
				break;
			}
		}

		// Crates: against a farmhouse wall, or out in the open.
		const int32 Crates = FMath::RoundToInt(P.OutskirtPropsPerKm2 * Km2);
		for (int32 K = 0; K < Crates; ++K)
		{
			for (int32 Try = 0; Try < G.PlacementTries; ++Try)
			{
				const double Half = G.CrateSizeM * 0.5;
				FVector2D At(RandRange(Rng, 2.0, C.Size - 2.0), RandRange(Rng, 2.0, C.Size - 2.0));
				if (!Farms.IsEmpty() && Rng.NextUnit() < 0.5)
				{
					const FRect& R = Farms[Rng.RangeInt(0, Farms.Num() - 1)];
					const double Tt = Rng.NextUnit();
					const double Out = Half + RandRange(Rng, 0.5, 1.5);
					At = FVector2D(FMath::Lerp(R.X0, R.X1, Tt), Rng.NextUnit() < 0.5 ? R.Y0 - Out : R.Y1 + Out);
				}
				if (!Open(At.X, At.Y, 0.0))
				{
					continue;
				}
				FSVBox& Box = L.Props.AddDefaulted_GetRef();
				Box.HalfExtent = FVector(Half);
				Box.Rotation = FRotator(0.0, RandRange(Rng, 0.0, 90.0), 0.0);
				Box.Center = FVector(At.X, At.Y, L.HeightAt(At.X, At.Y) + Half);
				Box.Visual = TEXT("prop_crate");
				break;
			}
		}
		return Farms;
	}

	bool NearReachable(const FGenContext& C, const FSVZoneLayout& L, const FVector& At)
	{
		const int32 I = FMath::Clamp(FMath::RoundToInt(At.X / C.Cell), 0, C.N - 1);
		const int32 J = FMath::Clamp(FMath::RoundToInt(At.Y / C.Cell), 0, C.N - 1);
		for (int32 DJ = -1; DJ <= 1; ++DJ)
		{
			for (int32 DI = -1; DI <= 1; ++DI)
			{
				const int32 X = I + DI;
				const int32 Y = J + DJ;
				if (X >= 0 && Y >= 0 && X < C.N && Y < C.N && L.Reachable[X + Y * C.N])
				{
					return true;
				}
			}
		}
		return false;
	}

	/** Loot and spawn points from the secret seed; server only (GAME_SPEC 4.3 steps 7-8, 10). */
	void BuildServerContent(const FGenContext& C, FSVZoneLayout& L, uint64 AttemptSeed, const FSVZoneTypeDef& Type, const TArray<FRect>& Buildings, const TArray<FRect>& Farms)
	{
		const FSVZoneGenParams& P = Type.Gen;
		const uint64 Secret = Seed::Combine(AttemptSeed, C.Req.SecretSeed);
		FSVRandom Loot(Seed::StreamSeed(Secret, EStream::Loot));
		const int32 Containers = C.Scaled(Loot.RangeInt(P.LootContainers.Min, P.LootContainers.Max));
		for (int32 K = 0; K < Containers; ++K)
		{
			FVector2D At;
			if (!Buildings.IsEmpty() && Loot.NextUnit() < 0.6)
			{
				const FRect& R = Buildings[Loot.RangeInt(0, Buildings.Num() - 1)];
				const double T = Loot.NextUnit();
				const double Out = 1.5;
				switch (Loot.RangeInt(0, 3))
				{
				case 0: At = FVector2D(FMath::Lerp(R.X0, R.X1, T), R.Y0 - Out); break;
				case 1: At = FVector2D(FMath::Lerp(R.X0, R.X1, T), R.Y1 + Out); break;
				case 2: At = FVector2D(R.X0 - Out, FMath::Lerp(R.Y0, R.Y1, T)); break;
				default: At = FVector2D(R.X1 + Out, FMath::Lerp(R.Y0, R.Y1, T)); break;
				}
			}
			else if (!C.bLarge)
			{
				At = FVector2D(RandRange(Loot, 2.0, C.Size - 2.0), RandRange(Loot, 2.0, C.Size - 2.0));
			}
			else
			{
				At = FVector2D(RandRange(Loot, C.Settle.X0, C.Settle.X1), RandRange(Loot, C.Settle.Y0, C.Settle.Y1));
			}
			At.X = FMath::Clamp(At.X, 1.0, C.Size - 1.0);
			At.Y = FMath::Clamp(At.Y, 1.0, C.Size - 1.0);
			L.LootContainers.Add({ FVector(At.X, At.Y, L.HeightAt(At.X, At.Y)), TEXT("loot_container") });
		}
		// M6.7 countryside loot: beside farmhouses, or out in the open (own stream).
		if (C.bLarge)
		{
			FSVRandom Out(Seed::Combine(Seed::StreamSeed(Secret, EStream::Loot), 0x0757u));
			const int32 Count = FMath::RoundToInt(P.OutskirtLootPerKm2 * C.OutskirtKm2());
			for (int32 K = 0; K < Count; ++K)
			{
				FVector2D At;
				if (!Farms.IsEmpty() && Out.NextUnit() < 0.6)
				{
					const FRect& R = Farms[Out.RangeInt(0, Farms.Num() - 1)];
					At = FVector2D(FMath::Lerp(R.X0, R.X1, Out.NextUnit()), Out.NextUnit() < 0.5 ? R.Y0 - 1.5 : R.Y1 + 1.5);
				}
				else
				{
					At = FVector2D(RandRange(Out, 2.0, C.Size - 2.0), RandRange(Out, 2.0, C.Size - 2.0));
					if (C.InSettlement(At.X, At.Y))
					{
						continue;
					}
				}
				At.X = FMath::Clamp(At.X, 1.0, C.Size - 1.0);
				At.Y = FMath::Clamp(At.Y, 1.0, C.Size - 1.0);
				L.LootContainers.Add({ FVector(At.X, At.Y, L.HeightAt(At.X, At.Y)), TEXT("loot_container") });
			}
		}
		// M6.5: two boxes behind each gas station's pumps (their own loot table: fuel cans and hand pumps).
		for (const FSVBox& Station : L.FuelStations)
		{
			const FRotationMatrix M(Station.Rotation);
			for (const double Along : { -1.5, 1.5 })
			{
				const FVector At = Station.Center + M.GetUnitAxis(EAxis::Y) * 2.5 + M.GetUnitAxis(EAxis::X) * Along;
				L.LootContainers.Add({ FVector(At.X, At.Y, L.HeightAt(At.X, At.Y)), TEXT("fuel_station") });
			}
		}

		FSVRandom Spawns(Seed::StreamSeed(Secret, EStream::Spawns));
		const double Km = C.Size / 1000.0;
		const int32 Count = FMath::RoundToInt(Type.PopulationAt1000m * Km * Km);
		for (int32 K = 0; K < Count; ++K)
		{
			const bool bAnimal = Spawns.NextUnit() < P.AnimalShare;
			// M6.7: in a large zone most people live in the settlement; animals roam anywhere.
			const bool bInTown = C.bLarge && !bAnimal && Spawns.NextUnit() < C.G.SettlementPopulationShare;
			for (int32 Try = 0; Try < C.G.PlacementTries; ++Try)
			{
				const int32 Idx = bInTown
					? Spawns.RangeInt(FMath::CeilToInt(C.Settle.X0 / C.Cell), FMath::FloorToInt(C.Settle.X1 / C.Cell))
						+ Spawns.RangeInt(FMath::CeilToInt(C.Settle.Y0 / C.Cell), FMath::FloorToInt(C.Settle.Y1 / C.Cell)) * C.N
					: Spawns.RangeInt(0, C.N * C.N - 1);
				if (L.Reachable[Idx] && !L.IsWater(Idx % C.N, Idx / C.N))
				{
					const double X = (Idx % C.N) * C.Cell;
					const double Y = (Idx / C.N) * C.Cell;
					L.SpawnPoints.Add({ FVector(X, Y, L.Heights[Idx]), bAnimal ? FName(TEXT("animal")) : FName(TEXT("person")) });
					break;
				}
			}
		}
	}

	EFail RunAttempt(const FGenContext& C, const FSVZoneTypeDef& Type, uint64 ZoneSeed, int32 Attempt, FSVZoneLayout& L, FString& OutWhy)
	{
		const double Start = FPlatformTime::Seconds();
		const FSVZoneGenParams& P = Type.Gen;
		const uint64 AttemptSeed = Seed::Combine(ZoneSeed, uint64(Attempt));
		const bool bForced = C.Req.ForceFail != ESVForceFail::None && Attempt < C.Req.ForceFailAttempts;

		FSVRandom TerrainRng(Seed::StreamSeed(AttemptSeed, EStream::Terrain));
		BuildTerrain(C, L, TerrainRng.NextU64(), P.TerrainBroadM, P.TerrainDetailM);
		AddWater(C, L, TerrainRng, P.WaterChance);
		if (bForced && C.Req.ForceFail == ESVForceFail::Ground)
		{
			OutWhy = TEXT("forced ground failure");
			return EFail::Ground;
		}
		if (!ValidateGround(C, L, OutWhy))
		{
			return EFail::Ground;
		}

		FSVRandom RoadRng(Seed::StreamSeed(AttemptSeed, EStream::Roads));
		const TArray<FSegment> Roads = BuildRoads(C, L, RoadRng, P);
		const TArray<FRect> Buildings = BuildBuildings(C, L, Seed::StreamSeed(AttemptSeed, EStream::Buildings), P);
		BuildProps(C, L, Seed::StreamSeed(AttemptSeed, EStream::Props), P, Buildings, Roads);
		TArray<FRect> Taken = Buildings;
		const TArray<FRect> Farms = BuildOutskirts(C, L, Seed::Combine(Seed::StreamSeed(AttemptSeed, EStream::Props), 0x0757u), P, Taken);

		const TArray<uint8> Blocked = BuildBlocked(C, L);
		L.Reachable = Flood(L, Blocked, C.CrossingVertex(L.Crossings[0]), MaxStep(C));
		if (!CrossingsConnected(C, L, L.Reachable, OutWhy))
		{
			return EFail::Content;
		}
		if (L.Buildings.Num() < P.Buildings.Min)
		{
			OutWhy = FString::Printf(TEXT("placed %d buildings, need %d"), L.Buildings.Num(), P.Buildings.Min);
			return EFail::Content;
		}
		if (C.Req.bServerContent)
		{
			BuildServerContent(C, L, AttemptSeed, Type, Buildings, Farms);
			int32 Reached = 0;
			for (const FSVMarker& Marker : L.LootContainers)
			{
				Reached += NearReachable(C, L, Marker.Location) ? 1 : 0;
			}
			if (!L.LootContainers.IsEmpty() && Reached < C.G.LootReachableFraction * L.LootContainers.Num())
			{
				OutWhy = FString::Printf(TEXT("only %d of %d loot containers reachable"), Reached, L.LootContainers.Num());
				return EFail::Content;
			}
		}
		if (bForced && C.Req.ForceFail == ESVForceFail::Buildings)
		{
			OutWhy = TEXT("forced building failure");
			return EFail::Content;
		}
		if (FPlatformTime::Seconds() - Start > C.G.TimeBudgetS)
		{
			OutWhy = TEXT("over the time budget");
			return EFail::Content;
		}
		if (L.ApproxBytes() > int64(C.G.MemoryBudgetMB * 1024.0 * 1024.0))
		{
			OutWhy = TEXT("over the memory budget");
			return EFail::Content;
		}
		return EFail::None;
	}

	/** Minimal generator for Grey and Black Zones: gentle ground that still meets every border rule (GAME_SPEC 4.6). */
	void BuildDeadZone(const FGenContext& C, FSVZoneLayout& L, EDeadZone Kind, uint64 ZoneSeed)
	{
		const FSVGenerationSettings& G = C.G;
		L.DeadZone = Kind;
		L.Attempt = INDEX_NONE;
		L.Buildings.Reset();
		L.Rubble.Reset();
		L.Props.Reset();
		L.VehicleSpots.Reset();
		L.FuelStations.Reset();
		L.LootContainers.Reset();
		L.SpawnPoints.Reset();
		const uint64 DeadSeed = Seed::Combine(ZoneSeed, 0xDEADull);
		BuildTerrain(C, L, Seed::StreamSeed(DeadSeed, EStream::Terrain), G.DeadZoneNoiseM, G.DeadZoneNoiseM * 0.5);
		if (Kind == EDeadZone::Grey)
		{
			// Bleached remains of what was here; cosmetic, players walk through them.
			FSVRandom Rng(Seed::StreamSeed(DeadSeed, EStream::Props));
			for (int32 K = 0; K < G.DeadZoneShapes; ++K)
			{
				const double X = RandRange(Rng, 4.0, C.Size - 4.0);
				const double Y = RandRange(Rng, 4.0, C.Size - 4.0);
				FSVBox& Box = L.Props.AddDefaulted_GetRef();
				Box.HalfExtent = FVector(
					RandRange(Rng, G.DeadZoneShapeSizeM.Min, G.DeadZoneShapeSizeM.Max),
					RandRange(Rng, G.DeadZoneShapeSizeM.Min, G.DeadZoneShapeSizeM.Max),
					RandRange(Rng, G.DeadZoneShapeSizeM.Min, G.DeadZoneShapeSizeM.Max)) * 0.5;
				Box.Rotation = FRotator(RandRange(Rng, -10.0, 10.0), RandRange(Rng, 0.0, 360.0), RandRange(Rng, -10.0, 10.0));
				Box.Center = FVector(X, Y, L.HeightAt(X, Y) + Box.HalfExtent.Z * 0.5);
				Box.Visual = TEXT("prop_remains");
				Box.bBlocking = false;
			}
		}
		TArray<uint8> Open;
		Open.SetNumZeroed(C.N * C.N);
		L.Reachable = Flood(L, Open, C.CrossingVertex(L.Crossings[0]), MaxStep(C));
	}

	void HashLayout(FSVZoneLayout& L)
	{
		FHasher H;
		H.Add(uint64(L.GeneratorVersion));
		H.Add(uint64(uint32(L.Coord.X)));
		H.Add(uint64(uint32(L.Coord.Y)));
		H.Add(uint64(uint32(L.Generation)));
		H.Add(uint64(uint32(L.Attempt)));
		H.Add(uint64(L.DeadZone));
		H.AddName(L.ProfileType);
		for (const float Height : L.Heights)
		{
			H.AddD(Height);
		}
		for (const uint8 Bit : L.Road)
		{
			H.Add(Bit);
		}
		H.Add(L.bHasWater ? 1 : 0);
		H.AddD(L.WaterLevelM);
		for (const FSVCrossing& Crossing : L.Crossings)
		{
			H.Add(uint64(Crossing.Edge));
			H.AddD(Crossing.CenterM);
			H.AddD(Crossing.WidthM);
			H.AddD(Crossing.HeightM);
		}
		for (const FSVBuilding& Building : L.Buildings)
		{
			H.AddName(Building.Material);
			H.AddD(Building.Origin.X);
			H.AddD(Building.Origin.Y);
			H.AddD(Building.BaseM);
			H.Add(uint64(Building.SizeX));
			H.Add(uint64(Building.SizeY));
			H.Add(uint64(Building.Floors));
			H.Add(Building.bCut ? 1 : 0);
			for (const FSVBuildingCell& Cell : Building.Cells)
			{
				H.Add(uint64(uint32(Cell.Cell.X)) | (uint64(uint32(Cell.Cell.Y)) << 20) | (uint64(uint32(Cell.Cell.Z)) << 40));
				H.Add(Cell.bStanding ? 1 : 0);
			}
		}
		for (const FSVRubblePiece& Piece : L.Rubble)
		{
			H.AddV(Piece.StartCenter);
			H.AddV(Piece.FinalCenter);
			H.AddV(Piece.HalfExtent);
			H.AddR(Piece.FinalRotation);
			H.AddD(Piece.DelayS);
			H.AddD(Piece.DurationS);
		}
		for (const FSVBox& Box : L.Props)
		{
			H.AddV(Box.Center);
			H.AddV(Box.HalfExtent);
			H.AddR(Box.Rotation);
			H.AddName(Box.Visual);
			H.Add(Box.bBlocking ? 1 : 0);
		}
		L.VisualHash = H.H;
		// M6.5: vehicle spots and gas stations are only used by the server (vehicles and station fuel are replicated actors).
		for (const FSVBox& Box : L.VehicleSpots)
		{
			H.AddV(Box.Center);
			H.AddR(Box.Rotation);
		}
		for (const FSVBox& Box : L.FuelStations)
		{
			H.AddV(Box.Center);
			H.AddR(Box.Rotation);
		}
		for (const FSVMarker& Marker : L.LootContainers)
		{
			H.AddV(Marker.Location);
			H.AddName(Marker.Kind);
		}
		for (const FSVMarker& Marker : L.SpawnPoints)
		{
			H.AddV(Marker.Location);
			H.AddName(Marker.Kind);
		}
		L.FullHash = H.H;
	}
}

FZoneCoord FSVZoneGenerator::Neighbour(const FZoneCoord& Coord, ESVEdge Edge)
{
	switch (Edge)
	{
	case ESVEdge::South: return FZoneCoord(Coord.X, Coord.Y - 1);
	case ESVEdge::North: return FZoneCoord(Coord.X, Coord.Y + 1);
	case ESVEdge::West: return FZoneCoord(Coord.X - 1, Coord.Y);
	default: return FZoneCoord(Coord.X + 1, Coord.Y);
	}
}

ESVEdge FSVZoneGenerator::Opposite(ESVEdge Edge)
{
	switch (Edge)
	{
	case ESVEdge::South: return ESVEdge::North;
	case ESVEdge::North: return ESVEdge::South;
	case ESVEdge::West: return ESVEdge::East;
	default: return ESVEdge::West;
	}
}

const TCHAR* FSVZoneGenerator::EdgeName(ESVEdge Edge)
{
	switch (Edge)
	{
	case ESVEdge::South: return TEXT("south");
	case ESVEdge::North: return TEXT("north");
	case ESVEdge::West: return TEXT("west");
	default: return TEXT("east");
	}
}

void FSVZoneGenerator::EdgeRange(const FSVGameData& Data, const FSVBorder& Border, double& OutLo, double& OutHi)
{
	// Both sides stay within half the cliff limit of the shared base, so the drop across the border is never above the limit.
	const double Half = Data.Zones.Generation.BorderCliffMaxM * 0.5;
	OutLo = Border.BaseM - Half;
	OutHi = Border.BaseM + Half;
}

FSVBorder FSVZoneGenerator::ComputeBorder(const FSVGameData& Data, uint64 WorldSeed, const FZoneCoord& A, const FZoneCoord& B)
{
	const FSVGenerationSettings& G = Data.Zones.Generation;
	const double Size = Data.Server.ZoneSizeMeters;
	FSVRandom Rng(Seed::BorderSeed(WorldSeed, A, B));
	FSVBorder Border;
	Border.BaseM = G.RegionBaseHeightM + RandRange(Rng, -G.BorderBaseVariationM, G.BorderBaseVariationM);
	const int32 Count = Rng.RangeInt(G.CrossingsMin, G.CrossingsMax);
	const double Lo = G.CornerMarginM;
	const double Hi = Size - G.CornerMarginM;
	const double MinGap = G.CrossingWidthM + G.CrossingRampM;
	auto Snap = [&G](double V) { return FMath::RoundToDouble(V / G.CellSizeM) * G.CellSizeM; };
	for (int32 Try = 0; Try < 200 && Border.Crossings.Num() < Count; ++Try)
	{
		const double Center = Snap(RandRange(Rng, Lo, Hi));
		bool bSpaced = Center >= Lo && Center <= Hi;
		for (const FSVCrossing& Other : Border.Crossings)
		{
			bSpaced &= FMath::Abs(Other.CenterM - Center) >= MinGap;
		}
		if (bSpaced)
		{
			Border.Crossings.Add({ ESVEdge::South, Center, G.CrossingWidthM, Border.BaseM });
		}
	}
	if (Border.Crossings.Num() < G.CrossingsMin)
	{
		// Random placement ran out of room: fall back to evenly spaced crossings.
		Border.Crossings.Reset();
		for (int32 K = 0; K < G.CrossingsMin; ++K)
		{
			Border.Crossings.Add({ ESVEdge::South, Snap(Lo + (Hi - Lo) * (K + 0.5) / G.CrossingsMin), G.CrossingWidthM, Border.BaseM });
		}
	}
	Border.Crossings.Sort([](const FSVCrossing& X, const FSVCrossing& Y) { return X.CenterM < Y.CenterM; });
	return Border;
}

TArray<double> FSVZoneGenerator::EdgeHeights(const FSVZoneLayout& Layout, ESVEdge Edge)
{
	TArray<double> Heights;
	Heights.Reserve(Layout.N);
	for (int32 K = 0; K < Layout.N; ++K)
	{
		switch (Edge)
		{
		case ESVEdge::South: Heights.Add(Layout.HeightAtVertex(K, 0)); break;
		case ESVEdge::North: Heights.Add(Layout.HeightAtVertex(K, Layout.N - 1)); break;
		case ESVEdge::West: Heights.Add(Layout.HeightAtVertex(0, K)); break;
		default: Heights.Add(Layout.HeightAtVertex(Layout.N - 1, K)); break;
		}
	}
	return Heights;
}

FSVZoneLayout FSVZoneGenerator::Generate(const FSVGameData& Data, const FSVGenRequest& Req)
{
	const double Start = FPlatformTime::Seconds();
	const FGenContext C(Data, Req);
	const uint64 ZoneSeed = Seed::ZoneSeed(Req.WorldSeed, Req.Coord, Req.Generation);
	const FSVZoneTypeDef* Type = Data.Zones.FindType(Req.ProfileType);

	FSVZoneLayout Result;
	EDeadZone Dead = Req.ReplayDead != EDeadZone::None ? Req.ReplayDead : Req.ForceDead;
	if (Dead == EDeadZone::None && (!Type || !Type->bHasGeneration))
	{
		Dead = EDeadZone::Black;
	}

	if (Dead != EDeadZone::None)
	{
		InitLayout(C, Result, INDEX_NONE);
		BuildDeadZone(C, Result, Dead, ZoneSeed);
	}
	else if (Req.ReplayAttempt != INDEX_NONE)
	{
		InitLayout(C, Result, Req.ReplayAttempt);
		FString Why;
		if (RunAttempt(C, *Type, ZoneSeed, Req.ReplayAttempt, Result, Why) != EFail::None)
		{
			// The server accepted this attempt; keep what was built so the layout still matches.
			Result.AttemptFailures.Add(FString::Printf(TEXT("replay of attempt %d reported: %s"), Req.ReplayAttempt, *Why));
		}
		Result.AttemptsTried = 1;
	}
	else
	{
		TArray<FString> Failures;
		bool bGroundEverPassed = false;
		bool bDone = false;
		const int32 MaxAttempts = FMath::Max(1, Data.Zones.Generation.MaxAttempts);
		for (int32 Attempt = 0; Attempt < MaxAttempts && !bDone; ++Attempt)
		{
			FSVZoneLayout Candidate;
			InitLayout(C, Candidate, Attempt);
			FString Why;
			const EFail Fail = RunAttempt(C, *Type, ZoneSeed, Attempt, Candidate, Why);
			if (Fail == EFail::None)
			{
				Result = MoveTemp(Candidate);
				Result.AttemptsTried = Attempt + 1;
				bDone = true;
			}
			else
			{
				Failures.Add(FString::Printf(TEXT("attempt %d: %s"), Attempt, *Why));
				bGroundEverPassed |= Fail == EFail::Content;
			}
		}
		if (!bDone)
		{
			InitLayout(C, Result, INDEX_NONE);
			BuildDeadZone(C, Result, bGroundEverPassed ? EDeadZone::Grey : EDeadZone::Black, ZoneSeed);
			Result.AttemptsTried = MaxAttempts;
		}
		Result.AttemptFailures = MoveTemp(Failures);
	}

	HashLayout(Result);
	Result.GenerationMs = (FPlatformTime::Seconds() - Start) * 1000.0;
	return Result;
}
