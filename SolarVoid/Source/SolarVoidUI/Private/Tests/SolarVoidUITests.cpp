#include "Misc/AutomationTest.h"
#include "SVHudText.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVUIHudTextTest, "SolarVoid.UI.HudText", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FSVUIHudTextTest::RunTest(const FString& Parameters)
{
	using namespace SolarVoid::HudText;
	TestEqual(TEXT("new character"), LivesRemaining(99), FString(TEXT("99 lives remaining")));
	TestEqual(TEXT("one left"), LivesRemaining(1), FString(TEXT("1 life remaining")));
	TestEqual(TEXT("last life is still shown as remaining"), LivesRemaining(0), FString(TEXT("0 lives remaining")));
	TestEqual(TEXT("zone label"), Zone(FZoneCoord(2, -1)), FString(TEXT("Zone 2, -1")));
	TestEqual(TEXT("client role"), NetRole(NM_Client), FString(TEXT("Connected to server")));
	return true;
}

#endif
