#include "SVWorldDb.h"
#include "SQLitePreparedStatement.h"

using namespace SolarVoid::WorldStore;

namespace
{
	constexpr int32 SchemaVersion = 1;

	FString UtcNowText()
	{
		return FDateTime::UtcNow().ToIso8601();
	}
}

FSVWorldDb::~FSVWorldDb()
{
	Close();
}

bool FSVWorldDb::Exec(const TCHAR* Sql)
{
	if (!Db.Execute(Sql))
	{
		UE_LOG(LogTemp, Error, TEXT("SVWorldDb: %s failed: %s"), Sql, *Db.GetLastError());
		return false;
	}
	return true;
}

bool FSVWorldDb::Open(const FString& Path, FString& OutError)
{
	if (!Db.Open(*Path, ESQLiteDatabaseOpenMode::ReadWriteCreate))
	{
		OutError = FString::Printf(TEXT("could not open %s: %s"), *Path, *Db.GetLastError());
		return false;
	}
	bOpen = true;
	// WAL: readers never wait for the writer, and a crash mid-write leaves the last committed state.
	const bool bOk = Exec(TEXT("PRAGMA journal_mode=WAL;"))
		&& Exec(TEXT("PRAGMA synchronous=NORMAL;"))
		&& Exec(TEXT("CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v TEXT NOT NULL);"))
		&& Exec(TEXT("CREATE TABLE IF NOT EXISTS docs (scope TEXT NOT NULL, key TEXT NOT NULL, revision INTEGER NOT NULL, body TEXT NOT NULL, server TEXT NOT NULL, updated_utc TEXT NOT NULL, PRIMARY KEY (scope, key));"))
		&& Exec(TEXT("CREATE TABLE IF NOT EXISTS history (scope TEXT NOT NULL, key TEXT NOT NULL, revision INTEGER NOT NULL, body TEXT NOT NULL, replaced_utc TEXT NOT NULL, PRIMARY KEY (scope, key, revision));"))
		&& Exec(TEXT("CREATE TABLE IF NOT EXISTS locks (name TEXT PRIMARY KEY, server TEXT NOT NULL, until_s REAL NOT NULL);"));
	if (!bOk)
	{
		OutError = FString::Printf(TEXT("could not create the tables in %s: %s"), *Path, *Db.GetLastError());
		return false;
	}
	FSQLitePreparedStatement Get = Db.PrepareStatement(TEXT("SELECT v FROM meta WHERE k = 'schema';"));
	FString Version;
	if (Get.Step() == ESQLitePreparedStatementStepResult::Row)
	{
		Get.GetColumnValueByIndex(0, Version);
		if (FCString::Atoi(*Version) != SchemaVersion)
		{
			OutError = FString::Printf(TEXT("%s has schema %s; this service knows %d"), *Path, *Version, SchemaVersion);
			return false;
		}
	}
	else
	{
		FSQLitePreparedStatement Set = Db.PrepareStatement(TEXT("INSERT INTO meta (k, v) VALUES ('schema', ?1);"));
		Set.SetBindingValueByIndex(1, FString::FromInt(SchemaVersion));
		Set.Execute();
	}
	return true;
}

void FSVWorldDb::Close()
{
	if (bOpen)
	{
		Db.Close();
		bOpen = false;
	}
}

bool FSVWorldDb::GetDoc(const FString& Scope, const FString& Key, int64& OutRevision, FString& OutBody)
{
	FSQLitePreparedStatement S = Db.PrepareStatement(TEXT("SELECT revision, body FROM docs WHERE scope = ?1 AND key = ?2;"));
	S.SetBindingValueByIndex(1, Scope);
	S.SetBindingValueByIndex(2, Key);
	if (S.Step() != ESQLitePreparedStatementStepResult::Row)
	{
		return false;
	}
	S.GetColumnValueByIndex(0, OutRevision);
	S.GetColumnValueByIndex(1, OutBody);
	return true;
}

