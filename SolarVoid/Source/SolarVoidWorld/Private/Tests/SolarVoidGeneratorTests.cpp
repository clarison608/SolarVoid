#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVSeed.h"
#include "SVZoneGenerator.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags GenTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	bool LoadData(FAutomationTestBase& Test, FSVGameData& Data)
	{
		TArray<FString> Errors;
		if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
		{
			for (const FString& Error : Errors)
			{
				Test.AddError(Error);
			}
			return false;
		}
		return true;
	}

	FSVGenRequest Request(uint64 WorldSeed, FZoneCoord Coord, int32 Generation, FName Type)
	{
		FSVGenRequest Req;
		Req.WorldSeed = WorldSeed;
		Req.Coord = Coord;
		Req.Generation = Generation;
		Req.ProfileType = Type;
		Req.SecretSeed = WorldSeed ^ 0xA5A5A5A5ull;
		return Req;
	}

	const FName GenTypes[] = { TEXT("wilderness"), TEXT("town"), TEXT("industrial"), TEXT("anchor"), TEXT("rural"), TEXT("city"), TEXT("military") };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVGeneratorDeterministicTest, "SolarVoid.World.Generator.Deterministic", GenTestFlags)
bool FSVGeneratorDeterministicTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	for (const FName Type : GenTypes)
	{
		const FSVGenRequest Req = Request(Data.Server.WorldSeed, FZoneCoord(1, 3), 4, Type);
		const FSVZoneLayout A = FSVZoneGenerator::Generate(Data, Req);
		const FSVZoneLayout B = FSVZoneGenerator::Generate(Data, Req);
		const FString T = Type.ToString();
		TestEqual(T + TEXT(": same seed, same layout hash"), A.FullHash, B.FullHash);
		TestEqual(T + TEXT(": generated, not a dead zone"), A.DeadZone, EDeadZone::None);
		AddInfo(FString::Printf(TEXT("%s: %d buildings, %d rubble, %d props, %d loot, %d spawns, attempt %d, %.1f ms, %.1f KB"),
			*T, A.Buildings.Num(), A.Rubble.Num(), A.Props.Num(), A.LootContainers.Num(), A.SpawnPoints.Num(), A.Attempt, A.GenerationMs, A.ApproxBytes() / 1024.0));

		FSVGenRequest Next = Req;
		Next.Generation += 1;
		TestNotEqual(T + TEXT(": a new generation gives a different layout"), FSVZoneGenerator::Generate(Data, Next).VisualHash, A.VisualHash);

		// A client rebuilds from the published fields without the secret seed and gets the same world.
		FSVGenRequest Client = Req;
		Client.SecretSeed = 0;
		Client.bServerContent = false;
		Client.ReplayAttempt = A.Attempt;
		const FSVZoneLayout C = FSVZoneGenerator::Generate(Data, Client);
		TestEqual(T + TEXT(": client rebuild matches the server's visible layout"), C.VisualHash, A.VisualHash);
		TestTrue(T + TEXT(": client gets no loot or spawn points"), C.LootContainers.IsEmpty() && C.SpawnPoints.IsEmpty());

		FSVGenRequest OtherSecret = Req;
		OtherSecret.SecretSeed += 1;
		const FSVZoneLayout D = FSVZoneGenerator::Generate(Data, OtherSecret);
		// Loot that cannot be placed reachably makes the generator try the next attempt, so another secret can settle on
		// another attempt (clients replay whichever the server accepted). For the same attempt the visible layout is the same.
		AddInfo(FString::Printf(TEXT("%s: attempt %d with the secret, %d with another"), *T, A.Attempt, D.Attempt));
		FSVGenRequest SameAttempt = OtherSecret;
		SameAttempt.ReplayAttempt = A.Attempt;
		TestEqual(T + TEXT(": the secret seed does not change the visible layout of an attempt"), FSVZoneGenerator::Generate(Data, SameAttempt).VisualHash, A.VisualHash);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVGeneratorBordersTest, "SolarVoid.World.Generator.Borders1000", GenTestFlags)
