// M3 "Survival and progression" rules (GAME_SPEC 6, 7, 8): vitals, level, kill credit, inventory and loot, lives, memorials, login.

#include "Dom/JsonObject.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SVCharacterRecord.h"
#include "SVGameData.h"
#include "SVInventory.h"
#include "SVPlayerRules.h"
#include "SVSeed.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	bool LoadData(FAutomationTestBase& Test, FSVGameData& Data)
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

	FSVAttributeSet WithValues(const FSVGameData& Data, std::initializer_list<int32> Values)
	{
		FSVAttributeSet A = FSVAttributeSet::NewCharacter(Data);
		int32 I = 0;
		for (const int32 V : Values)
		{
			A.Values[I++] = V;
		}
		return A;
	}

	FSVAccount NewAccount(const FSVGameData& Data, FSVCharacterRecord*& Out)
	{
		FSVAccount Account;
		Account.Name = TEXT("tester");
		Account.CharacterSlots = 1;
		SolarVoid::Characters::Create(Data, Account, TEXT("Tess"), Data.Region.Name, FGuid::NewGuid(), FDateTime(2026, 12, 30), Out);
		return Account;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM3VitalsTest, "SolarVoid.Core.M3.Vitals", SVTestFlags)
bool FSVM3VitalsTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::PlayerRules;
	const FSVPlayerData::FSurvival& S = Data.Player.Survival;
	const FSVAttributeSet A = FSVAttributeSet::NewCharacter(Data);
	const FSVVitals Full = FSVVitals::Full(Data, A);
	TestEqual(TEXT("a new character has base Health"), Full.Health, S.HealthBase, 1e-9);
	TestEqual(TEXT("a new character has full Stability"), Full.Stability, S.StabilityMax, 1e-9);

	// Stability empties in stability_minutes_to_empty_scaled / time scale at level 1 in a normal zone (owner ruling: time scales).
	const double EmptyS = S.StabilityMinutesToEmptyScaled * 60.0 / Data.Server.TimeScale;
	TestEqual(TEXT("Stability drain matches the data"), StabilityDrainPerSecond(Data, A, 1.0), S.StabilityMax / EmptyS, 1e-9);
	TestEqual(TEXT("no Stability drain in an Anchor"), StabilityDrainPerSecond(Data, A, 0.0), 0.0, 1e-12);
	TestEqual(TEXT("grey zones drain 3x"), StabilityDrainPerSecond(Data, A, 3.0), 3.0 * StabilityDrainPerSecond(Data, A, 1.0), 1e-9);
	TestTrue(TEXT("higher levels need more upkeep"), StabilityDrainPerSecond(Data, WithValues(Data, { 10, 10, 2, 2, 2 }), 1.0) > StabilityDrainPerSecond(Data, A, 1.0));
	TestTrue(TEXT("Resolve lowers the drain"), StabilityDrainPerSecond(Data, WithValues(Data, { 2, 2, 2, 2, 12 }), 1.0) < StabilityDrainPerSecond(Data, WithValues(Data, { 12, 2, 2, 2, 2 }), 1.0));

	// Owner ruling 2026-12-30: hunger and thirst exist but lose nothing while debugging.
	TestEqual(TEXT("hunger loss is zero"), HungerDrainPerSecond(Data), 0.0, 1e-12);
	TestEqual(TEXT("thirst loss is zero"), ThirstDrainPerSecond(Data), 0.0, 1e-12);

	// Simulate: Stability empties, then Health falls 1 per second until death.
	FSVVitals V = Full;
	FSVVitalsContext Normal;
	double T = 0.0;
	bool bDied = false;
	while (!bDied && T < EmptyS + 1000.0)
	{
		bDied = TickVitals(Data, A, V, Normal, 0.1);
		T += 0.1;
	}
	TestTrue(TEXT("0 Stability is fatal"), bDied);
	TestTrue(TEXT("death comes after Stability empties plus Health at 1/s"), T > EmptyS && T < EmptyS + S.HealthBase / S.ZeroStabilityHealthLossPerS + 2.0);
	TestEqual(TEXT("Hunger did not change"), V.Hunger, Full.Hunger, 1e-9);

	// Regeneration only up to the cap; Mend can go above it.
	FSVVitals Hurt = Full;
	Hurt.Health = 10.0;
	FSVVitalsContext Anchor;
	Anchor.ZoneStabilityMultiplier = 0.0;
	for (int32 K = 0; K < 10000; ++K)
	{
		TickVitals(Data, A, Hurt, Anchor, 0.1);
	}
	TestEqual(TEXT("Health regenerates only to the cap"), Hurt.Health, S.HealthRegenCap, 1e-6);
	FSVVitalsContext Mend = Anchor;
	Mend.HealPerS = 10.0;
	TickVitals(Data, A, Hurt, Mend, 2.0);
	TestTrue(TEXT("healing effects go above the cap"), Hurt.Health > S.HealthRegenCap + 15.0);

	// Below 25 Stability the maximum Health halves; below 50 the hands shake.
	TestEqual(TEXT("max Health halves below the threshold"), MaxHealth(Data, A, S.HalfHealthBelow - 1.0), MaxHealth(Data, A, S.StabilityMax) * 0.5, 1e-9);
	FSVVitals Low = Full;
	Low.Stability = S.TremorBelow - 1.0;
	TestTrue(TEXT("tremor below 50"), HasTremor(Data, Low));
	Low.Stability = S.TremorBelow + 1.0;
	TestFalse(TEXT("no tremor above 50"), HasTremor(Data, Low));

	// Catalyst restores Stability, capped.
	FSVVitals Drained = Full;
	Drained.Stability = 10.0;
	UseCatalyst(Data, Drained);
	TestEqual(TEXT("Catalyst restores Stability"), Drained.Stability, 10.0 + S.CatalystRestoresStability, 1e-9);
	for (int32 K = 0; K < 10; ++K)
	{
		UseCatalyst(Data, Drained);
	}
	TestEqual(TEXT("Stability is capped"), Drained.Stability, S.StabilityMax, 1e-9);

	// Sprinting spends stamina; spending is refused when there is not enough.
	FSVVitals Runner = Full;
	TestTrue(TEXT("stamina can be spent"), SpendStamina(Data, Runner, 10.0));
	TestFalse(TEXT("not more than there is"), SpendStamina(Data, Runner, 1000.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM3LevelTest, "SolarVoid.Core.M3.LevelIsTotalOverTen", SVTestFlags)
bool FSVM3LevelTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	// Done-when: level always equals total attributes / 10, rounded down - for every set of values and after every gain.
	FSVRandom Rng(20261230);
	int32 Mismatches = 0;
	for (int32 K = 0; K < 2000; ++K)
	{
		FSVAttributeSet A = FSVAttributeSet::NewCharacter(Data);
		for (int32 Step = 0; Step < 30; ++Step)
		{
			const int32 Index = int32(Rng.NextU64() % uint64(A.Values.Num()));
			A.AddProgress(Data, Index, double(Rng.NextU64() % 200) * 0.5);
			if (A.Level(Data) != A.Sum() / Data.Progression.LevelDivisor)
			{
				++Mismatches;
			}
		}
	}
	TestEqual(TEXT("level == floor(sum / 10) every time"), Mismatches, 0);
	const FSVAttributeSet New = FSVAttributeSet::NewCharacter(Data);
	TestEqual(TEXT("a new character is level 1 (5 x 2 = 10)"), New.Level(Data), 1);
	FSVAttributeSet A = New;
	A.Set(Data, TEXT("strength"), 9);
	TestEqual(TEXT("sum 17 -> level 1"), A.Level(Data), 1);
	A.Set(Data, TEXT("endurance"), 5);
	TestEqual(TEXT("sum 20 -> level 2"), A.Level(Data), 2);
	A.Set(Data, TEXT("strength"), 1000);
	TestEqual(TEXT("attributes are capped"), A.Get(Data, TEXT("strength")), Data.Progression.AttributeCap);
	// Thresholds: progress needed grows with the value.
	FSVAttributeSet B = New;
	const int32 Gained = B.AddProgress(Data, 0, 1.0e6);
	TestTrue(TEXT("a large gain crosses several thresholds"), Gained > 5);
	TestTrue(TEXT("but never past the cap"), B.Values[0] <= Data.Progression.AttributeCap);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM3KillCreditTest, "SolarVoid.Core.M3.KillCredit", SVTestFlags)
