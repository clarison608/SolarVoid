// M4 "Full multiplayer" rules: Anchor flags (GAME_SPEC 10.1), alignment (owner ruling), groups, versioned atomic saves.

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SVCharacterRecord.h"
#include "SVGameData.h"
#include "SVGroups.h"
#include "SVPvpRules.h"
#include "SVRequestRules.h"
#include "SVSaveFile.h"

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

	TMap<FString, FString> RealFiles()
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

	const FString PA = TEXT("acc_a/1");
	const FString PB = TEXT("acc_b/2");
	const FString PC = TEXT("acc_c/3");
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM4AnchorFlagsTest, "SolarVoid.Core.M4.AnchorFlags", SVTestFlags)
bool FSVM4AnchorFlagsTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	auto AllOnline = [](const FString&) { return true; };
	FSVPvpState P;

	// Outside Anchors PvP is always on.
	TestEqual(TEXT("outside an Anchor: damage"), P.ResolveHit(Data, PA, PB, false, true), ESVPvpOutcome::Damage);
	P = FSVPvpState();

	// 1. A attacks B: no damage, A is flagged to B.
	TestEqual(TEXT("A hits B: flagged, no damage"), P.ResolveHit(Data, PA, PB, true, true), ESVPvpOutcome::Flagged);
	TestNotNull(TEXT("flag A -> B"), P.FindFlag(PA, PB));
	TestNull(TEXT("no flag B -> A"), P.FindFlag(PB, PA));
	TestEqual(TEXT("timer = pvp_flag_seconds / time_scale"), P.FindFlag(PA, PB)->SecondsRemaining, SolarVoid::Pvp::FlagSeconds(Data), 0.001);
	// 4. A cannot force the fight: attacking again only restarts the timer (approved assumption).
	P.Tick(Data, 10.0, AllOnline);
	TestEqual(TEXT("A hits B again: still no damage"), P.ResolveHit(Data, PA, PB, true, true), ESVPvpOutcome::Flagged);
	TestEqual(TEXT("timer reset to the full time"), P.FindFlag(PA, PB)->SecondsRemaining, SolarVoid::Pvp::FlagSeconds(Data), 0.001);
	TestFalse(TEXT("no fight yet"), P.IsCombatActive(PA, PB));
	// Area damage never flags or starts anything.
	TestEqual(TEXT("B's area damage on A: ignored"), P.ResolveHit(Data, PB, PA, true, false), ESVPvpOutcome::Ignored);
	TestFalse(TEXT("area damage does not start the fight"), P.IsCombatActive(PA, PB));
	// 3. B answers: that hit does no damage, and PvP is on between A and B only. B is not flagged by answering.
	TestEqual(TEXT("B answers A: combat starts, no damage"), P.ResolveHit(Data, PB, PA, true, true), ESVPvpOutcome::CombatStarted);
	TestTrue(TEXT("fight on"), P.IsCombatActive(PA, PB));
	TestNull(TEXT("answering does not flag B"), P.FindFlag(PB, PA));
	TestEqual(TEXT("later hits: A on B damage"), P.ResolveHit(Data, PA, PB, true, true), ESVPvpOutcome::Damage);
	TestEqual(TEXT("later hits: B on A damage"), P.ResolveHit(Data, PB, PA, true, true), ESVPvpOutcome::Damage);
	TestEqual(TEXT("the fight follows them out of the Anchor"), P.ResolveHit(Data, PB, PA, false, true), ESVPvpOutcome::Damage);
	// A third player is never affected by the pair's fight.
	TestNotEqual(TEXT("A hits C: no damage"), P.ResolveHit(Data, PA, PC, true, true), ESVPvpOutcome::Damage);
	TestNotEqual(TEXT("C hits B: no damage"), P.ResolveHit(Data, PC, PB, true, true), ESVPvpOutcome::Damage);
	TestFalse(TEXT("C is in no fight"), P.IsCombatActive(PA, PC) || P.IsCombatActive(PB, PC));

	// 5. The flag ends as soon as either dies.
	P.OnDeath(PB);
	TestFalse(TEXT("death ends the fight"), P.IsCombatActive(PA, PB));
	TestNull(TEXT("death ends the flag"), P.FindFlag(PA, PB));
	TestNull(TEXT("and C's flag on B"), P.FindFlag(PC, PB));
	TestNotNull(TEXT("A's flag on C stays"), P.FindFlag(PA, PC));

	// 5. ... or after the hour. The timer pauses while either is offline (approved assumption).
	FSVPvpState T;
	T.ResolveHit(Data, PA, PB, true, true);
	const double Hour = SolarVoid::Pvp::FlagSeconds(Data);
	T.Tick(Data, Hour * 2.0, [](const FString& K) { return K != PB; });
	TestNotNull(TEXT("B offline: no time passes"), T.FindFlag(PA, PB));
	T.Tick(Data, Hour - 1.0, AllOnline);
	TestNotNull(TEXT("1 s before the end: still flagged"), T.FindFlag(PA, PB));
	T.Tick(Data, 2.0, AllOnline);
	TestNull(TEXT("after the hour: gone"), T.FindFlag(PA, PB));

	// Approved assumption: an hour that ends mid-fight lets the fight run until 60 s without damage.
	FSVPvpState G;
	G.ResolveHit(Data, PA, PB, true, true);
	G.ResolveHit(Data, PB, PA, true, true);
	G.Tick(Data, Hour - 10.0, AllOnline);
	G.ResolveHit(Data, PA, PB, true, true); // damage 10 s before the hour ends
	G.Tick(Data, Data.Server.PvpGraceSeconds * 0.5, AllOnline);
	TestTrue(TEXT("hour over but damage within the grace time: fight still on"), G.IsCombatActive(PA, PB));
	G.Tick(Data, Data.Server.PvpGraceSeconds * 0.6, AllOnline);
	TestFalse(TEXT("60 s without damage after the hour: over"), G.IsCombatActive(PA, PB));

	// Flags last through server restarts.
	FSVPvpState S;
	S.ResolveHit(Data, PA, PB, true, true);
	S.ResolveHit(Data, PC, PA, true, true);
	S.ResolveHit(Data, PA, PC, true, true);
	S.Tick(Data, 5.0, AllOnline);
	FSVPvpState Loaded;
	FString Error;
	TestTrue(TEXT("loads"), Loaded.FromJson(*S.ToJson(), Error));
	TestEqual(TEXT("same flags"), Loaded.GetFlags().Num(), 2);
	TestTrue(TEXT("fight C-A survives"), Loaded.IsCombatActive(PA, PC));
	TestEqual(TEXT("timer survives"), Loaded.FindFlag(PA, PB)->SecondsRemaining, S.FindFlag(PA, PB)->SecondsRemaining, 0.001);
	TestEqual(TEXT("first shots survive"), Loaded.FirstShooter(PA, PC), PC);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM4AlignmentTest, "SolarVoid.Core.M4.Alignment", SVTestFlags)
