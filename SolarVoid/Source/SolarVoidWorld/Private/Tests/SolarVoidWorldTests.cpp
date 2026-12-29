#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVZoneGrid.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVWorldZoneGridTest, "SolarVoid.World.ZoneGrid", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter)
bool FSVWorldZoneGridTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
	{
		AddError(TEXT("Data/ did not load"));
		return false;
	}
	const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
	TestEqual(TEXT("zone size comes from server.json (256 m)"), Grid.ZoneSizeCm(), 25600.0);

	TestEqual(TEXT("origin is zone (0,0)"), Grid.WorldToZone(FVector(0, 0, 0)), FZoneCoord(0, 0));
	TestEqual(TEXT("just inside the far edge"), Grid.WorldToZone(FVector(25599.0, 25599.0, 0)), FZoneCoord(0, 0));
	TestEqual(TEXT("on the far edge is the next zone"), Grid.WorldToZone(FVector(25600.0, 0, 0)), FZoneCoord(1, 0));
	TestEqual(TEXT("negative coordinates round down"), Grid.WorldToZone(FVector(-1.0, -1.0, 0)), FZoneCoord(-1, -1));
	TestEqual(TEXT("centre maps back to its zone"), Grid.WorldToZone(Grid.ZoneCentre(FZoneCoord(3, -2))), FZoneCoord(3, -2));

	TestTrue(TEXT("edge neighbours"), FSVZoneGrid::AreNeighbours(FZoneCoord(2, 2), FZoneCoord(2, 3)));
	TestFalse(TEXT("corners are not neighbours"), FSVZoneGrid::AreNeighbours(FZoneCoord(2, 2), FZoneCoord(3, 3)));
	TestFalse(TEXT("a zone is not its own neighbour"), FSVZoneGrid::AreNeighbours(FZoneCoord(2, 2), FZoneCoord(2, 2)));
	return true;
}

#endif
