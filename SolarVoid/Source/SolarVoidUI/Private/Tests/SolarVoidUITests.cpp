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
	TestEqual(TEXT("zone status"), ZoneStatus(FZoneCoord(2, 3), TEXT("town"), EZoneState::Settled, EDeadZone::None), FString(TEXT("Zone 2, 3  Town  -  Settled")));
	TestEqual(TEXT("grey zone status"), ZoneStatus(FZoneCoord(0, 0), TEXT("town"), EZoneState::Fresh, EDeadZone::Grey), FString(TEXT("Zone 0, 0  Town  -  Fresh  GREY ZONE")));
	TestEqual(TEXT("fade countdown rounds up"), FadeCountdown(7.2), FString(TEXT("FADE - collapse in 0:08")));
	TestEqual(TEXT("fade countdown minutes"), FadeCountdown(600.0), FString(TEXT("FADE - collapse in 10:00")));
	// M6.8 subtitles say where a sound came from, relative to where the player faces.
	const FVector Me(1000.0, 1000.0, 0.0);
	TestEqual(TEXT("subtitle ahead"), SoundSubtitle(TEXT("Shot"), Me, 0.0, Me + FVector(500.0, 50.0, 0.0)), FString(TEXT("[Shot] ahead")));
	TestEqual(TEXT("subtitle behind"), SoundSubtitle(TEXT("Shot"), Me, 0.0, Me + FVector(-500.0, 0.0, 0.0)), FString(TEXT("[Shot] behind you")));
	TestEqual(TEXT("subtitle right (+Y is right of +X in Unreal)"), SoundSubtitle(TEXT("Shot"), Me, 0.0, Me + FVector(0.0, 500.0, 0.0)), FString(TEXT("[Shot] to the right")));
	TestEqual(TEXT("subtitle left after turning"), SoundSubtitle(TEXT("Shot"), Me, 90.0, Me + FVector(500.0, 0.0, 0.0)), FString(TEXT("[Shot] to the left")));
	TestEqual(TEXT("subtitle on top of me"), SoundSubtitle(TEXT("Shot"), Me, 0.0, Me + FVector(0.0, 0.0, 300.0)), FString(TEXT("[Shot]")));
	return true;
}

#endif