bool FSVM4AlignmentTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	const FSVAlignmentData& Al = Data.Alignment;
	// Echo kills: a small plus that grows with stage.
	for (int32 Stage = 2; Stage <= Data.Echoes.Stages.Num(); ++Stage)
	{
		TestTrue(*FString::Printf(TEXT("stage %d gives more than stage %d"), Stage, Stage - 1), Al.EchoKill(Stage) > Al.EchoKill(Stage - 1));
	}
	TestTrue(TEXT("stage 1 gives something"), Al.EchoKill(1) > 0.0);
	TestTrue(TEXT("killing a citizen costs"), Al.CitizenKill < 0.0);

	// Who shot first decides a player kill.
	FSVPvpState P;
	P.ResolveHit(Data, PA, PB, false, true);
	P.ResolveHit(Data, PB, PA, false, true);
	TestEqual(TEXT("A shot first: A kills B = murder"), P.PlayerKillAlignment(Data, PA, PB, 0.0), Al.PlayerKillShotFirst);
	TestEqual(TEXT("B kills A in self-defence"), P.PlayerKillAlignment(Data, PB, PA, 0.0), Al.PlayerKillSelfDefence);
	TestEqual(TEXT("A kills a Hostile B: free"), P.PlayerKillAlignment(Data, PA, PB, Al.HostileAtOrBelow), Al.PlayerKillHostile);
	TestEqual(TEXT("no shot recorded: the killer counts as shooting first"), P.PlayerKillAlignment(Data, PC, PA, 0.0), Al.PlayerKillShotFirst);
	// Third party: C kills A, who shot first at B. Pairwise, C shot first at A, unless A is Hostile.
	P.ResolveHit(Data, PC, PA, false, true);
	TestEqual(TEXT("C kills A (not Hostile): C shot first"), P.PlayerKillAlignment(Data, PC, PA, -100.0), Al.PlayerKillShotFirst);
	TestEqual(TEXT("C kills A (Hostile): free"), P.PlayerKillAlignment(Data, PC, PA, -400.0), Al.PlayerKillHostile);
	// Inside an Anchor the no-damage flagging hit counts as the first shot.
	FSVPvpState Q;
	Q.ResolveHit(Data, PA, PB, true, true);
	Q.ResolveHit(Data, PB, PA, true, true);
	TestEqual(TEXT("Anchor: A's flagging hit was the first shot"), Q.FirstShooter(PA, PB), PA);
	// Never forgotten while their fight is still on (the memory is shorter than a flag in development)...
	Q.Tick(Data, SolarVoid::Pvp::FirstShotMemorySeconds(Data) + 1.0, [](const FString&) { return true; });
	TestEqual(TEXT("first shot kept while the fight is on"), Q.FirstShooter(PA, PB), PA);
	TestEqual(TEXT("B kills A later in that fight: self-defence"), Q.PlayerKillAlignment(Data, PB, PA, 0.0), Al.PlayerKillSelfDefence);
	// ...and it fades once the flag has ended and no one has hit for a while.
	Q.Tick(Data, SolarVoid::Pvp::FlagSeconds(Data) + Data.Server.PvpGraceSeconds + SolarVoid::Pvp::FirstShotMemorySeconds(Data) + 1.0, [](const FString&) { return true; });
	TestTrue(TEXT("flag over"), Q.FindFlag(PA, PB) == nullptr);
	TestTrue(TEXT("first shot forgotten"), Q.FirstShooter(PA, PB).IsEmpty());

	// Tiers and limits.
	TestEqual(TEXT("start is Neutral"), Al.TierName(Al.Start), Al.NeutralName);
	TestEqual(TEXT("hostile threshold"), Al.TierName(Al.HostileAtOrBelow), Al.HostileName);
	TestEqual(TEXT("trusted threshold"), Al.TierName(Al.TrustedAtOrAbove), Al.TrustedName);
	TestEqual(TEXT("clamped at max"), Al.Clamp(Al.Max + 500.0), Al.Max);
	TestEqual(TEXT("clamped at min"), Al.Clamp(Al.Min - 500.0), Al.Min);

	// Validation: killing citizens must never raise alignment.
	TMap<FString, FString> Files = RealFiles();
	TestTrue(TEXT("edit applied"), Files["alignment"].ReplaceInline(TEXT("\"citizen_kill\": -50.0"), TEXT("\"citizen_kill\": 5.0")) > 0);
	FSVGameData Bad;
	TArray<FString> Errors;
	TestFalse(TEXT("a positive citizen_kill fails validation"), Bad.LoadFromStrings(Files, Errors));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM4GroupsTest, "SolarVoid.Core.M4.Groups", SVTestFlags)
