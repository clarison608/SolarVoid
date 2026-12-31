// M6.3 rules (GAME_SPEC 7.2, 7.3, 7.4, 8): the new weapons' numbers, tiers and durability, skills and their anti-grind rule,
// ability numbers, and saves carrying skills and wear.

#include "Dom/JsonObject.h"
#include "Misc/AutomationTest.h"
#include "SVCharacterRecord.h"
#include "SVGameData.h"
#include "SVInventory.h"
#include "SVPlayerRules.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVM63Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	bool LoadM63Data(FAutomationTestBase& Test, FSVGameData& Data)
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
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM63WeaponsTest, "SolarVoid.Core.M6.WeaponsTiersDurability", SVM63Flags)
bool FSVM63WeaponsTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM63Data(*this, Data))
	{
		return false;
	}
	// The spec table (GAME_SPEC 8): bow 70 / 0.7 / 10 m, pistol 25 / 4 / 200 m, shotgun 9 x 12 / 1.2 / 200 m.
	const FSVWeaponDef* Bow = Data.Weapons.Find(TEXT("bow"));
	const FSVWeaponDef* Pistol = Data.Weapons.Find(TEXT("pistol"));
	const FSVWeaponDef* Shotgun = Data.Weapons.Find(TEXT("shotgun"));
	if (!TestNotNull(TEXT("bow"), Bow) || !TestNotNull(TEXT("pistol"), Pistol) || !TestNotNull(TEXT("shotgun"), Shotgun))
	{
		return false;
	}
	TestTrue(TEXT("bow: 70 damage, 0.7 per s, 10 m noise, a bow"), Bow->Damage == 70.0 && Bow->RatePerS == 0.7 && Bow->NoiseM == 10.0 && Bow->Kind == ESVWeaponKind::Bow);
	TestTrue(TEXT("pistol: 25 damage, 4 per s, 200 m noise"), Pistol->Damage == 25.0 && Pistol->RatePerS == 4.0 && Pistol->NoiseM == 200.0);
	TestTrue(TEXT("shotgun: 9 x 12, 1.2 per s, 200 m noise"), Shotgun->Damage == 9.0 && Shotgun->Pellets == 12 && Shotgun->RatePerS == 1.2 && Shotgun->NoiseM == 200.0);
	TestEqual(TEXT("other weapons fire one pellet"), Pistol->Pellets, 1);
	for (const FSVWeaponDef& W : Data.Weapons.Weapons)
	{
		TestTrue(FString::Printf(TEXT("%s has a key 1-3 and durability"), *W.Id.ToString()), W.Key >= 1 && W.Key <= 3 && W.Durability > 0);
	}

	// Tiers multiply durability: the rifle (military, x2) lasts twice its base; a common knife exactly its base.
	TestEqual(TEXT("common knife: its base uses"), Data.MaxUses(TEXT("knife")), Data.Weapons.Find(TEXT("knife"))->Durability);
	TestEqual(TEXT("military rifle: twice its base"), Data.MaxUses(TEXT("rifle")), Data.Weapons.Find(TEXT("rifle"))->Durability * 2);
	TestEqual(TEXT("ammo has no durability"), Data.MaxUses(TEXT("rifle_ammo")), 0);

	// A worn weapon keeps its wear (and rounds) when moved; at its last use it is broken; stackable items never wear.
	FSVInventory A;
	FSVInventory B;
	A.Add(Data, TEXT("pistol"), 1, 16, 100.0, 7, 120);
	A.Add(Data, TEXT("pistol"), 1, 16, 100.0, 0, 0);
	TestEqual(TEXT("two pistols, two slots"), A.Stacks.Num(), 2);
	FSVInventory::MoveAll(Data, A, B, 16, 100.0);
	const FSVItemStack* Worn = B.Stacks.FindByPredicate([](const FSVItemStack& S) { return S.Wear == 120; });
	TestTrue(TEXT("wear and rounds travel with the weapon"), Worn && Worn->Loaded == 7);
	B.Stacks[0].Wear = Data.MaxUses(TEXT("pistol"));
	TestTrue(TEXT("at its uses it is broken"), Data.IsBroken(B.Stacks[0]));
	TestEqual(TEXT("the usable one is picked over the broken one"), B.FindUsable(Data, TEXT("pistol")), 1);
	B.Stacks[1].Wear = Data.MaxUses(TEXT("pistol"));
	TestEqual(TEXT("all broken: the first is still found (to say it is broken)"), B.FindUsable(Data, TEXT("pistol")), 0);
	B.Add(Data, TEXT("rifle_ammo"), 10, 16, 100.0, 0, 50);
	TestEqual(TEXT("ammo never wears"), B.Stacks.Last().Wear, 0);

	// Loot comes part worn, inside loot_wear and never broken.
	const FSVLootTable* Table = Data.FindLootTable(TEXT("extreme"));
	int32 Weapons = 0;
	int32 WornWeapons = 0;
	for (uint64 Seed = 1; Seed <= 400 && Table; ++Seed)
	{
		for (const FSVItemStack& S : SolarVoid::Loot::Roll(Data, *Table, Seed))
		{
			const int32 Uses = Data.MaxUses(S.Item);
			if (Uses > 0)
			{
				++Weapons;
				WornWeapons += S.Wear > 0 ? 1 : 0;
				TestTrue(TEXT("looted wear within loot_wear"), S.Wear <= FMath::FloorToInt32(Uses * Data.Items.LootWear.Y) && S.Wear < Uses);
			}
		}
	}
	TestTrue(FString::Printf(TEXT("weapons in loot (%d), most worn (%d)"), Weapons, WornWeapons), Weapons > 20 && WornWeapons > Weapons / 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM63SkillsTest, "SolarVoid.Core.M6.Skills", SVM63Flags)
