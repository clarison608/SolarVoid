#include "Misc/AutomationTest.h"
#include "SVSupportGraph.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVBuildSupportGraphTest, "SolarVoid.Build.SupportGraph", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter)
bool FSVBuildSupportGraphTest::RunTest(const FString& Parameters)
{
	// Two pillars on foundations holding a beam, with a lamp hanging off the beam.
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
	Graph.Connect(Beam, Lamp);

	TestTrue(TEXT("intact structure is fully supported"), Graph.FindUnsupported().IsEmpty());

	Graph.RemovePiece(PillarA);
	TestTrue(TEXT("one pillar still holds the beam"), Graph.FindUnsupported().IsEmpty());

	Graph.RemovePiece(PillarB);
	TestEqual(TEXT("beam and lamp fall when both pillars go"), Graph.FindUnsupported(), TArray<FSVSupportGraph::FPieceId>{ Beam, Lamp });

	const auto Floating = Graph.AddPiece(false);
	TestTrue(TEXT("a piece with no links is unsupported"), Graph.FindUnsupported().Contains(Floating));
	return true;
}

#endif