bool FSVGeneratorBordersTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	const FSVGenerationSettings& G = Data.Zones.Generation;
	constexpr int32 Seeds = 1000;
	int32 Failures = 0;
	int32 DeadZones = 0;
	int32 Retries = 0;
	double TotalMs = 0.0;
	double WorstMs = 0.0;
	auto Fail = [&](int32 SeedIndex, const FString& What)
	{
		if (++Failures <= 20)
		{
			AddError(FString::Printf(TEXT("seed %d: %s"), SeedIndex, *What));
		}
	};

	for (int32 S = 0; S < Seeds; ++S)
	{
		FSVRandom Rng(SolarVoid::Seed::Mix(uint64(S) + 77));
		const uint64 WorldSeed = Rng.NextU64();
		const FZoneCoord A(Rng.RangeInt(-50, 50), Rng.RangeInt(-50, 50));
		const ESVEdge Edge = ESVEdge(Rng.RangeInt(0, 3));
		const FZoneCoord B = FSVZoneGenerator::Neighbour(A, Edge);
		const ESVEdge Back = FSVZoneGenerator::Opposite(Edge);

		FSVGenRequest RA = Request(WorldSeed, A, Rng.RangeInt(1, 50), GenTypes[Rng.RangeInt(0, UE_ARRAY_COUNT(GenTypes) - 1)]);
		FSVGenRequest RB = Request(WorldSeed, B, Rng.RangeInt(1, 50), GenTypes[Rng.RangeInt(0, UE_ARRAY_COUNT(GenTypes) - 1)]);
		// Every tenth pair has one side as a dead zone: borders must hold for those too.
		if (S % 10 == 0)
		{
			RB.ForceDead = (S % 20 == 0) ? EDeadZone::Black : EDeadZone::Grey;
		}
		const FSVZoneLayout LA = FSVZoneGenerator::Generate(Data, RA);
		const FSVZoneLayout LB = FSVZoneGenerator::Generate(Data, RB);
		for (const FSVZoneLayout* L : { &LA, &LB })
		{
			TotalMs += L->GenerationMs;
			WorstMs = FMath::Max(WorstMs, L->GenerationMs);
			DeadZones += L->DeadZone != EDeadZone::None && L->AttemptsTried > 0 ? 1 : 0;
			Retries += FMath::Max(0, L->AttemptsTried - 1);
		}

		TArray<FSVCrossing> CA = LA.Crossings.FilterByPredicate([Edge](const FSVCrossing& C) { return C.Edge == Edge; });
		TArray<FSVCrossing> CB = LB.Crossings.FilterByPredicate([Back](const FSVCrossing& C) { return C.Edge == Back; });
		if (CA.Num() < 2)
		{
			Fail(S, FString::Printf(TEXT("only %d crossings"), CA.Num()));
		}
		if (CA.Num() != CB.Num())
		{
			Fail(S, TEXT("the two sides disagree on the number of crossings"));
			continue;
		}
		const TArray<double> HA = FSVZoneGenerator::EdgeHeights(LA, Edge);
		const TArray<double> HB = FSVZoneGenerator::EdgeHeights(LB, Back);
		for (int32 K = 0; K < HA.Num(); ++K)
		{
			if (FMath::Abs(HA[K] - HB[K]) > G.BorderCliffMaxM + 1e-3)
			{
				Fail(S, FString::Printf(TEXT("cliff of %.2f m at %.0f m"), FMath::Abs(HA[K] - HB[K]), K * LA.CellM));
				break;
			}
		}
		for (int32 I = 0; I < CA.Num(); ++I)
		{
			const FSVCrossing& X = CA[I];
			const FSVCrossing& Y = CB[I];
			if (X.CenterM != Y.CenterM || X.HeightM != Y.HeightM || X.WidthM != Y.WidthM)
			{
				Fail(S, TEXT("crossing placement differs between the two sides"));
				continue;
			}
			if (X.WidthM < 8.0)
			{
				Fail(S, TEXT("crossing narrower than 8 m"));
			}
			int32 Flat = 0;
			for (int32 K = 0; K < HA.Num(); ++K)
			{
				if (FMath::Abs(K * LA.CellM - X.CenterM) <= X.WidthM * 0.5 + 1e-6)
				{
					++Flat;
					if (FMath::Abs(HA[K] - HB[K]) > G.CrossingHeightToleranceM)
					{
						Fail(S, FString::Printf(TEXT("crossing at %.0f m: heights differ by %.2f m"), X.CenterM, FMath::Abs(HA[K] - HB[K])));
						break;
					}
				}
			}
			if ((Flat - 1) * LA.CellM < 8.0)
			{
				Fail(S, FString::Printf(TEXT("crossing flat stretch only %.0f m"), (Flat - 1) * LA.CellM));
			}
			// Walkable and unblocked on both sides.
			for (const FSVZoneLayout* L : { &LA, &LB })
			{
				const ESVEdge E = L == &LA ? Edge : Back;
				const int32 K = FMath::RoundToInt(X.CenterM / L->CellM);
				const int32 Idx = E == ESVEdge::South ? K : E == ESVEdge::North ? K + (L->N - 1) * L->N : E == ESVEdge::West ? K * L->N : (L->N - 1) + K * L->N;
				if (!L->Reachable.IsValidIndex(Idx) || !L->Reachable[Idx])
				{
					Fail(S, FString::Printf(TEXT("crossing at %.0f m not reachable in zone %s"), X.CenterM, *L->Coord.ToString()));
				}
			}
		}
	}
	AddInfo(FString::Printf(TEXT("%d border pairs: %d rule failures, %d fallback dead zones, %d retries, mean %.1f ms, worst %.1f ms per zone"),
		Seeds, Failures, DeadZones, Retries, TotalMs / (Seeds * 2), WorstMs));
	TestEqual(TEXT("border rule failures across 1000 seeds"), Failures, 0);
	TestTrue(TEXT("worst generation inside the time budget"), WorstMs < G.TimeBudgetS * 1000.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVGeneratorFailuresTest, "SolarVoid.World.Generator.ForcedFailures", GenTestFlags)
bool FSVGeneratorFailuresTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	const int32 Max = Data.Zones.Generation.MaxAttempts;
	FSVGenRequest Req = Request(Data.Server.WorldSeed, FZoneCoord(0, 1), 2, TEXT("town"));

	Req.ForceFail = ESVForceFail::Ground;
	const FSVZoneLayout Ground = FSVZoneGenerator::Generate(Data, Req);
	TestEqual(TEXT("five ground failures: Black Zone"), Ground.DeadZone, EDeadZone::Black);
	TestEqual(TEXT("tried every attempt"), Ground.AttemptsTried, Max);
	TestEqual(TEXT("one failure recorded per attempt"), Ground.AttemptFailures.Num(), Max);

	Req.ForceFail = ESVForceFail::Buildings;
	const FSVZoneLayout Content = FSVZoneGenerator::Generate(Data, Req);
	TestEqual(TEXT("five building failures: Grey Zone"), Content.DeadZone, EDeadZone::Grey);
	TestTrue(TEXT("Grey Zone has no buildings, loot or spawns"), Content.Buildings.IsEmpty() && Content.LootContainers.IsEmpty() && Content.SpawnPoints.IsEmpty());
	TestTrue(TEXT("Grey Zone remains do not block"), !Content.Props.ContainsByPredicate([](const FSVBox& B) { return B.bBlocking; }));

	Req.ForceFailAttempts = Max - 1;
	const FSVZoneLayout Last = FSVZoneGenerator::Generate(Data, Req);
	TestEqual(TEXT("four failures then success: a normal zone"), Last.DeadZone, EDeadZone::None);
	TestEqual(TEXT("built on the last attempt"), Last.Attempt, Max - 1);

	FSVGenRequest Replay = Request(Data.Server.WorldSeed, FZoneCoord(0, 1), 2, TEXT("town"));
	Replay.ReplayDead = EDeadZone::Black;
	Replay.bServerContent = false;
	TestEqual(TEXT("a client rebuilds the same Black Zone"), FSVZoneGenerator::Generate(Data, Replay).VisualHash, Ground.VisualHash);
	Replay.ReplayDead = EDeadZone::Grey;
	TestEqual(TEXT("a client rebuilds the same Grey Zone"), FSVZoneGenerator::Generate(Data, Replay).VisualHash, Content.VisualHash);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVGeneratorRubbleTest, "SolarVoid.World.Generator.CutBuildingRubble", GenTestFlags)
bool FSVGeneratorRubbleTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	// Find a zone with a cut building whose collapse drops some cells.
	for (int32 Generation = 1; Generation < 200; ++Generation)
	{
		const FSVZoneLayout L = FSVZoneGenerator::Generate(Data, Request(Data.Server.WorldSeed, FZoneCoord(3, 1), Generation, TEXT("town")));
		if (L.Rubble.IsEmpty())
		{
			continue;
		}
		const double End = L.CollapseDurationS();
		TestTrue(TEXT("collapse takes some time"), End > 0.0);
		int32 Mismatches = 0;
		for (const FSVRubblePiece& Piece : L.Rubble)
		{
			// Step the animation frame by frame like a client would, then compare with the instant final pose.
			FTransform Animated = Piece.PoseAt(0.0);
			for (double T = 0.0; T <= End + 0.1; T += 1.0 / 30.0)
			{
				Animated = Piece.PoseAt(T);
			}
			Animated = Piece.PoseAt(End);
			const FTransform Final = Piece.FinalPose();
			if (!Animated.Equals(Final, 0.0))
			{
				++Mismatches;
			}
			TestTrue(TEXT("rubble rests inside the zone"), Piece.FinalCenter.X > 0.0 && Piece.FinalCenter.X < L.SizeM && Piece.FinalCenter.Y > 0.0 && Piece.FinalCenter.Y < L.SizeM);
		}
		TestEqual(TEXT("animated end pose equals the instant final pose for every piece"), Mismatches, 0);

		const FSVZoneLayout Again = FSVZoneGenerator::Generate(Data, Request(Data.Server.WorldSeed, FZoneCoord(3, 1), Generation, TEXT("town")));
		TestEqual(TEXT("rubble is fixed by the seed"), Again.VisualHash, L.VisualHash);
		bool bAnyCut = false;
		for (const FSVBuilding& Building : L.Buildings)
		{
			bAnyCut |= Building.bCut && Building.NumFallen() > 0;
		}
		TestTrue(TEXT("rubble comes from a cut building"), bAnyCut);
		AddInfo(FString::Printf(TEXT("generation %d: %d rubble pieces, collapse lasts %.2f s"), Generation, L.Rubble.Num(), End));
		return true;
	}
	AddError(TEXT("no town generation in 200 produced a collapsing cut building"));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVGeneratorAllTypesTest, "SolarVoid.World.Generator.AllTypes", GenTestFlags)
