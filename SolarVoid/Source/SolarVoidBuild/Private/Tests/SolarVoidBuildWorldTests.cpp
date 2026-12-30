#include "Misc/AutomationTest.h"
#include "SVBuildRules.h"
#include "SVGameData.h"
#include "SVRegionNav.h"
#include "SVStructure.h"
#include "SVZoneGenerator.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags BuildTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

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

	FSVZoneLayout Generate(const FSVGameData& Data, FZoneCoord Coord, int32 Generation, FName Type)
	{
		FSVGenRequest Req;
		Req.WorldSeed = Data.Server.WorldSeed;
		Req.Coord = Coord;
		Req.Generation = Generation;
		Req.ProfileType = Type;
		Req.SecretSeed = Data.Server.WorldSeed ^ 0x5Aull;
		return FSVZoneGenerator::Generate(Data, Req);
	}

	/** The same structure the server makes for a generated building (USVBuildSubsystem::BuildingStructure), zone-local cm. */
	FSVStructure StructureOf(const FSVGameData& Data, const FSVZoneLayout& L, const FSVBuilding& B, TArray<int32>* OutGround = nullptr)
	{
		FSVStructure S(Data.Building.ConnectToleranceCm);
		for (int32 C = 0; C < B.Cells.Num(); ++C)
		{
			const FSVBuildingCell& Cell = B.Cells[C];
			if (!Cell.bStanding)
			{
				continue;
			}
			const FBox Box((Cell.Center - L.BuildingCellHalf) * 100.0, (Cell.Center + L.BuildingCellHalf) * 100.0);
			S.Add(C, SolarVoid::BuildRules::CellFor(Data.Building, B.Material, Box, Cell.Cell.Z == 0));
			if (Cell.Cell.Z == 0 && OutGround)
			{
				OutGround->Add(C);
			}
		}
		return S;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVGeneratedBuildingsStandTest, "SolarVoid.Build.GeneratedBuildingsStand", BuildTestFlags)
bool FSVGeneratedBuildingsStandTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	// Every generated building must stand by the same support and load rules player pieces follow (GAME_SPEC 9.2), or
	// the first hit on it would bring down parts nobody touched.
	const FName Types[] = { TEXT("town"), TEXT("industrial"), TEXT("anchor"), TEXT("wilderness") };
	int32 Buildings = 0;
	int32 Cells = 0;
	int32 Failing = 0;
	int32 Tallest = 0;
	for (const FName Type : Types)
	{
		for (int32 Gen = 1; Gen <= 12; ++Gen)
		{
			const FSVZoneLayout L = Generate(Data, FZoneCoord(Gen % 4, Gen / 4), Gen, Type);
			for (const FSVBuilding& B : L.Buildings)
			{
				TArray<int32> Ground;
				FSVStructure S = StructureOf(Data, L, B, &Ground);
				if (S.Num() == 0)
				{
					continue;
				}
				++Buildings;
				Cells += S.Num();
				Tallest = FMath::Max(Tallest, B.Floors);
				const TArray<int32> F = S.Evaluate().Failing();
				if (!F.IsEmpty())
				{
					++Failing;
					AddError(FString::Printf(TEXT("%s gen %d: %s building (%dx%d, %d floors, cut %d) has %d of %d cells that cannot stand"),
						*Type.ToString(), Gen, *B.Material.ToString(), B.SizeX, B.SizeY, B.Floors, B.bCut ? 1 : 0, F.Num(), S.Num()));
				}
				// Taking every ground-floor cell away brings the whole building down.
				for (const int32 C : Ground)
				{
					S.Remove(C);
				}
				TestEqual(TEXT("with no ground floor everything falls"), S.Evaluate().Failing().Num(), S.Num());
			}
		}
	}
	AddInfo(FString::Printf(TEXT("%d generated buildings, %d cells, tallest %d floors, %d with cells that cannot stand"), Buildings, Cells, Tallest, Failing));
	TestTrue(TEXT("buildings were generated"), Buildings > 20);

	// A five-storey building (GAME_SPEC M5) comes down when its base is weakened enough: each material in turn.
	for (const FSVMaterialDef& M : Data.Building.Materials)
	{
		FSVStructure S(Data.Building.ConnectToleranceCm);
		const double Cell = 400.0;
		TArray<int32> Base;
		int32 Id = 0;
		for (int32 Z = 0; Z < 5; ++Z)
		{
			for (int32 X = 0; X < 3; ++X)
			{
				for (int32 Y = 0; Y < 3; ++Y)
				{
					const FBox Box(FVector(X * Cell, Y * Cell, Z * Cell), FVector((X + 1) * Cell, (Y + 1) * Cell, (Z + 1) * Cell));
					S.Add(Id, SolarVoid::BuildRules::CellFor(Data.Building, M.Id, Box, Z == 0));
					if (Z == 0)
					{
						Base.Add(Id);
					}
					++Id;
				}
			}
		}
		TestTrue(M.Id.ToString() + TEXT(": five storeys stand"), S.Evaluate().Failing().IsEmpty());
		// Damage the base step by step until something gives; then the rest follows as each wave is removed.
		double Fraction = 1.0;
		TArray<int32> Failed;
		while (Failed.IsEmpty() && Fraction > 0.0)
		{
			Fraction -= 0.05;
			for (const int32 B : Base)
			{
				S.SetHealth(B, S.Find(B)->MaxHealth * FMath::Max(Fraction, 0.0));
			}
			Failed = S.Evaluate().Failing();
		}
		int32 Waves = 0;
		while (!Failed.IsEmpty() && Waves < 50)
		{
			for (const int32 F : Failed)
			{
				S.Remove(F);
			}
			++Waves;
			Failed = S.Evaluate().Failing();
		}
		TestEqual(M.Id.ToString() + TEXT(": the whole building comes down once the base gives"), S.Num(), 0);
		AddInfo(FString::Printf(TEXT("%s: base gave way at %.0f%% health; down in %d waves"), *M.Id.ToString(), Fraction * 100.0, Waves));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVNavObstaclesTest, "SolarVoid.Build.NavFollowsStructures", BuildTestFlags)
