#pragma once

#include "CoreMinimal.h"
#include "SQLiteDatabase.h"
#include "SVWorldStoreRules.h"

/**
 * The world service's database (SQLite, one file). Tables:
 *   docs(scope, key, revision, body, server, updated_utc)   the current revision of every document
 *   history(scope, key, revision, body, replaced_utc)      the last few replaced revisions of each document
 *   locks(name, server, until_s)                           who holds what, and when it lapses (seconds since the epoch, UTC)
 *   meta(k, v)                                             schema version
 * Every write is one transaction. Not thread-safe: the service uses it from one thread.
 */
class FSVWorldDb
{
public:
	~FSVWorldDb();

	bool Open(const FString& Path, FString& OutError);
	void Close();

	bool GetDoc(const FString& Scope, const FString& Key, int64& OutRevision, FString& OutBody);

	struct FPutResult
	{
		SolarVoid::WorldStore::EPutResult Result = SolarVoid::WorldStore::EPutResult::Ok;
		int64 Revision = -1;
		FString Holder;
		FString Error;
	};
	/** Writes Body as the next revision, if DecidePut allows it. LockName may be empty (no lock guards the document). */
	FPutResult PutDoc(const FString& Scope, const FString& Key, const FString& Body, const FString& Server, int64 BaseRevision, const FString& LockName, double NowS);

	/** Takes or renews Name for Server. OutHolder/OutUntilS: the lock afterwards (the other holder if refused). */
	SolarVoid::WorldStore::ELockResult Lock(const FString& Name, const FString& Server, double Seconds, double NowS, FString& OutHolder, double& OutUntilS);
	/** Drops Name if Server holds it. */
	bool Unlock(const FString& Name, const FString& Server);
	/** M7.4 handoff: passes the lock from Server (which must hold it) straight to To, with a fresh term. False if Server does not hold it. */
	bool Give(const FString& Name, const FString& Server, const FString& To, double Seconds, double NowS, FString& OutHolder);
	/** Renews every name for Server; returns the names it no longer holds (taken by another server). */
	TArray<FString> Renew(const FString& Server, const TArray<FString>& Names, double Seconds, double NowS);
	/** Gives every lock at least Seconds from StartS (the service just started; see WorldStore::GraceUntil). */
	void ApplyStartGrace(double StartS, double Seconds);

	int64 CountRows(const TCHAR* Table);
	/** Keys and revisions in a scope (status and tests). */
	TArray<TPair<FString, int64>> ListScope(const FString& Scope);

	static constexpr int32 HistoryPerDoc = 5;

private:
	bool Exec(const TCHAR* Sql);
	bool ReadLock(const FString& Name, SolarVoid::WorldStore::FLockState& OutLock);
	bool WriteLock(const FString& Name, const FString& Server, double UntilS);

	FSQLiteDatabase Db;
	bool bOpen = false;
};