bool FSVM63SkillsTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM63Data(*this, Data))
	{
		return false;
	}
	const auto& S = Data.Progression.Skills;
	TestEqual(TEXT("eight skills (GAME_SPEC 7.4)"), S.Ids.Num(), 8);
	FSVSkillSet Skills;
	Skills.Ensure(Data);

	// A first gain is the full base; the same action on the same thing at once is worth repeat_factor of it, then less.
	const double First = Skills.Gain(Data, TEXT("firearms"), TEXT("firearms_hit"), 7, 0.0);
	TestTrue(TEXT("first hit: the full base gain"), FMath::IsNearlyEqual(First, S.Gain(TEXT("firearms_hit")), 1e-9));
	const double Second = Skills.Gain(Data, TEXT("firearms"), TEXT("firearms_hit"), 7, 1.0);
	TestTrue(TEXT("same target again: times repeat_factor (and the tiny skill already gained)"), FMath::IsNearlyEqual(Second, First * S.RepeatFactor * (1.0 - First / S.Max), 1e-9));
	double Last = Second;
	for (int32 I = 0; I < 200; ++I)
	{
		Last = Skills.Gain(Data, TEXT("firearms"), TEXT("firearms_hit"), 7, 2.0 + I);
	}
	TestTrue(TEXT("hammering one target: never below repeat_floor"), Last >= S.Gain(TEXT("firearms_hit")) * S.RepeatFloor * 0.9 && Last <= S.Gain(TEXT("firearms_hit")) * S.RepeatFloor * 1.01);
	const double Other = Skills.Gain(Data, TEXT("firearms"), TEXT("firearms_hit"), 8, 300.0);
	TestTrue(TEXT("a different target is worth the full base again"), Other > Last * 5.0);
	const double Later = Skills.Gain(Data, TEXT("firearms"), TEXT("firearms_hit"), 7, 300.0 + S.RepeatWindowS + 1.0);
	TestTrue(TEXT("after the window the same target is fresh again"), Later > Last * 5.0);

	// Gains shrink towards the top and stop at max.
	Skills.Set(Data, TEXT("melee"), 90.0);
	const double High = Skills.Gain(Data, TEXT("melee"), TEXT("melee_hit"), 1, 1000.0);
	TestTrue(TEXT("at 90 a gain is a tenth of the base"), FMath::IsNearlyEqual(High, S.Gain(TEXT("melee_hit")) * 0.1, 1e-9));
	Skills.Set(Data, TEXT("melee"), 500.0);
	TestEqual(TEXT("clamped to max"), Skills.Get(Data, TEXT("melee")), S.Max);
	TestEqual(TEXT("no gain at max"), Skills.Gain(Data, TEXT("melee"), TEXT("melee_hit"), 2, 1001.0), 0.0);
	TestEqual(TEXT("an unknown action gains nothing"), Skills.Gain(Data, TEXT("melee"), TEXT("juggling"), 3, 1002.0), 0.0);

	// EffectiveSkill = Skill * (1 + 0.01 * Level) (GAME_SPEC 7.2); effects scale with it and stop at max.
	TestTrue(TEXT("effective skill 50 at level 20 = 60"), FMath::IsNearlyEqual(SolarVoid::SkillRules::Effective(Data, 50.0, 20), 60.0, 1e-9));
	FSVSkillSet Half;
	Half.Set(Data, TEXT("firearms"), 50.0);
	const double Spread = SolarVoid::SkillRules::Reduction(Data, Half, TEXT("firearms"), TEXT("firearms_spread"), 0);
	TestTrue(TEXT("firearms 50, level 0: half the spread effect"), FMath::IsNearlyEqual(Spread, 1.0 - S.Effect(TEXT("firearms_spread")) * 0.5, 1e-9));
	FSVSkillSet Top;
	Top.Set(Data, TEXT("melee"), 100.0);
	TestTrue(TEXT("melee 100 at level 50: the full bonus, no more"), FMath::IsNearlyEqual(SolarVoid::SkillRules::Bonus(Data, Top, TEXT("melee"), TEXT("melee_damage"), 50), 1.0 + S.Effect(TEXT("melee_damage")), 1e-9));

	// Building cost: rounded up, never below 1; never cheaper than salvage gives back.
	TestEqual(TEXT("10 at 0.8 = 8"), SolarVoid::SkillRules::ReducedCost(10, 0.8), 8);
	TestEqual(TEXT("3 at 0.8 = 3 (2.4 up)"), SolarVoid::SkillRules::ReducedCost(3, 0.8), 3);
	TestEqual(TEXT("1 stays 1"), SolarVoid::SkillRules::ReducedCost(1, 0.5), 1);
	for (const FSVPieceDef& P : Data.Building.Pieces)
	{
		for (const FSVItemCost& C : P.Cost)
		{
			const int32 Paid = SolarVoid::SkillRules::ReducedCost(C.Count, 1.0 - S.Effect(TEXT("building_cost")));
			const int32 Back = FMath::FloorToInt(C.Count * Data.Building.SalvageFraction + KINDA_SMALL_NUMBER);
			TestTrue(FString::Printf(TEXT("%s %s: salvage (%d) never beats the best price (%d)"), *P.Id.ToString(), *C.Item.ToString(), Back, Paid), Back <= Paid);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM63AbilitiesTest, "SolarVoid.Core.M6.AbilitiesAndSaves", SVM63Flags)
bool FSVM63AbilitiesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM63Data(*this, Data))
	{
		return false;
	}
	// All nine abilities of GAME_SPEC 7.3 with the spec's Stability costs and cooldowns.
	struct FRow { const TCHAR* Id; double Stability; double Cooldown; };
	const FRow Rows[] = { { TEXT("blink"), 6, 15 }, { TEXT("hush"), 5, 40 }, { TEXT("brace"), 8, 45 }, { TEXT("pulse"), 4, 30 }, { TEXT("shove"), 6, 12 },
		{ TEXT("mend"), 10, 60 }, { TEXT("overclock"), 9, 60 }, { TEXT("farsight"), 7, 60 }, { TEXT("timesense"), 2, 10 } };
	TestEqual(TEXT("nine abilities"), Data.Abilities.Abilities.Num(), 9);
	for (const FRow& Row : Rows)
	{
		const FSVAbilityDef* Def = Data.Abilities.Find(Row.Id);
		TestTrue(FString::Printf(TEXT("%s: Stability %.0f, cooldown %.0f s"), Row.Id, Row.Stability, Row.Cooldown), Def && Def->Stability == Row.Stability && Def->CooldownS == Row.Cooldown);
	}
	const FSVAbilityDef* Brace = Data.Abilities.Find(TEXT("brace"));
	const FSVAbilityDef* Blink = Data.Abilities.Find(TEXT("blink"));
	if (!Brace || !Blink)
	{
		return false;
	}
	// Brace at the top (rank 5, level 50, Resolve 100) would pass 80%: it never does (GAME_SPEC 7.2).
	FSVAttributeSet Max = FSVAttributeSet::NewCharacter(Data);
	for (int32& V : Max.Values) { V = Data.Progression.AttributeCap; }
	const double Power = SolarVoid::PlayerRules::AbilityPower(Data, Max, Data.Progression.MaxAbilityRank());
	TestTrue(TEXT("Brace's raw power at the top passes 80%"), Brace->Amount * Power > 0.8);
	TestTrue(TEXT("max_damage_reduction is 80%"), FMath::IsNearlyEqual(Data.Progression.MaxDamageReduction, 0.8, 1e-9));
	TestTrue(TEXT("Blink scales duration, so its 12 m never grows"), Blink->Scales == ESVAbilityScales::Duration && Blink->Amount == 12.0);
	// Choices for a new slot may now be any of the nine.
	TSet<FName> Seen;
	for (uint64 Seed = 1; Seed < 300; ++Seed)
	{
		for (const FName& Id : SolarVoid::PlayerRules::RollAbilityChoices(Data, {}, Seed)) { Seen.Add(Id); }
	}
	TestEqual(TEXT("every ability can be offered"), Seen.Num(), 9);

	// Saves carry skills and wear (save version 3); unknown skill names are dropped.
	FSVAccount Account;
	Account.Name = TEXT("tester");
	FSVCharacterRecord* C = nullptr;
	SolarVoid::Characters::Create(Data, Account, TEXT("Tess"), Data.Region.Name, FGuid::NewGuid(), FDateTime(2026, 12, 31), C);
	if (!TestNotNull(TEXT("character"), C))
	{
		return false;
	}
	C->Skills.Set(Data, TEXT("stealth"), 12.5);
	C->Skills.Set(Data, TEXT("scavenging"), 3.0);
	C->Inventory.Add(Data, TEXT("bow"), 1, 16, 100.0, 0, 77);
	TSharedRef<FJsonObject> Json = Account.ToJson();
	FSVAccount Loaded;
	FString Error;
	TestTrue(TEXT("loads"), Loaded.FromJson(*Json, Data, Error));
	if (Loaded.Characters.Num() != 1)
	{
		AddError(TEXT("no character after loading"));
		return false;
	}
	const FSVCharacterRecord& L = Loaded.Characters[0];
	TestEqual(TEXT("stealth kept"), L.Skills.Get(Data, TEXT("stealth")), 12.5);
	TestEqual(TEXT("scavenging kept"), L.Skills.Get(Data, TEXT("scavenging")), 3.0);
	TestEqual(TEXT("an untouched skill is 0"), L.Skills.Get(Data, TEXT("driving")), 0.0);
	const FSVItemStack* SavedBow = L.Inventory.Stacks.FindByPredicate([](const FSVItemStack& S) { return S.Item == TEXT("bow"); });
	TestTrue(TEXT("the bow's wear is kept"), SavedBow && SavedBow->Wear == 77);
	// A version 2 save (no skills, no wear) still loads.
	Json->SetNumberField(TEXT("version"), 2);
	FSVAccount Old;
	TestTrue(TEXT("version 2 loads"), Old.FromJson(*Json, Data, Error));
	return true;
}

#endif