bool FSVM4GroupsTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	FSVGroupState G;
	TestEqual(TEXT("accept with no invite"), G.Accept(Data, PB, PA), ESVGroupResult::NoInvite);
	TestEqual(TEXT("cannot invite yourself"), G.Invite(Data, PA, PA), ESVGroupResult::Self);
	TestEqual(TEXT("A invites B"), G.Invite(Data, PA, PB), ESVGroupResult::Ok);
	TestEqual(TEXT("B accepts"), G.Accept(Data, PB, PA), ESVGroupResult::Ok);
	TestTrue(TEXT("same group"), G.SameGroup(PA, PB));
	TestEqual(TEXT("A leads"), G.GroupOf(PA)->Leader(), PA);
	TestEqual(TEXT("only the leader invites"), G.Invite(Data, PB, PC), ESVGroupResult::NotLeader);
	// Up to group_max_players.
	for (int32 I = 2; I < Data.Server.GroupMaxPlayers; ++I)
	{
		const FString K = FString::Printf(TEXT("acc_%d/x"), I);
		G.Invite(Data, PA, K);
		TestEqual(*FString::Printf(TEXT("member %d joins"), I + 1), G.Accept(Data, K, PA), ESVGroupResult::Ok);
	}
	TestEqual(TEXT("group is full"), G.GroupOf(PA)->Members.Num(), Data.Server.GroupMaxPlayers);
	TestEqual(TEXT("a full group cannot invite"), G.Invite(Data, PA, PC), ESVGroupResult::Full);
	// Markers: own and group's, never another group's.
	G.PlaceMarker(Data, PB, FVector(100.0, 0.0, 0.0));
	G.PlaceMarker(Data, PC, FVector(200.0, 0.0, 0.0));
	TestEqual(TEXT("A sees B's marker only"), G.MarkersFor(PA).Num(), 1);
	TestEqual(TEXT("C sees its own"), G.MarkersFor(PC).Num(), 1);
	G.PlaceMarker(Data, PB, FVector(300.0, 0.0, 0.0));
	TestEqual(TEXT("a new marker replaces the old"), G.MarkersFor(PA).Num(), 1);
	G.Tick(Data.Server.MarkerSeconds + 1.0);
	TestEqual(TEXT("markers expire"), G.MarkersFor(PA).Num(), 0);
	// The leader leaving passes the lead on.
	TestEqual(TEXT("kick needs the leader"), G.Kick(PB, TEXT("acc_2/x")), ESVGroupResult::NotLeader);
	TestEqual(TEXT("leader leaves"), G.Leave(PA), ESVGroupResult::Ok);
	TestEqual(TEXT("B leads now"), G.GroupOf(PB)->Leader(), PB);
	TestEqual(TEXT("B kicks a member"), G.Kick(PB, TEXT("acc_2/x")), ESVGroupResult::Ok);
	// Groups survive a restart.
	FSVGroupState Loaded;
	FString Error;
	TestTrue(TEXT("loads"), Loaded.FromJson(*G.ToJson(), Error));
	TestEqual(TEXT("same members"), Loaded.GroupOf(PB)->Members.Num(), G.GroupOf(PB)->Members.Num());
	// A group of two is disbanded when one leaves.
	FSVGroupState Two;
	Two.Invite(Data, PA, PB);
	Two.Accept(Data, PB, PA);
	Two.Leave(PB);
	TestNull(TEXT("a group of one is gone"), Two.GroupOf(PA));
	// Invites expire.
	FSVGroupState E;
	E.Invite(Data, PA, PB);
	E.Tick(Data.Server.GroupInviteSeconds + 1.0);
	TestEqual(TEXT("expired invite"), E.Accept(Data, PB, PA), ESVGroupResult::NoInvite);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM4SaveFilesTest, "SolarVoid.Core.M4.SaveFilesAndMigration", SVTestFlags)
