// M6.6 rules (owner rulings in docs/DECISIONS.md): survivor names, joining by alignment, barter by item values, the weapon
// a person fights with, training with Catalyst, and fights settled over time (the travel level).

#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVInventory.h"
#include "SVSurvivorRules.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVM66Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	bool LoadM66Data(FAutomationTestBase& Test, FSVGameData& Data)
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

	FSVItemStack Stack(FName Item, int32 Count, int32 Loaded = 0)
	{
		FSVItemStack S;
		S.Item = Item;
		S.Count = Count;
		S.Loaded = Loaded;
		return S;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM66NamesJoinTest, "SolarVoid.Core.M6.SurvivorNamesAndJoining", SVM66Flags)
bool FSVM66NamesJoinTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM66Data(*this, Data))
	{
		return false;
	}
	const FSVSurvivorData& S = Data.Survivors;
	// Names: made from syllables, the same for the same seed, capitalised, and varied.
	TSet<FString> Names;
	for (uint64 Seed = 1; Seed <= 200; ++Seed)
	{
		const FString Name = SolarVoid::Survivors::MakeName(S, Seed);
		Names.Add(Name);
		if (Seed <= 3)
		{
			TestEqual(TEXT("the same seed gives the same name"), SolarVoid::Survivors::MakeName(S, Seed), Name);
			TestTrue(TEXT("names start with a capital"), FChar::IsUpper(Name[0]));
			TestTrue(TEXT("names are at least two syllables"), Name.Len() >= 3);
		}
	}
	TestTrue(TEXT("200 seeds give at least 150 different names"), Names.Num() >= 150);

	// Owner ruling: joining is a chance by alignment, no cap.
	TestEqual(TEXT("hostile players never recruit"), SolarVoid::Survivors::JoinChance(S, -500.0), 0.0);
	TestEqual(TEXT("at -250 still never"), SolarVoid::Survivors::JoinChance(S, -250.0), 0.0);
	TestTrue(TEXT("neutral: sometimes"), FMath::IsNearlyEqual(SolarVoid::Survivors::JoinChance(S, 0.0), 0.4));
	TestTrue(TEXT("between points the chance is linear"), FMath::IsNearlyEqual(SolarVoid::Survivors::JoinChance(S, 125.0), 0.65));
	TestTrue(TEXT("trusted: almost always"), SolarVoid::Survivors::JoinChance(S, 250.0) >= 0.9);
	TestEqual(TEXT("full alignment: always"), SolarVoid::Survivors::JoinChance(S, 1000.0), 1.0);
	TestEqual(TEXT("beyond the last point it stays"), SolarVoid::Survivors::JoinChance(S, 5000.0), 1.0);
	for (const FSVItemDef& Item : Data.Items.Items)
	{
		TestTrue(FString::Printf(TEXT("%s has a barter value"), *Item.Id.ToString()), S.Values.Contains(Item.Id));
	}
	TestEqual(TEXT("a spare life is never traded"), SolarVoid::Survivors::ValueOf(S, TEXT("spare_life")), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM66BarterTest, "SolarVoid.Core.M6.SurvivorBarter", SVM66Flags)
bool FSVM66BarterTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM66Data(*this, Data))
	{
		return false;
	}
	const FSVSurvivorData& S = Data.Survivors;
	const TArray<FSVItemStack> Knife = { Stack(TEXT("knife"), 1) };
	// Needs: food they lack, a weapon when they have none, ammo for the gun they carry.
	TestTrue(TEXT("a person with no food needs rations"), SolarVoid::Survivors::Needs(Data, Knife, TEXT("ration")));
	TestFalse(TEXT("a person with a knife does not need a weapon"), SolarVoid::Survivors::Needs(Data, Knife, TEXT("heavy_melee")));
	TestTrue(TEXT("an unarmed person needs a weapon"), SolarVoid::Survivors::Needs(Data, {}, TEXT("knife")));
	TestTrue(TEXT("a pistol carrier needs pistol rounds"), SolarVoid::Survivors::Needs(Data, { Stack(TEXT("pistol"), 1) }, TEXT("pistol_ammo")));
	TestFalse(TEXT("nobody needs rounds for a gun they do not carry"), SolarVoid::Survivors::Needs(Data, Knife, TEXT("rifle_ammo")));

	// Item values with a margin: knife 6 x 1.1 = 6.6 wanted; one needed ration is 4 x 1.5 = 6 (short), two are 12.
	const FSVTradeCheck One = SolarVoid::Survivors::CheckTrade(Data, Knife, { Stack(TEXT("ration"), 1) }, Knife, false);
	TestFalse(TEXT("one ration for a knife is not enough"), One.bAccept);
	TestTrue(TEXT("the check says what they want"), FMath::IsNearlyEqual(One.Wanted, 6.0 * S.Margin) && FMath::IsNearlyEqual(One.Give, 4.0 * S.NeedMultiplier));
	TestTrue(TEXT("two rations buy the knife"), SolarVoid::Survivors::CheckTrade(Data, Knife, { Stack(TEXT("ration"), 2) }, Knife, false).bAccept);
	TestTrue(TEXT("a gift is always taken"), SolarVoid::Survivors::CheckTrade(Data, Knife, { Stack(TEXT("wood"), 1) }, {}, false).bAccept);
	TestFalse(TEXT("nothing for something is refused"), SolarVoid::Survivors::CheckTrade(Data, Knife, {}, Knife, false).bAccept);
	TestFalse(TEXT("they cannot give what they do not have"), SolarVoid::Survivors::CheckTrade(Data, Knife, { Stack(TEXT("rifle"), 1) }, { Stack(TEXT("knife"), 2) }, false).bAccept);
	TestFalse(TEXT("a value-0 item is never taken"), SolarVoid::Survivors::CheckTrade(Data, Knife, { Stack(TEXT("spare_life"), 1) }, {}, false).bAccept);
	TestTrue(TEXT("the owner's own recruit hands over anything"), SolarVoid::Survivors::CheckTrade(Data, Knife, {}, Knife, true).bAccept);
	TestFalse(TEXT("an empty offer is refused"), SolarVoid::Survivors::CheckTrade(Data, Knife, {}, {}, true).bAccept);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM66FightTest, "SolarVoid.Core.M6.SurvivorFighting", SVM66Flags)
