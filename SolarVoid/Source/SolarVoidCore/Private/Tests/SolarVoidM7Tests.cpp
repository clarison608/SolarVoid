// M7 scale and delivery (docs/DECISIONS.md, M7): the world service's lock and write rules (M7.3) and its settings in server.json.

#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SVBorderRules.h"
#include "SVGameData.h"
#include "SVWorldStoreRules.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVM7Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	TMap<FString, FString> ReadAllDataFiles()
	{
		TMap<FString, FString> Files;
		TArray<FString> Names = FSVGameData::RequiredFiles();
		Names.Append(FSVGameData::OptionalFiles());
		for (const FString& Name : Names)
		{
			FString Text;
			if (FFileHelper::LoadFileToString(Text, *FPaths::Combine(FSVGameData::DefaultDataDirectory(), Name + TEXT(".json"))))
			{
				Files.Add(Name, Text);
			}
		}
		return Files;
	}

	bool AnyErrorContains(const TArray<FString>& Errors, const TCHAR* Text)
	{
		return Errors.ContainsByPredicate([Text](const FString& E) { return E.Contains(Text); });
	}
}

using namespace SolarVoid::WorldStore;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSolarVoidM7WorldLocks, "SolarVoid.Core.M7.WorldLocks", SVM7Flags)
bool FSolarVoidM7WorldLocks::RunTest(const FString& Parameters)
{
	const double Now = 1000.0;
	TestTrue(TEXT("a free lock is granted"), DecideLock(nullptr, TEXT("A"), Now) == ELockResult::Granted);
	const FLockState HeldByA{ TEXT("A"), Now + 30.0 };
	TestTrue(TEXT("the holder renews its own lock"), DecideLock(&HeldByA, TEXT("A"), Now) == ELockResult::Granted);
	TestTrue(TEXT("another server is refused while the lock lasts"), DecideLock(&HeldByA, TEXT("B"), Now) == ELockResult::Held);
	TestTrue(TEXT("a lapsed lock (its server stopped renewing) is granted to another"), DecideLock(&HeldByA, TEXT("B"), Now + 31.0) == ELockResult::Granted);
	TestTrue(TEXT("lapsing is exact: at until_s the lock is free"), DecideLock(&HeldByA, TEXT("B"), Now + 30.0) == ELockResult::Granted);
	const FLockState Empty{ FString(), Now + 30.0 };
	TestTrue(TEXT("a lock with no holder is free"), DecideLock(&Empty, TEXT("B"), Now) == ELockResult::Granted);

	// Writes: the lock guards, the revision prevents a stale copy from winning.
	TestTrue(TEXT("the holder writes"), DecidePut(&HeldByA, TEXT("A"), Now, 4, 4) == EPutResult::Ok);
	TestTrue(TEXT("another server cannot write a locked document"), DecidePut(&HeldByA, TEXT("B"), Now, 4, 4) == EPutResult::LockedByOther);
	TestTrue(TEXT("an offline account (no lock) may be written by anyone with the current revision"), DecidePut(nullptr, TEXT("B"), Now, 4, 4) == EPutResult::Ok);
	TestTrue(TEXT("a copy older than the stored revision is refused"), DecidePut(nullptr, TEXT("B"), Now, 5, 4) == EPutResult::Stale);
	TestTrue(TEXT("revision 0 means 'must not exist yet': refused if it does"), DecidePut(nullptr, TEXT("B"), Now, 1, 0) == EPutResult::Stale);
	TestTrue(TEXT("revision 0 creates a new document"), DecidePut(nullptr, TEXT("B"), Now, -1, 0) == EPutResult::Ok);
	TestTrue(TEXT("base -1 does not check (Region documents, guarded by the Region's lock)"), DecidePut(nullptr, TEXT("B"), Now, 9, -1) == EPutResult::Ok);
	TestTrue(TEXT("the lock is checked before the revision"), DecidePut(&HeldByA, TEXT("B"), Now, 5, 4) == EPutResult::LockedByOther);

	// A service restart gives every lock one full period, so cut-off servers can renew before others take over.
	TestEqual(TEXT("grace extends a lock that would lapse sooner"), GraceUntil(Now + 10.0, Now, 60.0), Now + 60.0);
	TestEqual(TEXT("grace never shortens a lock"), GraceUntil(Now + 90.0, Now, 60.0), Now + 90.0);

	// Names.
	TestEqual(TEXT("account locks are case-insensitive"), AccountLock(TEXT("NetC0")), FString(TEXT("account/netc0")));
	TestEqual(TEXT("region scope"), RegionScope(FName(TEXT("Prototype"))), FString(TEXT("region/Prototype")));
	TestEqual(TEXT("account of a character key"), AccountOfCharacterKey(TEXT("netc0/5CD7ADE8")), FString(TEXT("netc0")));
	TestEqual(TEXT("a key without '/' is the account"), AccountOfCharacterKey(TEXT("solo")), FString(TEXT("solo")));
	TestEqual(TEXT("epoch seconds"), ToEpochSeconds(FDateTime(1970, 1, 2)), 86400.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSolarVoidM7WorldServiceData, "SolarVoid.Core.M7.WorldServiceData", SVM7Flags)
bool FSolarVoidM7WorldServiceData::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("game data loads"), FSVGameData::IsGlobalValid()))
	{
		return false;
	}
	const FSVServerSettings& S = FSVGameData::Get().Server;
	TestEqual(TEXT("character lock lasts 60 s (owner ruling)"), S.WorldLockSeconds, 60.0);
	TestTrue(TEXT("renewed at least twice per lock period"), S.WorldRenewSeconds * 2.0 <= S.WorldLockSeconds);
	TestTrue(TEXT("a port is set"), S.WorldServicePort > 0 && S.WorldServicePort <= 65535);
	TestTrue(TEXT("the service port is not the game port"), S.WorldServicePort != S.Port);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSolarVoidM7BorderRules, "SolarVoid.Core.M7.BorderRules", SVM7Flags)
