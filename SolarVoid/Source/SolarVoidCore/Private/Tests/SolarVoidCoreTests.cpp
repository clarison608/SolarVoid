#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SVGameData.h"
#include "SVRules.h"
#include "SVSeed.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	/** The real Data/ files, keyed by name, so a test can break one of them. */
	TMap<FString, FString> ReadRealDataFiles()
	{
		TMap<FString, FString> Files;
		const FString Dir = FSVGameData::DefaultDataDirectory();
		for (const FString& Name : FSVGameData::RequiredFiles())
		{
			FString Text;
			FFileHelper::LoadFileToString(Text, *FPaths::Combine(Dir, Name + TEXT(".json")));
			Files.Add(Name, Text);
		}
		return Files;
	}

	bool AnyErrorContains(const TArray<FString>& Errors, const FString& Needle)
	{
		return Errors.ContainsByPredicate([&Needle](const FString& E) { return E.Contains(Needle); });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVCoreDataLoadsTest, "SolarVoid.Core.Data.RealFilesValidate", SVTestFlags)
bool FSVCoreDataLoadsTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	const bool bOk = Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors);
	for (const FString& Error : Errors)
	{
		AddError(Error);
	}
	TestTrue(TEXT("Data/ loads and validates"), bOk);
	TestEqual(TEXT("six Echo stages"), Data.Echoes.Stages.Num(), 6);
	TestEqual(TEXT("prototype zone size"), Data.Server.ZoneSizeMeters, 256.0);
	TestEqual(TEXT("new character lives"), Data.Progression.LivesStartRemaining, 99);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVCoreDataValidationTest, "SolarVoid.Core.Data.ValidationCatchesErrors", SVTestFlags)
