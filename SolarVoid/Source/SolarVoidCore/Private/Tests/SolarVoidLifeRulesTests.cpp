#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVLifeRules.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeRulesTest, "SolarVoid.Core.Life.ExposureHungerFeeding", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter)
bool FSVLifeRulesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
	{
		AddError(TEXT("Data/ did not load"));
		return false;
	}
	using namespace SolarVoid::Life;
	const double Scale = Data.Server.TimeScale;

	// GAME_SPEC 3.5: 20 min outdoors by day, 200 min at night; every duration divided by the time scale (owner ruling).
	TestEqual(TEXT("day: 20 minutes, time-scaled"), SecondsToTurn(Data, true, false, 1.0), 20.0 * 60.0 / Scale, 1e-6);
	TestEqual(TEXT("night: 200 minutes, time-scaled"), SecondsToTurn(Data, false, false, 1.0), 200.0 * 60.0 / Scale, 1e-6);
	TestTrue(TEXT("people turn far more slowly at night (10x)"), SecondsToTurn(Data, false, false, 1.0) >= 9.99 * SecondsToTurn(Data, true, false, 1.0));
	// Owner ruling: buildings give no protection.
	TestEqual(TEXT("indoors is no safer than outdoors"), SecondsToTurn(Data, true, true, 1.0), SecondsToTurn(Data, true, false, 1.0), 1e-6);

	// GAME_SPEC 3.5: each person's rate varies by up to 30%; 5% resist (5.6).
	double MinScale = 10.0;
	double MaxScale = 0.0;
	int32 Resist = 0;
	const int32 Count = 20000;
	for (int32 K = 0; K < Count; ++K)
	{
		const double S = PersonRateScale(Data, uint64(K) * 7919u + 3u);
		MinScale = FMath::Min(MinScale, S);
		MaxScale = FMath::Max(MaxScale, S);
		Resist += ResistsSun(Data, uint64(K) * 104729u + 11u) ? 1 : 0;
	}
	TestTrue(TEXT("rate variance stays within +/-30%"), MinScale >= 0.7 - 1e-9 && MaxScale <= 1.3 + 1e-9);
	TestTrue(TEXT("rate variance uses most of the range"), MinScale < 0.72 && MaxScale > 1.28);
	TestTrue(TEXT("about 5% resist the sun"), FMath::Abs(double(Resist) / Count - Data.Echoes.People.ResistShare) < 0.01);
	TestEqual(TEXT("same seed, same rate"), PersonRateScale(Data, 42), PersonRateScale(Data, 42));

	// Hunger drains like Stability (owner ruling), time-scaled; feeding refills it, capped.
	TestEqual(TEXT("hunger empties in minutes_to_empty_scaled / time scale"),
		Data.Echoes.Sim.HungerMax / HungerDrainPerSecond(Data), Data.Echoes.Sim.HungerMinutesToEmptyScaled * 60.0 / Scale, 1e-6);
	TestEqual(TEXT("feeding refills hunger"), HungerAfterFeeding(Data, 0.0, 5.0), FMath::Min(Data.Echoes.Sim.HungerMax, 5.0 * Data.Echoes.Sim.HungerPerBiomass), 1e-6);
	TestEqual(TEXT("hunger is capped"), HungerAfterFeeding(Data, Data.Echoes.Sim.HungerMax, 100.0), Data.Echoes.Sim.HungerMax, 1e-6);

	// GAME_SPEC 5.2 Biomass, x0.25 at night (3.5). Ordinary people count as survivors (owner ruling).
	TestEqual(TEXT("animal 5"), PreyBiomass(Data, true, false), 5.0, 1e-9);
	TestEqual(TEXT("person 15"), PreyBiomass(Data, false, false), 15.0, 1e-9);
	TestEqual(TEXT("person at night x0.25"), PreyBiomass(Data, false, true), 15.0 * 0.25, 1e-9);
	TestEqual(TEXT("another Echo: 25% of its Biomass"), EchoBiomass(Data, 100.0, false), 25.0, 1e-9);
	TestEqual(TEXT("another Echo: at least 3"), EchoBiomass(Data, 2.0, false), 3.0, 1e-9);
	TestEqual(TEXT("the Fade counts as critical for home limits"), HomeLimitKey(EZoneState::Fade), FName(TEXT("critical")));
	return true;
}

#endif
