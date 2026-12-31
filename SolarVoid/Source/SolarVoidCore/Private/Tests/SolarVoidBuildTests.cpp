// M5 "Building and destruction" rules: support and load (GAME_SPEC 9.1, 9.2), plots and expiry (9.3), sun damage (9.4),
// who may damage what (owner ruling), decay, salvage and repair.

#include "Misc/AutomationTest.h"
#include "SVBuildRules.h"
#include "SVGameData.h"
#include "SVStructure.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	bool LoadBuildData(FAutomationTestBase& Test, FSVGameData& Data)
	{
		TArray<FString> Errors;
		if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
		{
			for (const FString& E : Errors)
			{
				Test.AddError(E);
			}
			return false;
		}
		return true;
	}

	/** A 4 m cube support cell at grid (X, Y, Floor), like a generated building's. */
	FSVStructPiece Cell(int32 X, int32 Y, int32 Floor, double Weight, double Capacity, int32 Span, double Health = 100.0)
	{
		FSVStructPiece P;
		const FVector Min(X * 400.0, Y * 400.0, Floor * 400.0);
		P.BoundsCm = FBox(Min, Min + FVector(400.0));
		P.MaxHealth = 100.0;
		P.Health = Health;
		P.Weight = Weight;
		P.Capacity = Capacity;
		P.Span = Span;
		P.bGrounded = Floor == 0;
		return P;
	}

	int32 CellId(int32 X, int32 Y, int32 Floor) { return X + Y * 100 + Floor * 10000 + 1; }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVBuildStructureTest, "SolarVoid.Core.M5.StructureSupportAndLoad", SVTestFlags)
