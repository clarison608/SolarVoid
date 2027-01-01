#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "SVSaveFile.h"

/**
 * M7.3: a game server's link to the world service (docs/DECISIONS.md, M7.3; the service is SolarVoidService's commandlet).
 * Used only on a dedicated server started with -SVWorldService=host:port (optional -SVServerId=name).
 *
 * - Region saves (zones, life, buildings, loot, vehicles, social) go through SaveFile's backend: scope "region/<Region>".
 * - Accounts are documents in scope "accounts" guarded by the account's lock; each write carries the revision it came from,
 *   so a stale copy never overwrites a newer one.
 * - Writes are queued (the latest text per document) and sent in the background; when the service does not answer they are
 *   kept and retried every retry_s, and IsReachable() is false (new logins are refused meanwhile).
 * - Locks: the Region's at start-up (the server will not run a Region another server holds), each playing account's at login.
 *   All are renewed every renew_s; an account no longer wanted is released once its last write is stored.
 * Thread-safe: saves may be queued from background tasks. HTTP requests complete on the HTTP thread.
 */
class SOLARVOIDNET_API FSVWorldService : public SolarVoid::SaveFile::IBackend, public TSharedFromThis<FSVWorldService>
{
public:
	/** Module start-up: on a dedicated server with -SVWorldService=, connects, takes the Region's lock and becomes SaveFile's backend. */
	static void StartIfConfigured();
	/** Module shutdown: stores every queued write and releases every lock. */
	static void Stop();
	/** The running link, or null (files are used). */
	static FSVWorldService* Get();

	// SaveFile::IBackend (Region documents)
	virtual void Write(const FString& Key, FString&& Text) override;
	virtual SolarVoid::SaveFile::EReadResult Read(const FString& Key, FString& OutText, FString& OutError) override;
	virtual void Flush() override;
	virtual FString Describe() const override;

	enum class ELockResult : uint8 { Granted, Held, Unreachable };
	/** Takes the account's lock for this server (blocking). OutHolder/OutSecondsLeft: the other server, if Held. */
	ELockResult LockAccount(const FString& Account, FString& OutHolder, double& OutSecondsLeft);
	/** Reads an account (blocking). Missing: no such account (its next write must create it). Bad: unreachable or unreadable. */
	SolarVoid::SaveFile::EReadResult ReadAccount(const FString& Account, FString& OutText, FString& OutError);
	void WriteAccount(const FString& Account, FString&& Text);
	/**
	 * The accounts this server needs locked (playing, logging in, or a sleeping body in the world). Locks held for any other
	 * account are released once that account's queued writes are stored.
	 */
	void SetWantedAccounts(const TSet<FString>& Accounts);
	/**
	 * M7.4 region handoff: once the account's queued writes are stored, passes its lock to ToServer (the next Region's server)
	 * and forgets it here. OnDone(true) on the game thread when given; OnDone(false) if the service refused or did not answer
	 * within HandoffTimeout (the lock stays here).
	 */
	void GiveAccount(const FString& Account, const FString& ToServer, TFunction<void(bool bGiven)> OnDone);
	/** Accounts whose lock or document was taken over by another server since the last call (their players must leave). */
	TArray<FString> TakeLostAccounts();

	bool IsReachable() const { return bReachable; }
	const FString& GetServerId() const { return ServerId; }
	int32 NumQueuedWrites() const;

private:
	struct FPending
	{
		FString Scope;
		FString Key;
		FString Body;
		FString LockName;
		bool bUseRevision = false;
		bool bInFlight = false;
		bool bHasNext = false;
		FString NextBody;
		double RetryAt = 0.0;
	};

	FSVWorldService(const FString& InBaseUrl, const FString& InServerId, FName InRegion);
	bool Start();
	bool Tick(float DeltaTime);
	void Pump(double Now);
	void SendPending(const FString& Id, FPending& P, double Now);
	void Renew(double Now);
	void ReleaseDone();
	void Queue(const FString& Scope, const FString& Key, FString&& Text, const FString& LockName, bool bUseRevision);

	/** One request, waiting for the answer (any thread). False if there was no answer at all. */
	bool Send(const FString& Verb, const FString& PathAndQuery, const FString& Body, int32& OutCode, FString& OutText, FString* OutRevision = nullptr) const;
	FString Query(const TCHAR* Path, std::initializer_list<TPair<const TCHAR*, FString>> Params) const;
	static FString Id(const FString& Scope, const FString& Key) { return Scope + TEXT("|") + Key; }

	FString BaseUrl;
	FString ServerId;
	FName Region;
	FString RegionScope;
	FString RegionLock;
	double RenewSeconds = 15.0;
	double RetrySeconds = 2.0;
	float TimeoutSeconds = 5.0f;
	double StartupWaitSeconds = 60.0;

	mutable FCriticalSection Lock;
	TMap<FString, FPending> Pending;
	/** Confirmed revision of each account document (0: known not to exist yet). */
	TMap<FString, int64> Revisions;
	TSet<FString> HeldAccounts;
	TSet<FString> Releasing;
	TArray<FString> Lost;
	struct FGiving
	{
		FString To;
		TFunction<void(bool)> OnDone;
		double GiveUpAt = 0.0;
		bool bInFlight = false;
	};
	/** Accounts being passed to another server (game thread only). */
	TMap<FString, FGiving> Giving;
	void GiveDone(double Now);
	bool bRenewInFlight = false;
	/** The first write refused for want of an answer in this outage has been logged (under Lock). */
	bool bQueueLogged = false;
	double NextRenewAt = 0.0;
	TAtomic<bool> bReachable { true };
	/** Set when a start-up read failed: the server is stopping, and what it holds (empty or partial) must never be stored. */
	TAtomic<bool> bFailed { false };
	void FailAndStop(const FString& Why);
	FTSTicker::FDelegateHandle TickHandle;
};