bool FSVWorldDb::ReadLock(const FString& Name, FLockState& OutLock)
{
	FSQLitePreparedStatement S = Db.PrepareStatement(TEXT("SELECT server, until_s FROM locks WHERE name = ?1;"));
	S.SetBindingValueByIndex(1, Name);
	if (S.Step() != ESQLitePreparedStatementStepResult::Row)
	{
		return false;
	}
	S.GetColumnValueByIndex(0, OutLock.Server);
	S.GetColumnValueByIndex(1, OutLock.UntilS);
	return true;
}

bool FSVWorldDb::WriteLock(const FString& Name, const FString& Server, double UntilS)
{
	FSQLitePreparedStatement S = Db.PrepareStatement(TEXT("INSERT INTO locks (name, server, until_s) VALUES (?1, ?2, ?3) ON CONFLICT(name) DO UPDATE SET server = excluded.server, until_s = excluded.until_s;"));
	S.SetBindingValueByIndex(1, Name);
	S.SetBindingValueByIndex(2, Server);
	S.SetBindingValueByIndex(3, UntilS);
	return S.Execute();
}

FSVWorldDb::FPutResult FSVWorldDb::PutDoc(const FString& Scope, const FString& Key, const FString& Body, const FString& Server, int64 BaseRevision, const FString& LockName, double NowS)
{
	FPutResult Out;
	if (!Exec(TEXT("BEGIN IMMEDIATE;")))
	{
		Out.Error = Db.GetLastError();
		return Out;
	}
	FLockState Lock;
	const bool bHasLock = !LockName.IsEmpty() && ReadLock(LockName, Lock);
	int64 Current = -1;
	FString OldBody;
	const bool bExists = GetDoc(Scope, Key, Current, OldBody);
	Out.Result = DecidePut(bHasLock ? &Lock : nullptr, Server, NowS, bExists ? Current : -1, BaseRevision);
	if (Out.Result != EPutResult::Ok)
	{
		Out.Holder = Lock.Server;
		Out.Revision = bExists ? Current : -1;
		Exec(TEXT("ROLLBACK;"));
		return Out;
	}
	bool bOk = true;
	if (bExists)
	{
		// Keep the replaced body: a save that later proves bad can be recovered by hand (never silently lost).
		FSQLitePreparedStatement H = Db.PrepareStatement(TEXT("INSERT OR REPLACE INTO history (scope, key, revision, body, replaced_utc) VALUES (?1, ?2, ?3, ?4, ?5);"));
		H.SetBindingValueByIndex(1, Scope);
		H.SetBindingValueByIndex(2, Key);
		H.SetBindingValueByIndex(3, Current);
		H.SetBindingValueByIndex(4, OldBody);
		H.SetBindingValueByIndex(5, UtcNowText());
		bOk &= H.Execute();
		FSQLitePreparedStatement Prune = Db.PrepareStatement(TEXT("DELETE FROM history WHERE scope = ?1 AND key = ?2 AND revision <= ?3;"));
		Prune.SetBindingValueByIndex(1, Scope);
		Prune.SetBindingValueByIndex(2, Key);
		Prune.SetBindingValueByIndex(3, Current - HistoryPerDoc);
		bOk &= Prune.Execute();
	}
	Out.Revision = bExists ? Current + 1 : 1;
	FSQLitePreparedStatement W = Db.PrepareStatement(TEXT("INSERT INTO docs (scope, key, revision, body, server, updated_utc) VALUES (?1, ?2, ?3, ?4, ?5, ?6) ON CONFLICT(scope, key) DO UPDATE SET revision = excluded.revision, body = excluded.body, server = excluded.server, updated_utc = excluded.updated_utc;"));
	W.SetBindingValueByIndex(1, Scope);
	W.SetBindingValueByIndex(2, Key);
	W.SetBindingValueByIndex(3, Out.Revision);
	W.SetBindingValueByIndex(4, Body);
	W.SetBindingValueByIndex(5, Server);
	W.SetBindingValueByIndex(6, UtcNowText());
	bOk &= W.Execute();
	if (!bOk || !Exec(TEXT("COMMIT;")))
	{
		Out.Error = Db.GetLastError();
		Exec(TEXT("ROLLBACK;"));
		Out.Revision = -1;
	}
	return Out;
}

