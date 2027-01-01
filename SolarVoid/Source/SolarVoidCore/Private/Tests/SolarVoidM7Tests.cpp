// M7 scale and delivery (docs/DECISIONS.md, M7): the world service's lock and write rules (M7.3) and its settings in server.json.

#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVWorldStoreRules.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVM7Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;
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

#endif