bool FSVBuildStructureTest::RunTest(const FString& Parameters)
{
	// A column of 5 cells, weight 3, capacity 45: the ground cell carries 4 x 3 = 12.
	{
		FSVStructure S;
		for (int32 F = 0; F < 5; ++F)
		{
			S.Add(CellId(0, 0, F), Cell(0, 0, F, 3.0, 45.0, 2));
		}
		const FSVStructure::FEvaluation E = S.Evaluate();
		TestTrue(TEXT("intact column stands"), E.Failing().IsEmpty());
		TestEqual(TEXT("ground cell carries the four above"), E.Load[CellId(0, 0, 0)], 12.0);
		TestEqual(TEXT("top cell carries nothing"), E.Load[CellId(0, 0, 4)], 0.0);
		TestEqual(TEXT("stacked cells link up and down"), S.Neighbours(CellId(0, 0, 2)), TArray<int32>{ CellId(0, 0, 1), CellId(0, 0, 3) });

		// Damage the base: capacity 45 x 25% = 11.25 < 12, so it is crushed.
		S.SetHealth(CellId(0, 0, 0), 25.0);
		TestEqual(TEXT("a damaged base is crushed by the floors above"), S.Evaluate().Crushed, TArray<int32>{ CellId(0, 0, 0) });
		S.SetHealth(CellId(0, 0, 0), 30.0);
		TestTrue(TEXT("at 30% it still holds 13.5 >= 12"), S.Evaluate().Crushed.IsEmpty());

		// Remove the base: nothing else touches the ground.
		S.Remove(CellId(0, 0, 0));
		TestEqual(TEXT("without a base the whole column falls"), S.Evaluate().Unsupported.Num(), 4);
	}

	// A row of 4 columns, 3 floors. Span decides what hangs on; losing a column moves its load onto the neighbours.
	{
		FSVStructure S;
		for (int32 X = 0; X < 4; ++X)
		{
			for (int32 F = 0; F < 3; ++F)
			{
				S.Add(CellId(X, 0, F), Cell(X, 0, F, 3.0, 8.0, 1));
			}
		}
		FSVStructure::FEvaluation E = S.Evaluate();
		TestTrue(TEXT("row stands"), E.Failing().IsEmpty());
		TestEqual(TEXT("each base carries its own two floors"), E.Load[CellId(1, 0, 0)], 6.0);

		// Break the base of column 1: its upper cells hang one step from columns 0 and 2 and pass their load sideways.
		S.Remove(CellId(1, 0, 0));
		E = S.Evaluate();
		TestTrue(TEXT("span 1: column 1's upper cells hang on"), E.Unsupported.IsEmpty());
		TestEqual(TEXT("hanging cell has span 1"), E.SpanOf[CellId(1, 0, 1)], 1);
		// Column 1 floor 2 (3) rests on floor 1; floor 1 carries 3 and weighs 3: 6 split between neighbours 0 and 2 at floor 1.
		TestEqual(TEXT("neighbour takes half the hanging load"), E.Load[CellId(0, 0, 1)], 3.0 + 3.0);
		TestEqual(TEXT("neighbour base now carries more"), E.Load[CellId(0, 0, 0)], 3.0 + 6.0);
		TestEqual(TEXT("overloaded bases are crushed (9 > 8): progressive collapse"), E.Crushed, TArray<int32>{ CellId(0, 0, 0), CellId(2, 0, 0) });

		// Span 0 material: nothing may hang.
		FSVStructure Rigid;
		for (int32 X = 0; X < 2; ++X)
		{
			Rigid.Add(CellId(X, 0, 0), Cell(X, 0, 0, 1.0, 100.0, 0));
			Rigid.Add(CellId(X, 0, 1), Cell(X, 0, 1, 1.0, 100.0, 0));
		}
		Rigid.Remove(CellId(1, 0, 0));
		TestEqual(TEXT("span 0: the unsupported upper cell falls"), Rigid.Evaluate().Unsupported, TArray<int32>{ CellId(1, 0, 1) });
	}

	// Player pieces: foundation on the ground, wall on it, floor on the wall, and a floor reaching out sideways.
	{
		FSVStructure S;
		auto Box = [](FVector Min, FVector Max, bool bGround, int32 Span)
		{
			FSVStructPiece P;
			P.BoundsCm = FBox(Min, Max);
			P.MaxHealth = P.Health = 300.0;
			P.Weight = 1.0;
			P.Capacity = 6.0;
			P.Span = Span;
			P.bGrounded = bGround;
			return P;
		};
		S.Add(1, Box(FVector(-200, -200, 0), FVector(200, 200, 50), true, 1));       // foundation
		S.Add(2, Box(FVector(-200, 185, 50), FVector(200, 215, 350), false, 1));     // wall on its north edge
		S.Add(3, Box(FVector(-200, -200, 350), FVector(200, 200, 380), false, 1));   // floor on the wall
		S.Add(4, Box(FVector(200, -200, 350), FVector(600, 200, 380), false, 1));    // floor beside it, one step out
		S.Add(5, Box(FVector(600, -200, 350), FVector(1000, 200, 380), false, 1));   // two steps out: too far for span 1
		const FSVStructure::FEvaluation E = S.Evaluate();
		TestEqual(TEXT("the wall rests on the foundation"), S.Neighbours(2), TArray<int32>{ 1, 3 });
		TestEqual(TEXT("only the second outrigger falls"), E.Unsupported, TArray<int32>{ 5 });
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVBuildRulesTest, "SolarVoid.Core.M5.PlotsDamageDecaySun", SVTestFlags)
bool FSVBuildRulesTest::RunTest(const FString& Parameters)
{
	using namespace SolarVoid::BuildRules;
	FSVGameData Data;
	if (!LoadBuildData(*this, Data))
	{
		return false;
	}
	const FSVBuildingData& B = Data.Building;

	// Owner ruling: who may damage what.
	TestTrue(TEXT("Echoes damage owned Anchor buildings"), CanDamage(true, FString(), TEXT("owner")));
	TestTrue(TEXT("players damage unowned Anchor buildings"), CanDamage(true, TEXT("alice"), FString()));
	TestTrue(TEXT("owners damage their own"), CanDamage(true, TEXT("alice"), TEXT("alice")));
	TestFalse(TEXT("nobody else damages an owned Anchor building"), CanDamage(true, TEXT("bob"), TEXT("alice")));
	TestTrue(TEXT("outside Anchors players damage anything"), CanDamage(false, TEXT("bob"), TEXT("alice")));
	TestEqual(TEXT("Anchor structures take 10%"), StructureDamage(B, TEXT("melee"), 100.0, true), 100.0 * B.DamageMultiplier(TEXT("melee")) * 0.1);

	// Plots: 256 m zone, 20 m plots, 4 m gaps, 24 m margin -> 8 per side.
	const double Zone = Data.Server.ZoneSizeMeters;
	TestEqual(TEXT("plots per side"), PlotsPerSide(B, Zone), 8);
	const FBox2D P0 = PlotBoundsM(B, Zone, 0);
	TestEqual(TEXT("first plot starts at the margin"), P0.Min, FVector2D(24.0, 24.0));
	TestEqual(TEXT("plot at a point"), PlotAt(B, Zone, FVector2D(50.0, 30.0)), 1);
	TestEqual(TEXT("gaps between plots belong to no plot"), PlotAt(B, Zone, FVector2D(46.0, 30.0)), INDEX_NONE);
	TestTrue(TEXT("a box inside a plot"), BoxInPlot(B, Zone, 0, FBox2D(FVector2D(25.0), FVector2D(40.0))));
	TestFalse(TEXT("a box over the edge"), BoxInPlot(B, Zone, 0, FBox2D(FVector2D(40.0), FVector2D(46.0))));

	// Expiry: 3 days real, divided by time_scale in development; building anything resets it.
	FSVPlotState Plot;
	Plot.Owner = TEXT("alice");
	const int64 T0 = FDateTime(2027, 1, 1).GetTicks();
	TestTrue(TEXT("an empty claimed plot starts its timer (warn)"), UpdatePlotTimer(Plot, 0, T0));
	const double Expiry = PlotExpirySeconds(Data);
	TestEqual(TEXT("expiry is 3 days / time_scale"), Expiry, 3.0 * 86400.0 / Data.Server.TimeScale);
	TestFalse(TEXT("not expired just before the end"), PlotExpired(Data, Plot, T0 + int64((Expiry - 1.0) * ETimespan::TicksPerSecond)));
	TestTrue(TEXT("expired after the time"), PlotExpired(Data, Plot, T0 + int64((Expiry + 1.0) * ETimespan::TicksPerSecond)));
	UpdatePlotTimer(Plot, 1, T0 + 10);
	TestEqual(TEXT("building stops the timer"), Plot.EmptySinceTicks, int64(0));
	TestFalse(TEXT("a plot with buildings never expires"), PlotExpired(Data, Plot, T0 + int64(Expiry * 10.0 * ETimespan::TicksPerSecond)));
	TestTrue(TEXT("emptied again: the timer restarts from zero"), UpdatePlotTimer(Plot, 0, T0 + 1000));
	TestEqual(TEXT("restarted at the new time"), Plot.EmptySinceTicks, T0 + 1000);

	// Sun damage formula (GAME_SPEC 9.4): worn Scrap 24 h, perfect Prototype 48 h; no durability = full.
	const double Scale = Data.Server.TimeScale;
	TestEqual(TEXT("worn scrap lasts 24 h"), SunSurvivalSeconds(Data, TEXT("scrap"), 0.0) * Scale / 3600.0, 24.0, 1e-6);
	TestEqual(TEXT("perfect prototype lasts 48 h"), SunSurvivalSeconds(Data, TEXT("prototype"), 1.0) * Scale / 3600.0, 48.0, 1e-6);
	TestEqual(TEXT("military, full: 24 + 8 + 12"), SunSurvivalSeconds(Data, TEXT("military"), 1.0) * Scale / 3600.0, 44.0, 1e-6);
	TestEqual(TEXT("fresh"), SunLook(Data.SunDamage, 0.2), ESVSunLook::Fresh);
	TestEqual(TEXT("fading"), SunLook(Data.SunDamage, 0.6), ESVSunLook::Fading);
	TestEqual(TEXT("cracking"), SunLook(Data.SunDamage, 0.9), ESVSunLook::Cracking);

	// Decay: 1% per hour outside Anchors, 1% per 14 days in Anchors, scaled.
	TestEqual(TEXT("normal decay"), DecayPerSecond(Data, false, 100.0) * 3600.0 / Scale, 1.0, 1e-9);
	TestEqual(TEXT("Anchor decay is about 1% per 14 days"), DecayPerSecond(Data, true, 100.0) * 14.0 * 86400.0 / Scale, 1.0, 0.01);

	// Salvage half, repair the missing part.
	const FSVPieceDef* Wall = B.FindPiece(TEXT("wood_wall"));
	if (TestNotNull(TEXT("wood wall exists"), Wall))
	{
		const TArray<FSVItemCost> Back = Salvage(B, *Wall, 1.0);
		TestEqual(TEXT("salvage gives half"), Back.Num() == 1 ? Back[0].Count : -1, Wall->Cost[0].Count / 2);
		TestTrue(TEXT("nothing back from a ruin"), Salvage(B, *Wall, 0.0).IsEmpty());
		const TArray<FSVItemCost> Fix = RepairCost(*Wall, 0.5);
		TestEqual(TEXT("repairing half costs half"), Fix.Num() == 1 ? Fix[0].Count : -1, Wall->Cost[0].Count / 2);
		TestTrue(TEXT("a whole piece needs no repair"), RepairCost(*Wall, 1.0).IsEmpty());

		// Placement: a wall on the 1 m grid, yaw in 90 degree steps; its bounds follow the yaw.
		const FTransform T = Snap(B, *Wall, FVector(1234.0, 560.0, 0.0), 80.0);
		TestEqual(TEXT("snapped to the 1 m grid"), T.GetLocation(), FVector(1200.0, 600.0, 0.0));
		const FBox Bounds = PieceBoundsCm(*Wall, T);
		TestEqual(TEXT("turned wall runs along y"), Bounds.GetSize().Y, 400.0, 0.1);
		TestEqual(TEXT("turned wall is thin along x"), Bounds.GetSize().X, 30.0, 0.1);
		TestEqual(TEXT("wall stands on its base"), Bounds.Min.Z, 0.0, 0.1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVBuildCoreTest, "SolarVoid.Core.M5.CoreAndExplosives", SVTestFlags)
bool FSVBuildCoreTest::RunTest(const FString& Parameters)
{
	using namespace SolarVoid::BuildRules;
	FSVGameData Data;
	if (!LoadBuildData(*this, Data))
	{
		return false;
	}
	const FSVPieceDef* Core = Data.Building.FirstOfKind(ESVPieceKind::Core);
	TestNotNull(TEXT("building.json has a Core"), Core);

	// Owner ruling: one Core per plot, built first.
	FString Why;
	TestTrue(TEXT("a Core may go on a plot without one"), CoreAllows(ESVPieceKind::Core, false, Why));
	TestFalse(TEXT("a second Core is refused"), CoreAllows(ESVPieceKind::Core, true, Why));
	TestFalse(TEXT("a wall before the Core is refused"), CoreAllows(ESVPieceKind::Wall, false, Why));
	TestTrue(TEXT("a wall after the Core is fine"), CoreAllows(ESVPieceKind::Wall, true, Why));
	TestTrue(TEXT("the Claim Marker needs no Core"), CoreAllows(ESVPieceKind::ClaimMarker, false, Why));

	// Falling apart: within core_fall_apart_hours (time_scale applied), full health for every piece.
	const double Window = CoreFallApartSeconds(Data);
	TestEqual(TEXT("fall apart window is hours / time_scale"), Window, Data.Building.CoreFallApartHours * 3600.0 / Data.Server.TimeScale, 1e-6);
	TestEqual(TEXT("a full piece is gone exactly at the end of the window"), FallApartPerSecond(Data, 900.0) * Window, 900.0, 1e-6);

	const int64 T0 = FDateTime(2027, 1, 1).GetTicks();
	FSVPlotState Plot;
	OnCoreLost(Plot, T0);
	TestFalse(TEXT("an unowned plot does not fall apart"), Plot.IsFallingApart());
	Plot.Owner = TEXT("owner");
	OnCoreLost(Plot, T0);
	TestTrue(TEXT("an owned plot falls apart when its Core breaks"), Plot.IsFallingApart());
	const int64 Half = T0 + int64(Window * 0.5 * ETimespan::TicksPerSecond);
	TestEqual(TEXT("half the window left halfway"), FallApartSecondsLeft(Data, Plot, Half), Window * 0.5, 0.01);
	OnCoreLost(Plot, Half);
	TestEqual(TEXT("a second break does not restart the clock"), FallApartSecondsLeft(Data, Plot, Half), Window * 0.5, 0.01);
	TestFalse(TEXT("not lost while something stands"), LostToFallingApart(Plot, 3));
	TestTrue(TEXT("lost once nothing stands"), LostToFallingApart(Plot, 0));
	TestTrue(TEXT("a new Core stops it"), OnCoreBuilt(Plot));
	TestFalse(TEXT("no longer falling"), Plot.IsFallingApart());
	TestFalse(TEXT("an empty plot with a Core history is not lost by this rule"), LostToFallingApart(Plot, 0));
	TestFalse(TEXT("a Core on a whole base changes nothing"), OnCoreBuilt(Plot));

	// Explosives (owner ruling): never structures in Anchors; full damage at the centre, half at the edge, none beyond.
	TestFalse(TEXT("no structure damage in Anchors"), ExplosiveDamagesStructure(true));
	TestTrue(TEXT("structure damage elsewhere"), ExplosiveDamagesStructure(false));
	TestEqual(TEXT("centre"), ExplosionDamageAt(300.0, 400.0, 0.0), 300.0, 1e-6);
	TestEqual(TEXT("edge"), ExplosionDamageAt(300.0, 400.0, 400.0), 150.0, 1e-6);
	TestEqual(TEXT("beyond"), ExplosionDamageAt(300.0, 400.0, 401.0), 0.0, 1e-6);
	return true;
}

#endif