ELockResult FSVWorldDb::Lock(const FString& Name, const FString& Server, double Seconds, double NowS, FString& OutHolder, double& OutUntilS)
{
	Exec(TEXT("BEGIN IMMEDIATE;"));
	FLockState Current;
	const bool bHas = ReadLock(Name, Current);
	const ELockResult Result = DecideLock(bHas ? &Current : nullptr, Server, NowS);
	if (Result == ELockResult::Granted)
	{
		WriteLock(Name, Server, NowS + Seconds);
		OutHolder = Server;
		OutUntilS = NowS + Seconds;
	}
	else
	{
		OutHolder = Current.Server;
		OutUntilS = Current.UntilS;
	}
	Exec(TEXT("COMMIT;"));
	return Result;
}

bool FSVWorldDb::Unlock(const FString& Name, const FString& Server)
{
	FSQLitePreparedStatement S = Db.PrepareStatement(TEXT("DELETE FROM locks WHERE name = ?1 AND server = ?2;"));
	S.SetBindingValueByIndex(1, Name);
	S.SetBindingValueByIndex(2, Server);
	return S.Execute();
}

bool FSVWorldDb::Give(const FString& Name, const FString& Server, const FString& To, double Seconds, double NowS, FString& OutHolder)
{
	Exec(TEXT("BEGIN IMMEDIATE;"));
	FLockState Current;
	const bool bHas = ReadLock(Name, Current);
	const bool bHolds = bHas && Current.Server == Server && Current.UntilS > NowS;
	if (bHolds)
	{
		WriteLock(Name, To, NowS + Seconds);
	}
	OutHolder = bHolds ? To : (bHas ? Current.Server : FString());
	Exec(TEXT("COMMIT;"));
	return bHolds;
}

TArray<FString> FSVWorldDb::Renew(const FString& Server, const TArray<FString>& Names, double Seconds, double NowS)
{
	TArray<FString> Lost;
	Exec(TEXT("BEGIN IMMEDIATE;"));
	for (const FString& Name : Names)
	{
		FLockState Current;
		const bool bHas = ReadLock(Name, Current);
		if (DecideLock(bHas ? &Current : nullptr, Server, NowS) == ELockResult::Granted)
		{
			WriteLock(Name, Server, NowS + Seconds);
		}
		else
		{
			Lost.Add(Name);
		}
	}
	Exec(TEXT("COMMIT;"));
	return Lost;
}

void FSVWorldDb::ApplyStartGrace(double StartS, double Seconds)
{
	FSQLitePreparedStatement S = Db.PrepareStatement(TEXT("UPDATE locks SET until_s = MAX(until_s, ?1);"));
	S.SetBindingValueByIndex(1, GraceUntil(0.0, StartS, Seconds));
	S.Execute();
}

int64 FSVWorldDb::CountRows(const TCHAR* Table)
{
	FSQLitePreparedStatement S = Db.PrepareStatement(*FString::Printf(TEXT("SELECT COUNT(*) FROM %s;"), Table));
	int64 Count = 0;
	if (S.Step() == ESQLitePreparedStatementStepResult::Row)
	{
		S.GetColumnValueByIndex(0, Count);
	}
	return Count;
}

TArray<TPair<FString, int64>> FSVWorldDb::ListScope(const FString& Scope)
{
	TArray<TPair<FString, int64>> Out;
	FSQLitePreparedStatement S = Db.PrepareStatement(TEXT("SELECT key, revision FROM docs WHERE scope = ?1 ORDER BY key;"));
	S.SetBindingValueByIndex(1, Scope);
	while (S.Step() == ESQLitePreparedStatementStepResult::Row)
	{
		FString Key;
		int64 Revision = 0;
		S.GetColumnValueByIndex(0, Key);
		S.GetColumnValueByIndex(1, Revision);
		Out.Emplace(Key, Revision);
	}
	return Out;
}