bool FSVM3KillCreditTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::KillCredit;
	const int32 Str = Data.Progression.AttributeIndex(TEXT("strength"));
	const int32 End = Data.Progression.AttributeIndex(TEXT("endurance"));
	const int32 Agi = Data.Progression.AttributeIndex(TEXT("agility"));
	const int32 Per = Data.Progression.AttributeIndex(TEXT("perception"));
	const double Stage1 = Data.Progression.KillProgressByStage[0];
	auto NoCutoff = [](const FString&) -> const FSVAttributeSet* { return nullptr; };
	auto One = [](ESVHitMethod Method, double Damage) { FSVDamageShare S; S.PlayerKey = TEXT("a"); S.ByMethod.Add(Method, Damage); return TArray<FSVDamageShare>{ S }; };

	// Done-when: melee, running melee and firearms raise the right attributes (GAME_SPEC 7.1 table).
	{
		const TArray<double> P = Progress(Data, 1, One(ESVHitMethod::Melee, 30.0), NoCutoff).FindRef(TEXT("a"));
		TestEqual(TEXT("melee: 60% Strength"), P[Str], Stage1 * 0.6, 1e-9);
		TestEqual(TEXT("melee: 40% Endurance"), P[End], Stage1 * 0.4, 1e-9);
		TestEqual(TEXT("melee: no Perception"), P[Per], 0.0, 1e-12);
	}
	{
		const TArray<double> P = Progress(Data, 1, One(ESVHitMethod::MeleeRunning, 30.0), NoCutoff).FindRef(TEXT("a"));
		TestEqual(TEXT("running melee: 45% Strength"), P[Str], Stage1 * 0.45, 1e-9);
		TestEqual(TEXT("running melee: 30% Endurance"), P[End], Stage1 * 0.30, 1e-9);
		TestEqual(TEXT("running melee: 25% Agility"), P[Agi], Stage1 * 0.25, 1e-9);
	}
	{
		const TArray<double> P = Progress(Data, 1, One(ESVHitMethod::FirearmStanding, 30.0), NoCutoff).FindRef(TEXT("a"));
		TestEqual(TEXT("firearm standing: all Perception"), P[Per], Stage1, 1e-9);
		TestEqual(TEXT("firearm standing: no Strength"), P[Str], 0.0, 1e-12);
	}
	{
		const TArray<double> P = Progress(Data, 1, One(ESVHitMethod::FirearmMoving, 30.0), NoCutoff).FindRef(TEXT("a"));
		TestEqual(TEXT("firearm moving: 25% Agility"), P[Agi], Stage1 * 0.25, 1e-9);
		TestEqual(TEXT("firearm moving: 75% Perception"), P[Per], Stage1 * 0.75, 1e-9);
	}
	{
		const TArray<double> P = Progress(Data, 1, One(ESVHitMethod::StealthKill, 30.0), NoCutoff).FindRef(TEXT("a"));
		TestEqual(TEXT("stealth kill: 60% Agility"), P[Agi], Stage1 * 0.6, 1e-9);
	}
	// Two players, 3:1 damage; one player mixing methods.
	{
		FSVDamageShare A;
		A.PlayerKey = TEXT("a");
		A.ByMethod.Add(ESVHitMethod::Melee, 30.0);
		A.ByMethod.Add(ESVHitMethod::FirearmStanding, 30.0);
		FSVDamageShare B;
		B.PlayerKey = TEXT("b");
		B.ByMethod.Add(ESVHitMethod::FirearmStanding, 20.0);
		const TMap<FString, TArray<double>> P = Progress(Data, 2, { A, B }, NoCutoff);
		const double Stage2 = Data.Progression.KillProgressByStage[1];
		TestEqual(TEXT("A's melee half of 75%"), P.FindRef(TEXT("a"))[Str], Stage2 * 0.75 * 0.5 * 0.6, 1e-9);
		TestEqual(TEXT("A's firearm half of 75%"), P.FindRef(TEXT("a"))[Per], Stage2 * 0.75 * 0.5, 1e-9);
		TestEqual(TEXT("B's 25%"), P.FindRef(TEXT("b"))[Per], Stage2 * 0.25, 1e-9);
	}
	// Stage 1 stops giving progress to attributes at 20 (GAME_SPEC 7.1).
	{
		const FSVAttributeSet Strong = WithValues(Data, { 20, 2, 2, 2, 2 });
		const TArray<double> P = Progress(Data, 1, One(ESVHitMethod::Melee, 30.0), [&Strong](const FString&) { return &Strong; }).FindRef(TEXT("a"));
		TestEqual(TEXT("Strength 20: no progress from stage 1"), P[Str], 0.0, 1e-12);
		TestEqual(TEXT("Endurance 2: still progresses"), P[End], Stage1 * 0.4, 1e-9);
	}
	// "While running" = sprinted 5 m in the 3 s before the hit.
	{
		FSVSprintHistory H;
		for (int32 K = 0; K < 10; ++K)
		{
			H.Record(10.0 + K * 0.1, 60.0, true);
		}
		TestTrue(TEXT("6 m of sprint in the window counts as running"), H.IsRunning(Data, 11.0));
		TestFalse(TEXT("but not 5 s later"), H.IsRunning(Data, 16.0));
		FSVSprintHistory Walk;
		for (int32 K = 0; K < 10; ++K)
		{
			Walk.Record(10.0 + K * 0.1, 60.0, false);
		}
		TestFalse(TEXT("walking does not count"), Walk.IsRunning(Data, 11.0));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM3InventoryTest, "SolarVoid.Core.M3.InventoryAndLoot", SVTestFlags)
