// M6.4 rules (GAME_SPEC 8, owner rulings in docs/DECISIONS.md): crafting by hand and at stations, crafted special pieces,
// repairs that wear a weapon out for good, rare Echo upgrades, and saves carrying a weapon's condition.

#include "Dom/JsonObject.h"
#include "Misc/AutomationTest.h"
#include "SVBuildRules.h"
#include "SVCharacterRecord.h"
#include "SVCrafting.h"
#include "SVGameData.h"
#include "SVInventory.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVM64Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	bool LoadM64Data(FAutomationTestBase& Test, FSVGameData& Data)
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

	int32 SlotOf(const FSVInventory& Inv, FName Item)
	{
		return Inv.Stacks.IndexOfByPredicate([Item](const FSVItemStack& S) { return S.Item == Item; });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM64CraftTest, "SolarVoid.Core.M6.Crafting", SVM64Flags)
bool FSVM64CraftTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM64Data(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::Crafting;
	const FSVRecipeDef* Arrows = Data.Recipes.Find(TEXT("arrows"));
	const FSVRecipeDef* Bow = Data.Recipes.Find(TEXT("bow"));
	const FSVRecipeDef* Pistol = Data.Recipes.Find(TEXT("pistol"));
	const FSVRecipeDef* Bench = Data.Recipes.Find(TEXT("workbench"));
	if (!TestNotNull(TEXT("arrows"), Arrows) || !TestNotNull(TEXT("bow"), Bow) || !TestNotNull(TEXT("pistol"), Pistol) || !TestNotNull(TEXT("workbench"), Bench))
	{
		return false;
	}
	TestTrue(TEXT("three crafting levels are used"), Arrows->Station == ESVStation::Hand && Bow->Station == ESVStation::Workbench && Pistol->Station == ESVStation::Workshop);
	TestTrue(TEXT("a Workbench is made by hand (or none could ever be built)"), Bench->Station == ESVStation::Hand);

	FSVInventory Inv;
	Inv.Add(Data, TEXT("wood"), 20, 16, 100.0);
	Inv.Add(Data, TEXT("steel"), 10, 16, 100.0);
	FString Why;
	TestTrue(TEXT("arrows by hand"), Craft(Data, Inv, *Arrows, ESVStation::Hand, 16, 100.0, Why));
	TestEqual(TEXT("10 arrows made"), Inv.Count(TEXT("arrow")), 10);
	TestEqual(TEXT("3 wood used"), Inv.Count(TEXT("wood")), 17);

	const FSVInventory Before = Inv;
	TestFalse(TEXT("a bow needs a Workbench"), Craft(Data, Inv, *Bow, ESVStation::Hand, 16, 100.0, Why));
	TestTrue(TEXT("...and says so"), Why.Contains(TEXT("Workbench")));
	TestTrue(TEXT("a refused craft changes nothing"), Inv.Stacks == Before.Stacks);
	TestTrue(TEXT("a Workshop also does Workbench work"), CanCraft(Data, Inv, *Bow, ESVStation::Workshop, 16, 100.0, Why));
	TestTrue(TEXT("a bow at a Workbench"), Craft(Data, Inv, *Bow, ESVStation::Workbench, 16, 100.0, Why));
	const int32 BowSlot = SlotOf(Inv, TEXT("bow"));
	TestTrue(TEXT("a new bow is unworn"), BowSlot != INDEX_NONE && Inv.Stacks[BowSlot].Wear == 0 && Inv.Stacks[BowSlot].Repairs == 0);
	TestFalse(TEXT("a pistol needs a Workshop"), CanCraft(Data, Inv, *Pistol, ESVStation::Workbench, 16, 100.0, Why));

	FSVInventory Poor;
	Poor.Add(Data, TEXT("wood"), 2, 16, 100.0);
	TestFalse(TEXT("missing inputs"), Craft(Data, Poor, *Arrows, ESVStation::Hand, 16, 100.0, Why));
	TestTrue(TEXT("...names what is missing"), Why.Contains(TEXT("1 Wood")));

	// No room: every slot full of something else, and the inputs do not free one.
	FSVInventory Full;
	Full.Add(Data, TEXT("wood"), 3, 2, 100.0);
	Full.Add(Data, TEXT("knife"), 1, 2, 100.0);
	Full.Add(Data, TEXT("wood"), 100, 2, 100.0);
	TestEqual(TEXT("two slots used"), Full.Stacks.Num(), 2);
	TestFalse(TEXT("no room for the arrows"), Craft(Data, Full, *Arrows, ESVStation::Hand, 2, 100.0, Why));
	// But an input that empties its slot makes room for the output.
	FSVInventory Exact;
	Exact.Add(Data, TEXT("wood"), 3, 1, 100.0);
	TestTrue(TEXT("the used-up input's slot takes the output"), Craft(Data, Exact, *Arrows, ESVStation::Hand, 1, 100.0, Why));

	TestTrue(TEXT("the Crafting skill shortens a craft"), FMath::IsNearlyEqual(CraftSeconds(*Bow, 0.6), Bow->TimeS * 0.6));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM64PiecesTest, "SolarVoid.Core.M6.CraftedPieces", SVM64Flags)