bool FSolarVoidM7BorderRules::RunTest(const FString& Parameters)
{
	using namespace SolarVoid::Border;
	if (!TestTrue(TEXT("game data loads"), FSVGameData::IsGlobalValid()))
	{
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FSVClusterData Cluster = Data.Cluster;
	if (!TestEqual(TEXT("regions.json lists two Regions"), Cluster.Regions.Num(), 2))
	{
		return false;
	}
	TestFalse(TEXT("without -SVRegion= a server is a lone Region (border mode off)"), Data.Cluster.IsEnabled());
	const FSVClusterRegion& A = Cluster.Regions[0];
	const FSVClusterRegion& B = Cluster.Regions[1];
	TestEqual(TEXT("the entry without rows is the zone_profiles Region"), A.Types.Num(), Data.Region.Types.Num());
	TestEqual(TEXT("Borderland has 25 zones"), B.Types.Num(), 25);
	TestTrue(TEXT("Borderland starts at x = 5"), B.Contains(FZoneCoord(5, 0)) && B.Contains(FZoneCoord(9, 4)) && !B.Contains(FZoneCoord(4, 0)));

	TestEqual(TEXT("owner of (4, 2)"), OwnerOf(Cluster, FZoneCoord(4, 2)), 0);
	TestEqual(TEXT("owner of (5, 2)"), OwnerOf(Cluster, FZoneCoord(5, 2)), 1);
	TestEqual(TEXT("outside every Region"), OwnerOf(Cluster, FZoneCoord(10, 0)), int32(INDEX_NONE));
	TestEqual(TEXT("A's neighbours"), Neighbours(Cluster, 0), TArray<int32>{ 1 });
	TestEqual(TEXT("B's neighbours"), Neighbours(Cluster, 1), TArray<int32>{ 0 });

	const TArray<FZoneCoord> AToB = SentZones(Cluster, 0, 1);
	TestEqual(TEXT("A sends its x = 4 column"), AToB.Num(), 5);
	TestTrue(TEXT("only x = 4"), !AToB.ContainsByPredicate([](const FZoneCoord& C) { return C.X != 4; }));
	const TArray<FZoneCoord> Ghosts = GhostZones(Cluster, 0);
	TestEqual(TEXT("A shows B's x = 5 column"), Ghosts.Num(), 5);
	TestTrue(TEXT("only x = 5"), !Ghosts.ContainsByPredicate([](const FZoneCoord& C) { return C.X != 5; }));
	Cluster.DepthZones = 2;
	TestEqual(TEXT("depth 2 sends two columns"), SentZones(Cluster, 1, 0).Num(), 10);
	Cluster.DepthZones = 1;

	// Handoff: 256 m zones; the line between A and B is x = 5 zones.
	const double Size = 256.0;
	const double Line = 5.0 * Size * 100.0;
	const double MidY = 2.5 * Size * 100.0;
	Cluster.HandoffMarginM = 2.0;
	TestEqual(TEXT("on A's side: no handoff"), HandoffTarget(Cluster, 0, FVector(Line - 100.0, MidY, 0.0), Size), int32(INDEX_NONE));
	TestEqual(TEXT("1 m into B: not yet (margin 2 m)"), HandoffTarget(Cluster, 0, FVector(Line + 100.0, MidY, 0.0), Size), int32(INDEX_NONE));
	TestEqual(TEXT("3 m into B: handed to B"), HandoffTarget(Cluster, 0, FVector(Line + 300.0, MidY, 0.0), Size), 1);
	TestEqual(TEXT("3 m back into A from B: handed to A"), HandoffTarget(Cluster, 1, FVector(Line - 300.0, MidY, 0.0), Size), 0);
	TestEqual(TEXT("near B's outer edge, far from the line: handed over (the margin counts from the line only)"),
		HandoffTarget(Cluster, 0, FVector(Line + 300.0, 100.0, 0.0), Size), 1);
	TestEqual(TEXT("zone at a location"), ZoneAt(FVector(Line + 1.0, MidY, 0.0), Size), FZoneCoord(5, 2));
	TestEqual(TEXT("zone at a negative location"), ZoneAt(FVector(-1.0, -1.0, 0.0), Size), FZoneCoord(-1, -1));
	TestEqual(TEXT("depth inside a zone"), DepthInsideZoneM(FVector(Line + 300.0, MidY, 0.0), Size), 3.0, 1e-6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSolarVoidM7RegionsValidation, "SolarVoid.Core.M7.RegionsValidation", SVM7Flags)
bool FSolarVoidM7RegionsValidation::RunTest(const FString& Parameters)
{
	TMap<FString, FString> Files = ReadAllDataFiles();
	if (!TestTrue(TEXT("regions.json is present"), Files.Contains(TEXT("regions"))))
	{
		return false;
	}
	{
		FSVGameData Data;
		TArray<FString> Errors;
		TestTrue(TEXT("the real files validate"), Data.LoadFromStrings(Files, Errors));
		for (const FString& E : Errors) { AddInfo(E); }
	}
	auto Broken = [&](const FString& From, const FString& To) -> TArray<FString>
	{
		TMap<FString, FString> Copy = Files;
		FString& Text = Copy[TEXT("regions")];
		TestTrue(FString::Printf(TEXT("test edit applies: %s"), *From), Text.Contains(From));
		Text = Text.Replace(*From, *To);
		FSVGameData Data;
		TArray<FString> Errors;
		Data.LoadFromStrings(Copy, Errors);
		return Errors;
	};
	TestTrue(TEXT("overlapping Regions are refused"), AnyErrorContains(Broken(TEXT("\"origin\": [5, 0]"), TEXT("\"origin\": [4, 0]")), TEXT("must not overlap")));
	TestTrue(TEXT("a shared link port is refused"), AnyErrorContains(Broken(TEXT("\"link_port\": 7802"), TEXT("\"link_port\": 7801")), TEXT("is also")));
	TestTrue(TEXT("a Region without an Anchor is refused"), AnyErrorContains(Broken(TEXT("\"anchor\","), TEXT("\"town\",")), TEXT("needs at least one Anchor")));
	TestTrue(TEXT("only the zone_profiles Region may leave out its rows"),
		AnyErrorContains(Broken(TEXT("{ \"name\": \"Prototype\""), TEXT("{ \"name\": \"Elsewhere\"")), TEXT("may leave its rows")));
	TestTrue(TEXT("an unknown zone type is refused"), AnyErrorContains(Broken(TEXT("\"city\"]"), TEXT("\"marsh\"]")), TEXT("not in zones.json")));
	return true;
}

#endif