bool FSVM3InventoryTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	FSVInventory Bag;
	const FName Ammo(TEXT("rifle_ammo"));
	const FName Rifle(TEXT("rifle"));
	TestEqual(TEXT("stacks fill to their size"), Bag.Add(Data, Ammo, 300, 16, 1000.0), 300);
	TestEqual(TEXT("300 rounds in stacks of 120 take 3 slots"), Bag.Stacks.Num(), 3);
	TestEqual(TEXT("slot limit holds"), Bag.Add(Data, Rifle, 20, 4, 1000.0), 1);
	TestEqual(TEXT("weight limit holds"), FSVInventory().Add(Data, Rifle, 10, 16, Data.Items.Find(Rifle)->WeightKg * 2.5), 2);
	TestEqual(TEXT("removing across stacks"), Bag.Remove(Ammo, 250), 250);
	TestEqual(TEXT("50 left"), Bag.Count(Ammo), 50);

	FSVInventory Bank;
	TestEqual(TEXT("move to an unlimited bank"), FSVInventory::Move(Data, Bag, Bank, Ammo, 50, -1, -1.0), 50);
	TestEqual(TEXT("nothing duplicated"), Bag.Count(Ammo) + Bank.Count(Ammo), 50);
	FSVInventory Full;
	Full.Add(Data, TEXT("knife"), 1, 1, 100.0);
	TestEqual(TEXT("a move that does not fit moves nothing"), FSVInventory::Move(Data, Bank, Full, Ammo, 50, 1, 100.0), 0);
	TestEqual(TEXT("and loses nothing"), Bank.Count(Ammo), 50);

	// Loot: rolled from tables, deterministic per seed, never Catalyst (owner ruling), guns rare.
	int32 Catalyst = 0;
	for (const FSVLootTable& Table : Data.LootTables)
	{
		int32 Rifles = 0;
		int32 Knives = 0;
		for (uint64 Seed = 1; Seed <= 5000; ++Seed)
		{
			for (const FSVItemStack& Stack : SolarVoid::Loot::Roll(Data, Table, SolarVoid::Seed::Mix(Seed)))
			{
				Catalyst += Stack.Item == Data.Items.CatalystItem ? 1 : 0;
				Rifles += Stack.Item == Rifle ? Stack.Count : 0;
				Knives += Stack.Item == TEXT("knife") ? Stack.Count : 0;
				TestTrue(TEXT("every rolled item exists"), Data.Items.Find(Stack.Item) != nullptr);
			}
		}
		// Gas station boxes (M6.5) hold neither.
		if (Table.Id != TEXT("extreme") && Table.Id != TEXT("fuel_station"))
		{
			TestTrue(*FString::Printf(TEXT("%s: rifles are rarer than knives"), *Table.Id.ToString()), Rifles < Knives);
		}
	}
	TestEqual(TEXT("no loot box ever holds Catalyst"), Catalyst, 0);
	const FSVLootTable* Low = Data.FindLootTable(TEXT("low"));
	TestTrue(TEXT("same seed, same box"), Low && SolarVoid::Loot::Roll(Data, *Low, 99) == SolarVoid::Loot::Roll(Data, *Low, 99));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM3LivesTest, "SolarVoid.Core.M3.LivesMemorialLogin", SVTestFlags)