bool FSVNavObstaclesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	const FZoneCoord Coord(0, 0);
	TSharedPtr<const FSVZoneLayout> Layout = MakeShared<FSVZoneLayout>(Generate(Data, Coord, 1, TEXT("wilderness")));
	FSVRegionNav Nav;
	Nav.Init(Data, FZoneCoord(-1, -1), 3, 3);
	Nav.SetZone(Coord, Layout, true);
	const FVector Origin = Nav.GetGrid().ZoneOrigin(Coord);

	// Two walkable points 40 m apart with a clear straight line between them.
	FVector A;
	FVector B;
	bool bFound = false;
	for (int32 Try = 0; Try < 200 && !bFound; ++Try)
	{
		const FVector Guess = Origin + FVector(60.0 + (Try % 10) * 14.0, 60.0 + (Try / 10) * 7.0, 0.0) * 100.0;
		if (Nav.NearestPassable(Guess, 300.0, A) && Nav.NearestPassable(A + FVector(4000.0, 0.0, 0.0), 300.0, B) && Nav.LineClear(A, B))
		{
			bFound = true;
		}
	}
	if (!TestTrue(TEXT("found two open points"), bFound))
	{
		return false;
	}
	TArray<FVector> Path;
	TestTrue(TEXT("route before building"), Nav.FindPath(A, B, 4000, Path));
	const int64 Before = Nav.GetVersion();

	// A 12 m wall across the line, half a metre thick, in zone-local metres.
	const FVector2D Mid = FVector2D((A + B) * 0.5 - Origin) / 100.0;
	TArray<FBox2D> Wall = { FBox2D(Mid - FVector2D(0.25, 6.0), Mid + FVector2D(0.25, 6.0)) };
	Nav.SetZoneObstacles(Coord, Wall, {});
	TestTrue(TEXT("the walkable area changed"), Nav.GetVersion() > Before);
	TestFalse(TEXT("the wall blocks the straight line"), Nav.LineClear(A, B));
	TestFalse(TEXT("the wall's middle is not walkable"), Nav.IsPassable(Origin + FVector(Mid.X, Mid.Y, 0.0) * 100.0));
	Path.Reset();
	const bool bAround = Nav.FindPath(A, B, 4000, Path);
	TestTrue(TEXT("Echoes route around a wall"), bAround);

	// Walls all round B: no route; an Echo that wants B then walks straight at the walls (and attacks them).
	const FVector2D Bm = FVector2D(B - Origin) / 100.0;
	TArray<FBox2D> Box = {
		FBox2D(Bm + FVector2D(-4.0, -4.0), Bm + FVector2D(4.0, -3.5)), FBox2D(Bm + FVector2D(-4.0, 3.5), Bm + FVector2D(4.0, 4.0)),
		FBox2D(Bm + FVector2D(-4.0, -4.0), Bm + FVector2D(-3.5, 4.0)), FBox2D(Bm + FVector2D(3.5, -4.0), Bm + FVector2D(4.0, 4.0)) };
	Nav.SetZoneObstacles(Coord, Box, {});
	Path.Reset();
	TestFalse(TEXT("no route into a walled-in plot"), Nav.FindPath(A, B, 4000, Path) && FVector::Dist2D(Path.Last(), B) < 300.0);

	// Taking the walls away opens the way again; the same layout keeps no stale walls.
	Nav.SetZoneObstacles(Coord, {}, {});
	TestTrue(TEXT("straight line clear again"), Nav.LineClear(A, B));
	Nav.SetZoneObstacles(Coord, Wall, {});
	Nav.SetZone(Coord, Layout, true);
	TestFalse(TEXT("rebuilding the same layout keeps its walls"), Nav.LineClear(A, B));
	Nav.SetZone(Coord, MakeShared<FSVZoneLayout>(Generate(Data, Coord, 1, TEXT("wilderness"))), true);
	TestTrue(TEXT("a new layout starts without walls"), Nav.LineClear(A, B));
	return true;
}

#endif