bool FSVGeneratorAllTypesTest::RunTest(const FString& Parameters)
{
	// M6.2 (GAME_SPEC 3.2, 4): every zone type that generates must do so reliably within the generator's budgets.
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	const FSVGenerationSettings& G = Data.Zones.Generation;
	constexpr int32 Seeds = 60;
	for (const FSVZoneTypeDef& Type : Data.Zones.Types)
	{
		if (!Type.bHasGeneration)
		{
			continue;
		}
		int32 Dead = 0;
		int32 Retries = 0;
		double TotalMs = 0.0;
		double WorstMs = 0.0;
		double WorstKb = 0.0;
		int32 Cells = 0;
		int32 Buildings = 0;
		int32 Loot = 0;
		int32 MaxFloors = 0;
		TMap<FName, int32> Features;
		TMap<FString, int32> Why;
		for (int32 S = 0; S < Seeds; ++S)
		{
			FSVRandom Rng(SolarVoid::Seed::Mix(uint64(S) * 31 + 5));
			const FSVZoneLayout L = FSVZoneGenerator::Generate(Data, Request(Rng.NextU64(), FZoneCoord(Rng.RangeInt(-20, 20), Rng.RangeInt(-20, 20)), Rng.RangeInt(1, 40), Type.Id));
			Dead += L.DeadZone != EDeadZone::None ? 1 : 0;
			Retries += FMath::Max(0, L.AttemptsTried - 1);
			TotalMs += L.GenerationMs;
			WorstMs = FMath::Max(WorstMs, L.GenerationMs);
			WorstKb = FMath::Max(WorstKb, L.ApproxBytes() / 1024.0);
			Buildings += L.Buildings.Num();
			Loot += L.LootContainers.Num();
			for (const FSVBuilding& B : L.Buildings)
			{
				Cells += B.Cells.Num();
				MaxFloors = FMath::Max(MaxFloors, B.Floors);
			}
			for (const FSVBox& Box : L.Props)
			{
				Features.FindOrAdd(Box.Visual) += 1;
			}
			// M6.5: vehicles are spots (the server spawns them), gas stations a list of their own.
			Features.FindOrAdd(TEXT("vehicle_spot")) += L.VehicleSpots.Num();
			Features.FindOrAdd(TEXT("fuel_station")) += L.FuelStations.Num();
			const int32 StationBoxes = L.LootContainers.FilterByPredicate([](const FSVMarker& M) { return M.Kind == TEXT("fuel_station"); }).Num();
			if (L.DeadZone == EDeadZone::None && StationBoxes != L.FuelStations.Num() * 2)
			{
				AddError(FString::Printf(TEXT("%s: %d gas stations but %d gas station boxes (want two each)"), *Type.Id.ToString(), L.FuelStations.Num(), StationBoxes));
			}
			for (const FString& F : L.AttemptFailures)
			{
				int32 Colon = INDEX_NONE;
				const FString Reason = F.FindChar(TEXT(':'), Colon) ? F.Mid(Colon + 2).Left(60) : F.Left(60);
				Why.FindOrAdd(Reason) += 1;
			}
		}
		FString Reasons;
		for (const TPair<FString, int32>& P : Why)
		{
			Reasons += FString::Printf(TEXT(" [%dx %s]"), P.Value, *P.Key);
		}
		AddInfo(FString::Printf(TEXT("%s: %d seeds, %d fell back to a dead zone, %d retries, mean %.1f ms, worst %.1f ms, worst %.0f KB; per zone %.1f buildings, %.0f cells, %.1f loot, up to %d floors.%s"),
			*Type.Id.ToString(), Seeds, Dead, Retries, TotalMs / Seeds, WorstMs, WorstKb, double(Buildings) / Seeds, double(Cells) / Seeds, double(Loot) / Seeds, MaxFloors, *Reasons));
		TestTrue(*FString::Printf(TEXT("%s: at most 1 in 20 zones falls back to a dead zone"), *Type.Id.ToString()), Dead * 20 <= Seeds);
		TestTrue(*FString::Printf(TEXT("%s: worst generation within time_budget_s"), *Type.Id.ToString()), WorstMs <= G.TimeBudgetS * 1000.0);
		TestTrue(*FString::Printf(TEXT("%s: worst layout within memory_budget_mb"), *Type.Id.ToString()), WorstKb <= G.MemoryBudgetMB * 1024.0);
		if (Type.Loot != TEXT("none"))
		{
			TestTrue(*FString::Printf(TEXT("%s: has loot"), *Type.Id.ToString()), Loot > 0);
		}
		// M6.2 type character: each feature shows up exactly where the type asks for it.
		const FString T = Type.Id.ToString();
		AddInfo(FString::Printf(TEXT("%s features per zone: %.1f vehicles, %.1f crates, %.1f fields, %.1f tanks, %.1f fence pieces, %.2f gas stations"), *T,
			Features.FindRef(TEXT("vehicle_spot")) / double(Seeds), Features.FindRef(TEXT("prop_crate")) / double(Seeds), Features.FindRef(TEXT("prop_field")) / double(Seeds),
			Features.FindRef(TEXT("prop_tank")) / double(Seeds), Features.FindRef(TEXT("prop_fence")) / double(Seeds), Features.FindRef(TEXT("fuel_station")) / double(Seeds)));
		TestEqual(T + TEXT(": gas stations only where asked for"), Features.FindRef(TEXT("fuel_station")) > 0, Type.Gen.FuelStations.Max > 0);
		TestEqual(T + TEXT(": two pumps per gas station"), Features.FindRef(TEXT("prop_fuel_pump")), Features.FindRef(TEXT("fuel_station")) * 2);
		TestEqual(T + TEXT(": fields only where asked for"), Features.FindRef(TEXT("prop_field")) > 0, Type.Gen.Fields.Max > 0);
		TestEqual(T + TEXT(": tanks only where asked for"), Features.FindRef(TEXT("prop_tank")) > 0, Type.Gen.Tanks.Max > 0);
		TestEqual(T + TEXT(": a perimeter fence only where asked for"), Features.FindRef(TEXT("prop_fence")) > 0, Type.Gen.bPerimeterFence);
	}
	return true;
}

#endif