bool FSVM4SaveFilesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	if (!LoadData(*this, Data))
	{
		return false;
	}
	using namespace SolarVoid::SaveFile;
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("Automation/SaveFileTest");
	IFileManager::Get().DeleteDirectory(*Dir, false, true);
	const FString Path = Dir / TEXT("test.json");
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetNumberField(TEXT("version"), 3);
	FString Error;
	TestTrue(TEXT("writes"), Write(Path, Json, Error));
	TestFalse(TEXT("no temporary file left"), IFileManager::Get().FileExists(*(Path + TEXT(".tmp"))));
	TSharedPtr<FJsonObject> Back;
	TestEqual(TEXT("reads"), Read(Path, Back, Error), EReadResult::Ok);
	TestEqual(TEXT("version"), VersionOf(*Back), 3);
	TestEqual(TEXT("missing file"), Read(Dir / TEXT("none.json"), Back, Error), EReadResult::Missing);
	// A broken file is moved aside, never overwritten.
	FFileHelper::SaveStringToFile(TEXT("{ not json"), *Path);
	FString Aside;
	TestEqual(TEXT("bad file"), Read(Path, Back, Error, &Aside), EReadResult::Bad);
	TestFalse(TEXT("moved away"), IFileManager::Get().FileExists(*Path));
	TestTrue(TEXT("kept aside"), IFileManager::Get().FileExists(*Aside));
	IFileManager::Get().DeleteDirectory(*Dir, false, true);

	// Account saves: version 1 (M3) loads into version 2 with the starting alignment.
	FSVAccount Account;
	Account.Name = TEXT("old");
	FSVCharacterRecord* Character = nullptr;
	TestTrue(TEXT("create"), SolarVoid::Characters::Create(Data, Account, TEXT("Old"), Data.Region.Name, FGuid::NewGuid(), FDateTime::UtcNow(), Character));
	Character->Alignment = 300.0;
	TSharedRef<FJsonObject> V2 = Account.ToJson();
	FSVAccount Same;
	TestTrue(TEXT("version 2 loads"), Same.FromJson(*V2, Data, Error));
	TestEqual(TEXT("alignment kept"), Same.Characters[0].Alignment, 300.0);
	V2->SetNumberField(TEXT("version"), 1);
	const TArray<TSharedPtr<FJsonValue>>& Chars = V2->GetArrayField(TEXT("characters"));
	Chars[0]->AsObject()->RemoveField(TEXT("alignment"));
	Chars[0]->AsObject()->RemoveField(TEXT("citizens_killed"));
	Chars[0]->AsObject()->RemoveField(TEXT("players_killed"));
	FSVAccount Migrated;
	TestTrue(TEXT("version 1 loads"), Migrated.FromJson(*V2, Data, Error));
	TestEqual(TEXT("migrated to the starting alignment"), Migrated.Characters[0].Alignment, Data.Alignment.Start);
	V2->SetNumberField(TEXT("version"), FSVAccount::SaveVersion + 1);
	TestFalse(TEXT("a newer version is refused, not guessed"), Migrated.FromJson(*V2, Data, Error));
	return true;
}