bool FSVM64PiecesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM64Data(*this, Data))
	{
		return false;
	}
	// Owner ruling: special pieces are crafted items placed; structural pieces keep their raw costs.
	for (const FName Id : { FName(TEXT("chest")), FName(TEXT("bank")), FName(TEXT("core")), FName(TEXT("workbench")), FName(TEXT("workshop")) })
	{
		const FSVPieceDef* P = Data.Building.FindPiece(Id);
		if (!TestNotNull(*Id.ToString(), P))
		{
			continue;
		}
		TestTrue(FString::Printf(TEXT("%s costs one crafted %s"), *Id.ToString(), *P->Item.ToString()), P->IsCrafted() && P->Cost.Num() == 1 && P->Cost[0].Count == 1 && P->Cost[0].Item == P->Item);
		TestTrue(FString::Printf(TEXT("%s is crafted somewhere"), *Id.ToString()), Data.Recipes.Recipes.ContainsByPredicate([P](const FSVRecipeDef& R) { return R.Output == P->Item; }));
		const TArray<FSVItemCost> Whole = SolarVoid::BuildRules::Salvage(Data.Building, *P, 1.0);
		TestTrue(TEXT("salvaged whole: the item comes back"), Whole.Num() == 1 && Whole[0].Item == P->Item && Whole[0].Count == 1);
		TestTrue(TEXT("salvaged badly damaged: nothing"), SolarVoid::BuildRules::Salvage(Data.Building, *P, Data.Building.CraftedSalvageMinHealth - 0.01).IsEmpty());
		const TArray<FSVItemCost> Fix = SolarVoid::BuildRules::RepairCost(*P, 0.5);
		TestTrue(TEXT("repaired with materials, never with its own item"), !Fix.IsEmpty() && !Fix.ContainsByPredicate([P](const FSVItemCost& C) { return C.Item == P->Item; }));
	}
	const FSVPieceDef* Wall = Data.Building.FindPiece(TEXT("wood_wall"));
	TestTrue(TEXT("a wall still costs wood"), Wall && !Wall->IsCrafted() && Wall->Cost.Num() == 1 && Wall->Cost[0].Item == TEXT("wood"));
	TestTrue(TEXT("stations are stations"), Data.Building.FindPiece(TEXT("workbench"))->IsStation() && Data.Building.FindPiece(TEXT("workshop"))->IsStation());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM64RepairTest, "SolarVoid.Core.M6.RepairAndUpgrades", SVM64Flags)