bool FSVM66FightTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM66Data(*this, Data))
	{
		return false;
	}
	const FSVSurvivorData& S = Data.Survivors;
	// The weapon: the most damage per second among those that can be used; a gun needs rounds.
	TArray<FSVItemStack> Pack = { Stack(TEXT("knife"), 1), Stack(TEXT("pistol"), 1, 0) };
	TestEqual(TEXT("an empty pistol with no rounds: the knife"), SolarVoid::Survivors::BestWeapon(Data, Pack), 0);
	Pack.Add(Stack(TEXT("pistol_ammo"), 2));
	TestEqual(TEXT("with rounds: the pistol"), SolarVoid::Survivors::BestWeapon(Data, Pack), 1);
	TestEqual(TEXT("two rounds"), SolarVoid::Survivors::RoundsFor(Data, Pack, 1), 2);
	TestTrue(TEXT("a shot uses a round"), SolarVoid::Survivors::UseRound(Data, Pack, 1) && SolarVoid::Survivors::RoundsFor(Data, Pack, 1) == 1);
	TestTrue(TEXT("the last round goes, and its stack"), SolarVoid::Survivors::UseRound(Data, Pack, 1) && Pack.Num() == 2);
	TestFalse(TEXT("no rounds: no shot"), SolarVoid::Survivors::UseRound(Data, Pack, 1));
	TestTrue(TEXT("melee needs none"), SolarVoid::Survivors::UseRound(Data, Pack, 0));
	TestEqual(TEXT("no weapons: none"), SolarVoid::Survivors::BestWeapon(Data, { Stack(TEXT("ration"), 3) }), int32(INDEX_NONE));

	// Who they fight: small Echoes; recruits one stage more.
	TestTrue(TEXT("a stranger fights a Faint"), SolarVoid::Survivors::WillFight(S, 1, false));
	TestFalse(TEXT("a stranger runs from a Stalker"), SolarVoid::Survivors::WillFight(S, 3, false));
	TestTrue(TEXT("a recruit stands against a Stalker"), SolarVoid::Survivors::WillFight(S, 3, true));
	TestFalse(TEXT("nobody stands against a Brute"), SolarVoid::Survivors::WillFight(S, 4, true));

	// Training with Catalyst.
	int32 Cost = 0;
	TestFalse(TEXT("training needs the Catalyst"), SolarVoid::Survivors::CheckTraining(S, TEXT("health"), 0, 1, Cost).IsEmpty());
	TestTrue(TEXT("with enough it is allowed"), SolarVoid::Survivors::CheckTraining(S, TEXT("health"), 0, 100, Cost).IsEmpty() && Cost == S.FindTraining(TEXT("health"))->Catalyst);
	TestFalse(TEXT("not past the top"), SolarVoid::Survivors::CheckTraining(S, TEXT("damage"), S.FindTraining(TEXT("damage"))->MaxPoints, 1000, Cost).IsEmpty());
	TestTrue(TEXT("health points add health"), SolarVoid::Survivors::MaxHealth(Data, 2) > SolarVoid::Survivors::MaxHealth(Data, 0));
	TestEqual(TEXT("untrained: person_health"), SolarVoid::Survivors::MaxHealth(Data, 0), Data.Echoes.People.PersonHealth);
	TestTrue(TEXT("damage points add damage"), SolarVoid::Survivors::DamageMultiplier(Data, 3) > 1.0);

	// Fights settled over time: whoever drops first; only as long as the time allows.
	const FSVFightOutcome Win = SolarVoid::Survivors::Fight(40.0, 50.0, 5.0, 60.0, 30.0);
	TestTrue(TEXT("a knife beats a Faint in 1.5 s"), Win.bEchoDies && !Win.bPersonDies && FMath::IsNearlyEqual(Win.Seconds, 1.5) && FMath::IsNearlyEqual(Win.PersonDamage, 7.5));
	const FSVFightOutcome Lose = SolarVoid::Survivors::Fight(10.0, 50.0, 30.0, 650.0, 30.0);
	TestTrue(TEXT("against a Brute the person drops"), Lose.bPersonDies && !Lose.bEchoDies);
	const FSVFightOutcome Short = SolarVoid::Survivors::Fight(10.0, 50.0, 1.0, 600.0, 2.0);
	TestTrue(TEXT("a short stretch ends with both standing"), !Short.bPersonDies && !Short.bEchoDies && FMath::IsNearlyEqual(Short.EchoDamage, 20.0));
	return true;
}

#endif