#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM4AttackClockTest, "SolarVoid.Core.M4.AttackClock", SVTestFlags)
bool FSVM4AttackClockTest::RunTest(const FString& Parameters)
{
	// Rifle-like: 0.1 s between shots, 0.25 s of allowed bunching.
	FSVAttackClock Clock;
	TestTrue(TEXT("first shot"), Clock.TryAttack(10.0, 0.1, 0.25));
	// Two shots sent 0.2 s apart that arrive in the same server frame: both allowed.
	TestTrue(TEXT("bunched shot 1"), Clock.TryAttack(10.4, 0.1, 0.25));
	TestTrue(TEXT("bunched shot 2"), Clock.TryAttack(10.4, 0.1, 0.25));
	// A flood in one frame: only the jitter allowance passes, never more.
	FSVAttackClock Flood;
	int32 Passed = 0;
	for (int32 I = 0; I < 100; ++I) { Passed += Flood.TryAttack(20.0, 0.1, 0.25) ? 1 : 0; }
	TestTrue(TEXT("a flood passes only the jitter allowance"), Passed <= 4);
	// Sustained cheating at 3x the rate: over 10 s, no more than the honest count plus the allowance.
	FSVAttackClock Fast;
	Passed = 0;
	for (int32 I = 0; I < 300; ++I) { Passed += Fast.TryAttack(30.0 + I * (0.1 / 3.0), 0.1, 0.25) ? 1 : 0; }
	TestTrue(FString::Printf(TEXT("3x fire over 10 s is held to the weapon rate (%d shots)"), Passed), Passed <= 100 + 4);
	return true;
}