bool FSVCoreDataValidationTest::RunTest(const FString& Parameters)
{
	// Missing reference: player uses a visual that does not exist.
	{
		TMap<FString, FString> Files = ReadRealDataFiles();
		Files["player"].ReplaceInline(TEXT("\"visual_id\": \"player\""), TEXT("\"visual_id\": \"no_such_visual\""));
		FSVGameData Data;
		TArray<FString> Errors;
		TestFalse(TEXT("missing reference fails"), Data.LoadFromStrings(Files, Errors));
		TestTrue(TEXT("missing reference reported"), AnyErrorContains(Errors, TEXT("no_such_visual")));
	}
	// Negative value.
	{
		TMap<FString, FString> Files = ReadRealDataFiles();
		Files["server"].ReplaceInline(TEXT("\"void_minutes\": 30.0"), TEXT("\"void_minutes\": -5"));
		FSVGameData Data;
		TArray<FString> Errors;
		TestFalse(TEXT("negative value fails"), Data.LoadFromStrings(Files, Errors));
		TestTrue(TEXT("negative value reported"), AnyErrorContains(Errors, TEXT("void_minutes: negative value")));
	}
	// Thresholds out of order: Stalker needs less Biomass than Walker.
	{
		TMap<FString, FString> Files = ReadRealDataFiles();
		Files["echoes"].ReplaceInline(TEXT("\"biomass\": 40,"), TEXT("\"biomass\": 5,"));
		FSVGameData Data;
		TArray<FString> Errors;
		TestFalse(TEXT("out-of-order thresholds fail"), Data.LoadFromStrings(Files, Errors));
		TestTrue(TEXT("out-of-order thresholds reported"), AnyErrorContains(Errors, TEXT("thresholds out of order")));
	}
	// Loot table with no weight.
	{
		TMap<FString, FString> Files = ReadRealDataFiles();
		Files.Add(TEXT("loot_tables"), TEXT("{ \"version\": 1, \"tables\": [ { \"id\": \"empty_crate\", \"entries\": [ { \"item\": \"bandage\", \"weight\": 0 } ] } ] }"));
		FSVGameData Data;
		TArray<FString> Errors;
		TestFalse(TEXT("weightless loot table fails"), Data.LoadFromStrings(Files, Errors));
		TestTrue(TEXT("weightless loot table reported"), AnyErrorContains(Errors, TEXT("'empty_crate' has no weight")));
	}
	// Missing file.
	{
		TMap<FString, FString> Files = ReadRealDataFiles();
		Files.Remove(TEXT("sun"));
		FSVGameData Data;
		TArray<FString> Errors;
		TestFalse(TEXT("missing file fails"), Data.LoadFromStrings(Files, Errors));
		TestTrue(TEXT("missing file reported"), AnyErrorContains(Errors, TEXT("sun.json: missing file")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVCoreSeedTest, "SolarVoid.Core.Seed.Deterministic", SVTestFlags)
bool FSVCoreSeedTest::RunTest(const FString& Parameters)
{
	using namespace SolarVoid::Seed;
	const uint64 World = 20261229;
	TestEqual(TEXT("same inputs, same seed"), ZoneSeed(World, FZoneCoord(2, 3), 1), ZoneSeed(World, FZoneCoord(2, 3), 1));
	TestNotEqual(TEXT("new generation, new seed"), ZoneSeed(World, FZoneCoord(2, 3), 1), ZoneSeed(World, FZoneCoord(2, 3), 2));
	TestNotEqual(TEXT("X and Y are not interchangeable"), ZoneSeed(World, FZoneCoord(2, 3), 1), ZoneSeed(World, FZoneCoord(3, 2), 1));
	TestNotEqual(TEXT("streams differ"), StreamSeed(1234, EStream::Terrain), StreamSeed(1234, EStream::Loot));
	TestEqual(TEXT("border seed ignores order"), BorderSeed(World, FZoneCoord(0, 0), FZoneCoord(1, 0)), BorderSeed(World, FZoneCoord(1, 0), FZoneCoord(0, 0)));

	// Pinned value: if this changes, every saved world's layout changes. Only update it with a generator version bump.
	TestEqual(TEXT("SplitMix64 reference value"), Mix(0), 0xE220A8397B1DCDAFull);

	FSVRandom A(42);
	FSVRandom B(42);
	bool bSame = true;
	for (int32 I = 0; I < 100; ++I)
	{
		const int32 RA = A.RangeInt(-5, 5);
		bSame &= RA == B.RangeInt(-5, 5);
		if (RA < -5 || RA > 5)
		{
			AddError(FString::Printf(TEXT("RangeInt out of range: %d"), RA));
		}
	}
	TestTrue(TEXT("same seed, same sequence"), bSame);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVCoreLivesAndProgressionTest, "SolarVoid.Core.Rules.LivesAndProgression", SVTestFlags)
bool FSVCoreLivesAndProgressionTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
	{
		AddError(TEXT("Data/ did not load"));
		return false;
	}
	const FSVProgressionData& P = Data.Progression;

	// GAME_SPEC 6.3: 99 remaining at start; reaching 0 is not final; dying at 0 is. That is the 100th death.
	FSVLives Lives = FSVLives::NewCharacter(P);
	TestEqual(TEXT("new character shows 99 remaining"), Lives.LivesRemaining, 99);
	TestFalse(TEXT("gaining a life at 99 does nothing"), Lives.GainLife());
	int32 Deaths = 0;
	FSVLives::EDeathResult Result = FSVLives::EDeathResult::Respawn;
	while (Result == FSVLives::EDeathResult::Respawn && Deaths < 1000)
	{
		Result = Lives.RecordDeath();
		++Deaths;
		if (Deaths == 99)
		{
			TestEqual(TEXT("after 99 deaths, 0 remaining and still playing"), Lives.LivesRemaining, 0);
			TestEqual(TEXT("99th death respawns"), Result, FSVLives::EDeathResult::Respawn);
		}
	}
	TestEqual(TEXT("final death is the 100th death"), Deaths, 100);

	// GAME_SPEC 7.1 table.
	using namespace SolarVoid::Progression;
	struct FRow { int32 Value; int64 ToNext; int64 TotalFromStart; };
	const FRow Rows[] = { { 2, 14, 0 }, { 5, 56, 80 }, { 10, 158, 550 }, { 20, 447, 3350 }, { 50, 1768, 34469 }, { 99, 4925, 192575 } };
	for (const FRow& Row : Rows)
	{
		TestEqual(FString::Printf(TEXT("progress to next at %d"), Row.Value), ProgressToNext(P, Row.Value), Row.ToNext);
		TestEqual(FString::Printf(TEXT("total from start to %d"), Row.Value), TotalProgress(P, P.AttributeStart, Row.Value), Row.TotalFromStart);
	}

	// GAME_SPEC 7.2: a new character totals 10 and is level 1; max level is 50.
	TestEqual(TEXT("new character level"), Level(P, P.AttributeStart * P.Attributes.Num()), 1);
	TestEqual(TEXT("max level"), Level(P, P.AttributeCap * P.Attributes.Num()), 50);
	TestEqual(TEXT("level rounds down"), Level(P, 19), 1);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
