#include "Misc/AutomationTest.h"
#include "SVEchoStages.h"
#include "SVGameData.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVCreaturesStagesTest, "SolarVoid.Creatures.StagesAndLimits", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter)
bool FSVCreaturesStagesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
	{
		AddError(TEXT("Data/ did not load"));
		return false;
	}
	using namespace SolarVoid::Echo;
	// The spec's limits with every stage enabled (Milestone 6); the M2 cap is checked below.
	FSVEchoData E = Data.Echoes;
	E.MaxStageEnabled = E.Stages.Num();

	// GAME_SPEC 5.1 thresholds: 0, 10, 40, 150, 600, 2500.
	TestEqual(TEXT("0 Biomass is Stage 1"), StageForBiomass(E, 0), 1);
	TestEqual(TEXT("9.9 Biomass is still Stage 1"), StageForBiomass(E, 9.9), 1);
	TestEqual(TEXT("10 Biomass is Stage 2"), StageForBiomass(E, 10), 2);
	TestEqual(TEXT("2500 Biomass is Stage 6"), StageForBiomass(E, 2500), 6);

	// GAME_SPEC 5.3: limited at home by zone state, unlimited after escaping.
	TestEqual(TEXT("Fresh home caps at 2"), EffectiveStage(E, 2500, TEXT("fresh"), false), 2);
	TestEqual(TEXT("Overrun home caps at 4"), EffectiveStage(E, 2500, TEXT("overrun"), false), 4);
	TestEqual(TEXT("escaped Echo is not capped"), EffectiveStage(E, 2500, TEXT("fresh"), true), 6);
	TestEqual(TEXT("cap keeps Biomass, below-cap unaffected"), EffectiveStage(E, 40, TEXT("critical"), false), 3);

	// M2 builds stages 1-3 only (echoes.json max_stage_enabled): Biomass keeps accumulating, the stage waits.
	TestEqual(TEXT("max_stage_enabled caps an escaped Echo"), EffectiveStage(Data.Echoes, 2500, TEXT("fresh"), true), Data.Echoes.MaxStageEnabled);
	TestEqual(TEXT("max_stage_enabled caps a Critical home"), EffectiveStage(Data.Echoes, 2500, TEXT("critical"), false), Data.Echoes.MaxStageEnabled);
	TestEqual(TEXT("home limit still applies below the cap"), EffectiveStage(Data.Echoes, 2500, TEXT("fresh"), false), 2);

	// GAME_SPEC 5.1: armour and weak points.
	TestEqual(TEXT("Brute armour 25%"), DamageTaken(E, 4, 100.0, false), 75.0);
	TestEqual(TEXT("weak point ignores armour, x2"), DamageTaken(E, 4, 100.0, true), 200.0);
	return true;
}

#endif