bool FSVM64RepairTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM64Data(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::Crafting;
	const int32 Base = Data.MaxUses(FName(TEXT("pistol")));
	FSVInventory Inv;
	Inv.Add(Data, TEXT("military_parts"), 1, 16, 100.0); // emptied by the repair: the pistol's slot shifts while paying
	Inv.Add(Data, TEXT("pistol"), 1, 16, 100.0, 5, Base);
	Inv.Add(Data, TEXT("steel"), 40, 16, 100.0);
	int32 Gun = SlotOf(Inv, TEXT("pistol"));
	TestEqual(TEXT("the pistol sits behind the parts"), Gun, 1);
	FString Why;
	TestTrue(TEXT("a worn-out pistol is broken"), Data.IsBroken(Inv.Stacks[Gun]));
	TestFalse(TEXT("repairs need a Workbench"), CanRepair(Data, Inv, Gun, ESVStation::Hand, Why));
	const int32 Steel = Inv.Count(TEXT("steel"));
	TestTrue(TEXT("repaired at a Workbench"), Repair(Data, Inv, Gun, ESVStation::Workbench, Why));
	TestTrue(TEXT("the emptied parts slot is gone; the one pistol keeps its slot number"), SlotOf(Inv, TEXT("pistol")) == 1 && Inv.Count(TEXT("pistol")) == 1 && Inv.Count(TEXT("military_parts")) == 0);
	const FSVItemStack& Fixed = Inv.Stacks[SlotOf(Inv, TEXT("pistol"))];
	TestTrue(TEXT("unworn, its rounds kept"), Fixed.Wear == 0 && Fixed.Loaded == 5 && Fixed.Repairs == 1);
	TestEqual(TEXT("its uses drop by repair_max_loss of the base"), Data.MaxUses(Fixed), FMath::RoundToInt32(Base * (1.0 - Data.Recipes.RepairMaxLoss)));
	TestEqual(TEXT("the repair was paid"), Inv.Count(TEXT("steel")), Steel - (*RepairCost(Data, TEXT("pistol")))[0].Count);
	TestFalse(TEXT("an unworn weapon needs no repair"), CanRepair(Data, Inv, SlotOf(Inv, TEXT("pistol")), ESVStation::Workbench, Why));
	Inv.Add(Data, TEXT("military_parts"), 20, 16, 100.0);

	// Repaired again and again it wears out for good.
	int32 Repairs = 1;
	for (; Repairs < 20; ++Repairs)
	{
		Gun = SlotOf(Inv, TEXT("pistol"));
		Inv.Stacks[Gun].Wear = 1;
		if (!Repair(Data, Inv, Gun, ESVStation::Workbench, Why))
		{
			break;
		}
	}
	const int32 Expected = FMath::RoundToInt32(1.0 / Data.Recipes.RepairMaxLoss) - 1;
	TestEqual(TEXT("repairs before it is worn out for good"), Repairs, Expected);
	TestTrue(TEXT("...and says so"), Why.Contains(TEXT("for good")));

	// Upgrades: rare Echo items at a Workbench.
	FSVInventory Kit;
	Kit.Add(Data, TEXT("echo_shard"), 1, 16, 100.0); // used up: the bow's slot shifts while it is taken
	Kit.Add(Data, TEXT("bow"), 1, 16, 100.0);
	Kit.Add(Data, TEXT("echo_sinew"), 9, 16, 100.0);
	int32 BowSlot = SlotOf(Kit, TEXT("bow"));
	TestFalse(TEXT("upgrades need a Workbench"), CanUpgrade(Data, Kit, TEXT("echo_shard"), BowSlot, ESVStation::Hand, Why));
	TestFalse(TEXT("upgrades go on weapons"), CanUpgrade(Data, Kit, TEXT("echo_shard"), SlotOf(Kit, TEXT("echo_sinew")), ESVStation::Workbench, Why));
	TestTrue(TEXT("a shard on the bow"), UpgradeItem(Data, Kit, TEXT("echo_shard"), BowSlot, ESVStation::Workbench, Why));
	BowSlot = SlotOf(Kit, TEXT("bow"));
	const FSVItemDef* Shard = Data.Items.Find(TEXT("echo_shard"));
	const FSVItemDef* Sinew = Data.Items.Find(TEXT("echo_sinew"));
	TestTrue(TEXT("the shard is used up, the bow honed once"), Kit.Count(TEXT("echo_shard")) == 0 && BowSlot != INDEX_NONE && Kit.Stacks[BowSlot].Honed == 1);
	TestTrue(TEXT("honed: more damage"), FMath::IsNearlyEqual(Data.DamageMultiplier(Kit.Stacks[BowSlot]), 1.0 + Shard->UpgradeStep));
	const int32 BowBase = Data.MaxUses(FName(TEXT("bow")));
	int32 Sinews = 0;
	while (UpgradeItem(Data, Kit, TEXT("echo_sinew"), SlotOf(Kit, TEXT("bow")), ESVStation::Workbench, Why))
	{
		++Sinews;
	}
	TestEqual(TEXT("durability upgrades stop at their max"), Sinews, Sinew->UpgradeMax);
	TestEqual(TEXT("the rest are kept"), Kit.Count(TEXT("echo_sinew")), 9 - Sinew->UpgradeMax);
	TestEqual(TEXT("reinforced: more uses"), Data.MaxUses(Kit.Stacks[SlotOf(Kit, TEXT("bow"))]), FMath::RoundToInt32(BowBase * (1.0 + Sinew->UpgradeStep * Sinew->UpgradeMax)));

	// Rare Echo drops: by stage, then by weight.
	TestEqual(TEXT("a roll above the stage's chance drops nothing"), Data.Echoes.RareDropFor(1, 0.5, 0.0), FName());
	TestTrue(TEXT("an Apex always drops one"), !Data.Echoes.RareDropFor(6, 0.999, 0.5).IsNone());
	TestEqual(TEXT("low pick: the first item"), Data.Echoes.RareDropFor(6, 0.0, 0.0), FName(TEXT("echo_shard")));
	TestEqual(TEXT("high pick: the heavier second item"), Data.Echoes.RareDropFor(6, 0.0, 0.99), FName(TEXT("echo_sinew")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM64SaveTest, "SolarVoid.Core.M6.ConditionSaves", SVM64Flags)
bool FSVM64SaveTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadM64Data(*this, Data))
	{
		return false;
	}
	// A weapon's repairs and upgrades go with it when moved, and are saved.
	FSVInventory A;
	FSVInventory B;
	A.Add(Data, TEXT("shotgun"), 1, 16, 100.0, 3, 40);
	A.Stacks[0].Repairs = 2;
	A.Stacks[0].Honed = 1;
	A.Stacks[0].Reinforced = 3;
	FSVInventory::MoveAll(Data, A, B, 16, 100.0);
	TestTrue(TEXT("moved with its condition"), B.Stacks.Num() == 1 && B.Stacks[0].Repairs == 2 && B.Stacks[0].Honed == 1 && B.Stacks[0].Reinforced == 3 && B.Stacks[0].Wear == 40 && B.Stacks[0].Loaded == 3);

	FSVAccount Account;
	Account.Name = TEXT("tester");
	FSVCharacterRecord* C = nullptr;
	SolarVoid::Characters::Create(Data, Account, TEXT("Ren"), Data.Region.Name, FGuid::NewGuid(), FDateTime(2026, 12, 31), C);
	if (!TestNotNull(TEXT("character"), C))
	{
		return false;
	}
	C->Inventory.Stacks.Add(B.Stacks[0]);
	TSharedRef<FJsonObject> Json = Account.ToJson();
	FSVAccount Loaded;
	FString Error;
	TestTrue(TEXT("loads"), Loaded.FromJson(*Json, Data, Error));
	const FSVItemStack* Gun = Loaded.Characters.Num() == 1 ? Loaded.Characters[0].Inventory.Stacks.FindByPredicate([](const FSVItemStack& S) { return S.Item == TEXT("shotgun"); }) : nullptr;
	TestTrue(TEXT("repairs, upgrades and wear saved"), Gun && Gun->Repairs == 2 && Gun->Honed == 1 && Gun->Reinforced == 3 && Gun->Wear == 40);
	return true;
}

#endif