bool FSVM3LivesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::Characters;
	const FDateTime Now(2026, 12, 30, 12, 0, 0);

	// Done-when: a new character shows 99 remaining.
	FSVCharacterRecord* Tess = nullptr;
	FSVAccount Account = NewAccount(Data, Tess);
	TestNotNull(TEXT("character created"), Tess);
	if (!Tess)
	{
		return false;
	}
	TestEqual(TEXT("new character: 99 remaining"), Tess->LivesRemaining, 99);
	TestEqual(TEXT("no free slot left"), Account.FreeSlots(), 0);
	FSVCharacterRecord* Second = nullptr;
	TestFalse(TEXT("no second character without a slot"), Create(Data, Account, TEXT("Extra"), Data.Region.Name, FGuid::NewGuid(), Now, Second));

	// Normal death: one life, items at the body. Collapse death: one life, items destroyed.
	Tess->Inventory.Add(Data, TEXT("knife"), 1, 16, 100.0);
	FSVDeathOutcome D1 = RecordDeath(Data, Account, 0, ESVDeathKind::Normal, TEXT("test"), TEXT("Zone 1, 1"), Now);
	TestEqual(TEXT("98 after one death"), Account.Characters[0].LivesRemaining, 98);
	TestTrue(TEXT("items lie at the body"), D1.Dropped.ContainsByPredicate([](const FSVItemStack& S) { return S.Item == TEXT("knife"); }));
	PrepareRespawn(Data, Account.Characters[0]);
	TestFalse(TEXT("respawns are not placed (they go to a Fresh zone)"), Account.Characters[0].bPlaced);
	TestEqual(TEXT("respawn with basic clothing only"), Account.Characters[0].Inventory.Count(TEXT("basic_clothing")), 1);
	TestEqual(TEXT("and no knife"), Account.Characters[0].Inventory.Count(TEXT("knife")), 0);
	Account.Characters[0].Inventory.Add(Data, TEXT("knife"), 1, 16, 100.0);
	const FSVDeathOutcome D2 = RecordDeath(Data, Account, 0, ESVDeathKind::Collapse, TEXT("collapse"), TEXT("Zone 1, 1"), Now);
	TestEqual(TEXT("97 after a collapse death"), Account.Characters[0].LivesRemaining, 97);
	TestEqual(TEXT("collapse destroys carried items"), D2.Dropped.Num(), 0);

	// Done-when: at 0 remaining the character is still playable.
	Account.Characters[0].LivesRemaining = 0;
	Account.Characters[0].Attributes.Set(Data, TEXT("strength"), 30);
	Account.Characters[0].Bank.Add(Data, Data.Items.CatalystItem, 500, -1, -1.0);
	TestEqual(TEXT("0 remaining still spawns"), ResolveLogin(Account.Characters[0], 1, true), ESVLoginResult::Spawn);

	// Done-when: dying at 0 leaves only the memorial.
	const FSVDeathOutcome Final = RecordDeath(Data, Account, 0, ESVDeathKind::Normal, TEXT("Echo, stage 3"), TEXT("Zone 2, 1"), Now);
	TestTrue(TEXT("death at 0 is final"), Final.bFinal);
	TestEqual(TEXT("the character is gone"), Account.Characters.Num(), 0);
	TestEqual(TEXT("one memorial"), Account.Memorials.Num(), 1);
	TestEqual(TEXT("the memorial keeps the level"), Account.Memorials.Num() ? Account.Memorials[0].FinalLevel : -1, 3);
	TestEqual(TEXT("the memorial keeps the cause"), Account.Memorials.Num() ? Account.Memorials[0].Cause : FString(), FString(TEXT("Echo, stage 3")));
	TestEqual(TEXT("the slot is taken by the memorial"), Account.FreeSlots(), 0);
	TestEqual(TEXT("nothing is dropped from a final death's bank"), Final.Dropped.ContainsByPredicate([&Data](const FSVItemStack& S) { return S.Item == Data.Items.CatalystItem; }), false);

	// Accounts survive a save and load.
	Account.CharacterSlots = 2;
	FSVCharacterRecord* Next = nullptr;
	TestTrue(TEXT("a granted slot makes a new character"), Create(Data, Account, TEXT("Tess II"), Data.Region.Name, FGuid::NewGuid(), Now, Next));
	Next->Bank.Add(Data, Data.Items.CatalystItem, 12, -1, -1.0);
	Next->bPlaced = true;
	Next->Zone = FZoneCoord(3, 1);
	Next->ZoneGeneration = 4;
	FSVAccount Loaded;
	FString Error;
	TestTrue(TEXT("account JSON reads back"), Loaded.FromJson(*Account.ToJson(), Data, Error));
	TestEqual(TEXT("characters kept"), Loaded.Characters.Num(), 1);
	TestEqual(TEXT("memorial kept"), Loaded.Memorials.Num(), 1);
	TestEqual(TEXT("bank kept"), Loaded.Characters.Num() ? Loaded.Characters[0].Bank.Count(Data.Items.CatalystItem) : 0, 12);
	TestEqual(TEXT("zone generation kept"), Loaded.Characters.Num() ? Loaded.Characters[0].ZoneGeneration : 0, 4);

	// Done-when: logging into a reset zone kills (GAME_SPEC 3.4).
	FSVCharacterRecord C = *Next;
	TestEqual(TEXT("same generation, zone alive: wake"), ResolveLogin(C, 4, true), ESVLoginResult::Wake);
	TestEqual(TEXT("zone reset since: collapse death"), ResolveLogin(C, 5, true), ESVLoginResult::CollapseDeath);
	TestEqual(TEXT("zone in its Void: collapse death"), ResolveLogin(C, 4, false), ESVLoginResult::CollapseDeath);
	C.bInAnchor = true;
	TestEqual(TEXT("in an Anchor: always wake"), ResolveLogin(C, 9, true), ESVLoginResult::Wake);
	C.bPlaced = false;
	TestEqual(TEXT("not placed: spawn"), ResolveLogin(C, 9, true), ESVLoginResult::Spawn);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM3CatalystNotInLootTest, "SolarVoid.Core.Data.CatalystNeverInLoot", SVTestFlags)
bool FSVM3CatalystNotInLootTest::RunTest(const FString& Parameters)
{
	// Owner ruling 2026-12-30: only Echoes drop Catalyst; a loot table naming it must fail validation.
	TMap<FString, FString> Files;
	const FString Dir = FSVGameData::DefaultDataDirectory();
	for (const FString& Name : FSVGameData::RequiredFiles())
	{
		FString Text;
		FFileHelper::LoadFileToString(Text, *FPaths::Combine(Dir, Name + TEXT(".json")));
		Files.Add(Name, Text);
	}
	const int32 Replaced = Files["loot_tables"].ReplaceInline(TEXT("{ \"item\": \"ration\", \"weight\": 30, \"count\": [1, 2] }"), TEXT("{ \"item\": \"catalyst\", \"weight\": 30, \"count\": [1, 2] }"));
	TestTrue(TEXT("test edit applied"), Replaced > 0);
	FSVGameData Data;
	TArray<FString> Errors;
	TestFalse(TEXT("Catalyst in a loot table fails"), Data.LoadFromStrings(Files, Errors));
	TestTrue(TEXT("and says why"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("only Echoes may drop Catalyst")); }));
	return true;
}

#endif
