#pragma once

#include "CoreMinimal.h"

/**
 * M7.3 world service rules, kept pure so they can be tested without a database (docs/DECISIONS.md, M7.3).
 *
 * The service stores documents (a scope, a key, a revision and a JSON body) and locks (a name, the server holding it and
 * when it lapses). Times are seconds since the Unix epoch, UTC.
 */
namespace SolarVoid::WorldStore
{
	/** Scope of every account document (key: the account name in lower case). */
	SOLARVOIDCORE_API FString AccountScope();
	/** Scope of one Region's state documents (zones, life, buildings, loot, vehicles, social). */
	SOLARVOIDCORE_API FString RegionScope(FName Region);
	/** Lock held by the server playing an account's character. */
	SOLARVOIDCORE_API FString AccountLock(const FString& Account);
	/** Lock held by the one server running a Region. */
	SOLARVOIDCORE_API FString RegionLock(FName Region);
	/** The account name inside a character key ("account/guid"), or the whole key if it has no '/'. */
	SOLARVOIDCORE_API FString AccountOfCharacterKey(const FString& CharacterKey);

	struct FLockState
	{
		FString Server;
		double UntilS = 0.0;
	};

	enum class ELockResult : uint8
	{
		/** Free, lapsed, or already held by the asking server: it is (now) the asking server's. */
		Granted,
		/** Another server holds it and has renewed it in time. */
		Held,
	};

	/** Whether Server may take (or renew) a lock whose current state is Current (null: no lock). */
	SOLARVOIDCORE_API ELockResult DecideLock(const FLockState* Current, const FString& Server, double NowS);

	enum class EPutResult : uint8
	{
		Ok,
		/** The document's lock is held by another server. */
		LockedByOther,
		/** The writer's copy is older than the stored one (its base revision is not the current revision). */
		Stale,
	};

	/**
	 * Whether Server may write a document. Lock: the document's lock (null if free or the document has none). CurrentRevision: the
	 * stored revision (-1: no document yet). BaseRevision: the revision the writer's copy came from (-1: do not check).
	 */
	SOLARVOIDCORE_API EPutResult DecidePut(const FLockState* Lock, const FString& Server, double NowS, int64 CurrentRevision, int64 BaseRevision);

	/**
	 * When the service starts, every lock lapses no sooner than LockSeconds later: servers that were cut off by a stopped service
	 * get one full lock period to renew before another server may take their characters.
	 */
	SOLARVOIDCORE_API double GraceUntil(double UntilS, double ServiceStartS, double LockSeconds);

	/** Seconds since the Unix epoch, UTC, of a date. */
	SOLARVOIDCORE_API double ToEpochSeconds(const FDateTime& Utc);
}
