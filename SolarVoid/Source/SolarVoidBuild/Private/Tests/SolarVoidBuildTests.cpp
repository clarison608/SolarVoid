#include "Misc/AutomationTest.h"
#include "SVSupportGraph.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVBuildSupportGraphTest, "SolarVoid.Build.SupportGraph", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter)
bool FSVBuildSupportGraphTest::RunTest(const FString& Parameters)
{
	using ELink = FSVSupportGraph::ELink;

	// Two pillars on foundations holding a beam, with a lamp hanging off the beam.
	{
		FSVSupportGraph Graph;
		const auto FoundationA = Graph.AddPiece(true);
		const auto FoundationB = Graph.AddPiece(true);
		const auto PillarA = Graph.AddPiece(false);
		const auto PillarB = Graph.AddPiece(false);
		const auto Beam = Graph.AddPiece(false);
		const auto Lamp = Graph.AddPiece(false);
		Graph.Connect(FoundationA, PillarA);
		Graph.Connect(FoundationB, PillarB);
		Graph.Connect(PillarA, Beam);
		Graph.Connect(PillarB, Beam);
		Graph.Connect(Lamp, Beam); // the lamp hangs below the beam

		TestTrue(TEXT("intact structure is fully supported"), Graph.FindUnsupported().IsEmpty());
		Graph.RemovePiece(PillarA);
		TestTrue(TEXT("one pillar still holds the beam"), Graph.FindUnsupported().IsEmpty());
		Graph.RemovePiece(PillarB);
		TestEqual(TEXT("beam and lamp fall when both pillars go"), Graph.FindUnsupported(), TArray<FSVSupportGraph::FPieceId>{ Beam, Lamp });

		const auto Floating = Graph.AddPiece(false);
		TestTrue(TEXT("a piece with no links is unsupported"), Graph.FindUnsupported().Contains(Floating));
	}

	// Cantilever: a row of 4 ground-floor cells, only the first on a foundation, each with a cell on top.
	{
		FSVSupportGraph Graph;
		TArray<FSVSupportGraph::FPieceId> Ground;
		TArray<FSVSupportGraph::FPieceId> Upper;
		for (int32 I = 0; I < 4; ++I)
		{
			Ground.Add(Graph.AddPiece(I == 0));
			Upper.Add(Graph.AddPiece(false));
			Graph.Connect(Ground[I], Upper[I], ELink::Vertical);
			if (I > 0)
			{
				Graph.Connect(Ground[I - 1], Ground[I], ELink::Horizontal);
				Graph.Connect(Upper[I - 1], Upper[I], ELink::Horizontal);
			}
		}
		TestEqual(TEXT("unlimited span: everything stands"), Graph.FindUnsupported().Num(), 0);
		// Span 1: ground[1] reaches one step out and upper[1] rests on it; columns 2 and 3 are too far out.
		const TArray<FSVSupportGraph::FPieceId> Fallen = Graph.FindUnsupported(1);
		TestEqual(TEXT("span 1: columns 2 and 3 fall"), Fallen, TArray<FSVSupportGraph::FPieceId>{ Ground[2], Upper[2], Ground[3], Upper[3] });
		TestEqual(TEXT("span 0: only the founded column stands"), Graph.FindUnsupported(0).Num(), 6);

		Graph.SetGrounded(Ground[0], false);
		TestEqual(TEXT("cutting the only foundation drops everything"), Graph.FindUnsupported(1).Num(), 8);
	}
	return true;
}

#endif
