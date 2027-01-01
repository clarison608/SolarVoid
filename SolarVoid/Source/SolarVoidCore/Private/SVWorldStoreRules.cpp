#include "SVWorldStoreRules.h"

namespace SolarVoid::WorldStore
{
	FString AccountScope()
	{
		return TEXT("accounts");
	}

	FString RegionScope(FName Region)
	{
		return TEXT("region/") + Region.ToString();
	}

	FString AccountLock(const FString& Account)
	{
		return TEXT("account/") + Account.ToLower();
	}

	FString RegionLock(FName Region)
	{
		return TEXT("region/") + Region.ToString();
	}

	FString AccountOfCharacterKey(const FString& CharacterKey)
	{
		FString Account;
		return CharacterKey.Split(TEXT("/"), &Account, nullptr) ? Account : CharacterKey;
	}

	ELockResult DecideLock(const FLockState* Current, const FString& Server, double NowS)
	{
		if (!Current || Current->Server.IsEmpty() || Current->UntilS <= NowS || Current->Server == Server)
		{
			return ELockResult::Granted;
		}
		return ELockResult::Held;
	}

	EPutResult DecidePut(const FLockState* Lock, const FString& Server, double NowS, int64 CurrentRevision, int64 BaseRevision)
	{
		if (DecideLock(Lock, Server, NowS) == ELockResult::Held)
		{
			return EPutResult::LockedByOther;
		}
		if (BaseRevision >= 0 && CurrentRevision >= 0 && BaseRevision != CurrentRevision)
		{
			return EPutResult::Stale;
		}
		return EPutResult::Ok;
	}

	double GraceUntil(double UntilS, double ServiceStartS, double LockSeconds)
	{
		return FMath::Max(UntilS, ServiceStartS + LockSeconds);
	}

	double ToEpochSeconds(const FDateTime& Utc)
	{
		return double((Utc - FDateTime(1970, 1, 1)).GetTicks()) / double(ETimespan::TicksPerSecond);
	}
}
