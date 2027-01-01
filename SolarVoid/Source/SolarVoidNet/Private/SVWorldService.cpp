#include "SVWorldService.h"
#include "Dom/JsonObject.h"
#include "GenericPlatform/GenericPlatformHttp.h"
#include "HttpManager.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SolarVoidNetLog.h"
#include "SVGameData.h"
#include "SVWorldStoreRules.h"

using SolarVoid::SaveFile::EReadResult;
namespace WorldStore = SolarVoid::WorldStore;

namespace
{
	TSharedPtr<FSVWorldService> GService;

	double Clock()
	{
		return FPlatformTime::Seconds();
	}

	TSharedPtr<FJsonObject> ParseObject(const FString& Text)
	{
		TSharedPtr<FJsonObject> O;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), O);
		return O;
	}
}

FSVWorldService::FSVWorldService(const FString& InBaseUrl, const FString& InServerId, FName InRegion)
	: BaseUrl(InBaseUrl), ServerId(InServerId), Region(InRegion)
{
	RegionScope = WorldStore::RegionScope(Region);
	RegionLock = WorldStore::RegionLock(Region);
	const FSVServerSettings& S = FSVGameData::Get().Server;
	RenewSeconds = S.WorldRenewSeconds;
	RetrySeconds = S.WorldRetrySeconds;
	TimeoutSeconds = float(S.WorldRequestTimeoutSeconds);
	StartupWaitSeconds = S.WorldStartupWaitSeconds;
}

FSVWorldService* FSVWorldService::Get()
{
	return GService.Get();
}

void FSVWorldService::StartIfConfigured()
{
	FString Address;
	if (!IsRunningDedicatedServer() || !FParse::Value(FCommandLine::Get(), TEXT("SVWorldService="), Address) || Address.IsEmpty())
	{
		return;
	}
	if (!FSVGameData::IsGlobalValid())
	{
		return; // the game mode refuses to run on bad data and says why
	}
	const FName Region = FSVGameData::Get().Region.Name;
	FString ServerId;
	if (!FParse::Value(FCommandLine::Get(), TEXT("SVServerId="), ServerId) || ServerId.IsEmpty())
	{
		int32 Port = FSVGameData::Get().Server.Port;
		FParse::Value(FCommandLine::Get(), TEXT("port="), Port);
		ServerId = FString::Printf(TEXT("%s:%d"), *Region.ToString(), Port);
	}
	const FString Base = Address.StartsWith(TEXT("http")) ? Address : TEXT("http://") + Address;
	TSharedPtr<FSVWorldService> Service = MakeShareable(new FSVWorldService(Base, ServerId, Region));
	if (!Service->Start())
	{
		// Never run a Region on empty state because its store could not be reached, or alongside the server that holds it.
		FPlatformMisc::RequestExitWithStatus(false, 5);
		return;
	}
	GService = Service;
	SolarVoid::SaveFile::SetBackend(Service);
	Service->TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(Service.ToSharedRef(), &FSVWorldService::Tick), 0.0f);
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVWorldService: %s saves to %s as %s"), *Region.ToString(), *Base, *ServerId);
}

void FSVWorldService::Stop()
{
	if (!GService.IsValid())
	{
		return;
	}
	TSharedPtr<FSVWorldService> Service = GService;
	FTSTicker::GetCoreTicker().RemoveTicker(Service->TickHandle);
	Service->Flush();
	TArray<FString> Names;
	{
		FScopeLock Guard(&Service->Lock);
		for (const FString& Account : Service->HeldAccounts)
		{
			Names.Add(WorldStore::AccountLock(Account));
		}
	}
	Names.Add(Service->RegionLock);
	for (const FString& Name : Names)
	{
		int32 Code = 0;
		FString Text;
		Service->Send(TEXT("POST"), Service->Query(TEXT("/v1/unlock"), { { TEXT("name"), Name }, { TEXT("server"), Service->ServerId } }), TEXT("{}"), Code, Text);
	}
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVWorldService: stopped; %d lock(s) released, %d write(s) still queued"), Names.Num(), Service->NumQueuedWrites());
	SolarVoid::SaveFile::SetBackend(nullptr);
	GService.Reset();
}

FString FSVWorldService::Describe() const
{
	return FString::Printf(TEXT("world service %s (%s)"), *BaseUrl, *RegionScope);
}

FString FSVWorldService::Query(const TCHAR* Path, std::initializer_list<TPair<const TCHAR*, FString>> Params) const
{
	FString Out = Path;
	bool bFirst = true;
	for (const TPair<const TCHAR*, FString>& P : Params)
	{
		Out += bFirst ? TEXT("?") : TEXT("&");
		Out += FString(P.Key) + TEXT("=") + FGenericPlatformHttp::UrlEncode(P.Value);
		bFirst = false;
	}
	return Out;
}

bool FSVWorldService::Send(const FString& Verb, const FString& PathAndQuery, const FString& Body, int32& OutCode, FString& OutText, FString* OutRevision) const
{
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(BaseUrl + PathAndQuery);
	Request->SetVerb(Verb);
	Request->SetTimeout(TimeoutSeconds);
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	// The service's HTTP server refuses a POST or PUT without a body length, so those always carry one; the HTTP client refuses
	// a GET that carries any.
	if (Verb != TEXT("GET"))
	{
		Request->SetContentAsString(Body.IsEmpty() ? FString(TEXT("{}")) : Body);
	}
	Request->ProcessRequestUntilComplete();
	const FHttpResponsePtr Response = Request->GetResponse();
	if (!Response.IsValid() || Response->GetResponseCode() <= 0)
	{
		OutCode = 0;
		return false;
	}
	OutCode = Response->GetResponseCode();
	OutText = Response->GetContentAsString();
	if (OutRevision)
	{
		*OutRevision = Response->GetHeader(TEXT("X-SV-Revision"));
	}
	return true;
}

bool FSVWorldService::Start()
{
	// Wait for the service (it may still be starting), then take the Region: one server per Region.
	const double GiveUpAt = Clock() + StartupWaitSeconds;
	while (true)
	{
		int32 Code = 0;
		FString Text;
		if (Send(TEXT("POST"), Query(TEXT("/v1/lock"), { { TEXT("name"), RegionLock }, { TEXT("server"), ServerId } }), TEXT("{}"), Code, Text))
		{
			if (Code == 200)
			{
				NextRenewAt = Clock() + RenewSeconds;
				return true;
			}
			const TSharedPtr<FJsonObject> O = ParseObject(Text);
			UE_LOG(LogSolarVoidNet, Error, TEXT("SVWorldService: Region %s is run by %s (lock lasts %.0f s more); this server will not start"), *Region.ToString(),
				O.IsValid() ? *O->GetStringField(TEXT("holder")) : TEXT("?"), O.IsValid() ? O->GetNumberField(TEXT("seconds_left")) : 0.0);
			return false;
		}
		if (Clock() > GiveUpAt)
		{
			UE_LOG(LogSolarVoidNet, Error, TEXT("SVWorldService: no answer from %s after %.0f s; this server will not start"), *BaseUrl, StartupWaitSeconds);
			return false;
		}
		UE_LOG(LogSolarVoidNet, Warning, TEXT("SVWorldService: waiting for %s"), *BaseUrl);
		FPlatformProcess::Sleep(float(RetrySeconds));
	}
}

EReadResult FSVWorldService::Read(const FString& Key, FString& OutText, FString& OutError)
{
	// Start-up reads: an unreachable service must never look like "no save" (the Region would start empty and overwrite it).
	if (bFailed)
	{
		OutError = TEXT("the server is stopping after a failed read");
		return EReadResult::Bad;
	}
	const double GiveUpAt = Clock() + StartupWaitSeconds;
	while (true)
	{
		int32 Code = 0;
		FString Revision;
		if (Send(TEXT("GET"), Query(TEXT("/v1/doc"), { { TEXT("scope"), RegionScope }, { TEXT("key"), Key } }), FString(), Code, OutText, &Revision))
		{
			bReachable = true;
			if (Code == 200)
			{
				return EReadResult::Ok;
			}
			if (Code == 404)
			{
				return EReadResult::Missing;
			}
			OutError = FString::Printf(TEXT("the world service answered %d for %s"), Code, *Key);
			FailAndStop(OutError);
			return EReadResult::Bad;
		}
		bReachable = false;
		if (Clock() > GiveUpAt)
		{
			OutError = FString::Printf(TEXT("no answer from %s for %s"), *BaseUrl, *Key);
			FailAndStop(OutError);
			return EReadResult::Bad;
		}
		FPlatformProcess::Sleep(float(RetrySeconds));
	}
}

void FSVWorldService::Write(const FString& Key, FString&& Text)
{
	Queue(RegionScope, Key, MoveTemp(Text), RegionLock, false);
}

void FSVWorldService::WriteAccount(const FString& Account, FString&& Text)
{
	const FString Key = Account.ToLower();
	Queue(WorldStore::AccountScope(), Key, MoveTemp(Text), WorldStore::AccountLock(Key), true);
}

void FSVWorldService::FailAndStop(const FString& Why)
{
	bFailed = true;
	UE_LOG(LogSolarVoidNet, Error, TEXT("SVWorldService: %s; this server stops rather than start %s without its saves (nothing it holds will be stored)"), *Why, *Region.ToString());
	FPlatformMisc::RequestExitWithStatus(false, 5);
}

void FSVWorldService::Queue(const FString& Scope, const FString& Key, FString&& Text, const FString& LockName, bool bUseRevision)
{
	if (bFailed)
	{
		return;
	}
	FScopeLock Guard(&Lock);
	FPending& P = Pending.FindOrAdd(Id(Scope, Key));
	if (P.bInFlight)
	{
		// One request per document at a time; the newest text waits for it.
		P.bHasNext = true;
		P.NextBody = MoveTemp(Text);
		return;
	}
	P.Scope = Scope;
	P.Key = Key;
	P.Body = MoveTemp(Text);
	P.LockName = LockName;
	P.bUseRevision = bUseRevision;
}

int32 FSVWorldService::NumQueuedWrites() const
{
	FScopeLock Guard(&Lock);
	return Pending.Num();
}

EReadResult FSVWorldService::ReadAccount(const FString& Account, FString& OutText, FString& OutError)
{
	const FString Key = Account.ToLower();
	int32 Code = 0;
	FString Revision;
	if (!Send(TEXT("GET"), Query(TEXT("/v1/doc"), { { TEXT("scope"), WorldStore::AccountScope() }, { TEXT("key"), Key } }), FString(), Code, OutText, &Revision))
	{
		bReachable = false;
		OutError = TEXT("the world service did not answer");
		return EReadResult::Bad;
	}
	bReachable = true;
	FScopeLock Guard(&Lock);
	if (Code == 404)
	{
		Revisions.Add(Key, 0);
		return EReadResult::Missing;
	}
	if (Code != 200)
	{
		OutError = FString::Printf(TEXT("the world service answered %d"), Code);
		return EReadResult::Bad;
	}
	Revisions.Add(Key, FCString::Atoi64(*Revision));
	return EReadResult::Ok;
}

FSVWorldService::ELockResult FSVWorldService::LockAccount(const FString& Account, FString& OutHolder, double& OutSecondsLeft)
{
	const FString Key = Account.ToLower();
	int32 Code = 0;
	FString Text;
	if (!Send(TEXT("POST"), Query(TEXT("/v1/lock"), { { TEXT("name"), WorldStore::AccountLock(Key) }, { TEXT("server"), ServerId } }), TEXT("{}"), Code, Text))
	{
		bReachable = false;
		return ELockResult::Unreachable;
	}
	bReachable = true;
	const TSharedPtr<FJsonObject> O = ParseObject(Text);
	OutHolder = O.IsValid() ? O->GetStringField(TEXT("holder")) : FString();
	OutSecondsLeft = O.IsValid() ? O->GetNumberField(TEXT("seconds_left")) : 0.0;
	if (Code != 200)
	{
		return ELockResult::Held;
	}
	FScopeLock Guard(&Lock);
	HeldAccounts.Add(Key);
	Releasing.Remove(Key);
	return ELockResult::Granted;
}

void FSVWorldService::SetWantedAccounts(const TSet<FString>& Accounts)
{
	FScopeLock Guard(&Lock);
	for (const FString& Held : HeldAccounts)
	{
		if (!Accounts.Contains(Held))
		{
			Releasing.Add(Held);
		}
	}
	for (const FString& Wanted : Accounts)
	{
		Releasing.Remove(Wanted.ToLower());
	}
}

TArray<FString> FSVWorldService::TakeLostAccounts()
{
	FScopeLock Guard(&Lock);
	return MoveTemp(Lost);
}

bool FSVWorldService::Tick(float DeltaTime)
{
	const double Now = Clock();
	Pump(Now);
	if (Now >= NextRenewAt && !bRenewInFlight)
	{
		Renew(Now);
	}
	ReleaseDone();
	GiveDone(Now);
	return true;
}

void FSVWorldService::GiveAccount(const FString& Account, const FString& ToServer, TFunction<void(bool bGiven)> OnDone)
{
	check(IsInGameThread());
	FGiving& G = Giving.FindOrAdd(Account.ToLower());
	G.To = ToServer;
	G.OnDone = MoveTemp(OnDone);
	G.GiveUpAt = Clock() + double(TimeoutSeconds) * 2.0;
	G.bInFlight = false;
}

void FSVWorldService::GiveDone(double Now)
{
	TArray<FString> Ready;
	TArray<FString> TimedOut;
	{
		FScopeLock Guard(&Lock);
		for (const TPair<FString, FGiving>& Pair : Giving)
		{
			if (Pair.Value.bInFlight)
			{
				continue;
			}
			if (Now >= Pair.Value.GiveUpAt)
			{
				TimedOut.Add(Pair.Key);
			}
			else if (bReachable && !Pending.Contains(Id(WorldStore::AccountScope(), Pair.Key)))
			{
				Ready.Add(Pair.Key); // its last save is stored: the next server reads exactly that
			}
		}
	}
	for (const FString& Account : TimedOut)
	{
		FGiving G;
		Giving.RemoveAndCopyValue(Account, G);
		UE_LOG(LogSolarVoidNet, Warning, TEXT("SVWorldService: could not pass account %s to %s in time (its save is not stored yet)"), *Account, *G.To);
		if (G.OnDone)
		{
			G.OnDone(false);
		}
	}
	for (const FString& Account : Ready)
	{
		FGiving& G = Giving[Account];
		G.bInFlight = true;
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(BaseUrl + Query(TEXT("/v1/give"), { { TEXT("name"), WorldStore::AccountLock(Account) }, { TEXT("server"), ServerId }, { TEXT("to"), G.To } }));
		Request->SetVerb(TEXT("POST"));
		Request->SetTimeout(TimeoutSeconds);
		Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
		Request->SetContentAsString(TEXT("{}"));
		// Completes on the game thread (the default), where Giving and the game's callback live.
		const TWeakPtr<FSVWorldService> Weak = AsShared();
		Request->OnProcessRequestComplete().BindLambda([Weak, Account](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
		{
			const TSharedPtr<FSVWorldService> Self = Weak.Pin();
			if (!Self.IsValid())
			{
				return;
			}
			FGiving G;
			if (!Self->Giving.RemoveAndCopyValue(Account, G))
			{
				return;
			}
			const bool bGiven = bConnected && Response.IsValid() && Response->GetResponseCode() == 200;
			if (bGiven)
			{
				FScopeLock Guard(&Self->Lock);
				Self->HeldAccounts.Remove(Account);
				Self->Releasing.Remove(Account);
				Self->Revisions.Remove(Account);
				Self->Pending.Remove(Id(WorldStore::AccountScope(), Account));
			}
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVWorldService: %s account %s to %s"), bGiven ? TEXT("passed") : TEXT("could not pass"), *Account, *G.To);
			if (G.OnDone)
			{
				G.OnDone(bGiven);
			}
		});
		Request->ProcessRequest();
	}
}

void FSVWorldService::Pump(double Now)
{
	FScopeLock Guard(&Lock);
	for (TPair<FString, FPending>& Pair : Pending)
	{
		if (!Pair.Value.bInFlight && Now >= Pair.Value.RetryAt)
		{
			SendPending(Pair.Key, Pair.Value, Now);
		}
	}
}

void FSVWorldService::SendPending(const FString& DocId, FPending& P, double Now)
{
	FString Base;
	if (P.bUseRevision)
	{
		const int64* Known = Revisions.Find(P.Key);
		Base = Known ? FString::Printf(TEXT("%lld"), *Known) : FString(); // unknown: an account never read here (admin); not checked
	}
	P.bInFlight = true;
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	FString Url = BaseUrl + Query(TEXT("/v1/doc"), { { TEXT("scope"), P.Scope }, { TEXT("key"), P.Key }, { TEXT("server"), ServerId }, { TEXT("lock"), P.LockName } });
	if (!Base.IsEmpty())
	{
		Url += TEXT("&base=") + Base;
	}
	Request->SetURL(Url);
	Request->SetVerb(TEXT("PUT"));
	Request->SetTimeout(TimeoutSeconds);
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetContentAsString(P.Body);
	Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
	const TWeakPtr<FSVWorldService> Weak = AsShared();
	Request->OnProcessRequestComplete().BindLambda([Weak, DocId](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
	{
		const TSharedPtr<FSVWorldService> Self = Weak.Pin();
		if (!Self.IsValid())
		{
			return;
		}
		const int32 Code = Response.IsValid() ? Response->GetResponseCode() : 0;
		const FString Text = Response.IsValid() ? Response->GetContentAsString() : FString();
		FScopeLock Guard(&Self->Lock);
		FPending* P = Self->Pending.Find(DocId);
		if (!P)
		{
			return;
		}
		P->bInFlight = false;
		if (!bConnected || Code <= 0 || Code >= 500)
		{
			// No answer: keep the newest text and try again later (GAME_SPEC outage ruling: keep playing, queue).
			if (!Self->bQueueLogged)
			{
				Self->bQueueLogged = true;
				UE_LOG(LogSolarVoidNet, Warning, TEXT("SVWorldService: no answer storing %s/%s; writes are queued and retried every %.0f s"), *P->Scope, *P->Key, Self->RetrySeconds);
			}
			Self->bReachable = false;
			P->RetryAt = Clock() + Self->RetrySeconds;
			if (P->bHasNext)
			{
				P->Body = MoveTemp(P->NextBody);
				P->bHasNext = false;
			}
			return;
		}
		if (!Self->bReachable || Self->bQueueLogged)
		{
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVWorldService: the world service answers again; sending queued writes"));
		}
		Self->bQueueLogged = false;
		Self->bReachable = true;
		const TSharedPtr<FJsonObject> O = ParseObject(Text);
		if (Code == 200)
		{
			if (P->bUseRevision && O.IsValid())
			{
				Self->Revisions.Add(P->Key, int64(O->GetNumberField(TEXT("revision"))));
			}
			UE_LOG(LogSolarVoidNet, Verbose, TEXT("SVWorldPut: %s/%s stored"), *P->Scope, *P->Key);
		}
		else
		{
			// Refused (another server holds the lock, or a newer revision exists): this copy must not win. Drop it and say so.
			const FString Reason = O.IsValid() ? O->GetStringField(TEXT("reason")) : FString::FromInt(Code);
			UE_LOG(LogSolarVoidNet, Error, TEXT("SVWorldConflict: %s/%s not stored (%s; holder %s); this server's copy is dropped"), *P->Scope, *P->Key, *Reason,
				O.IsValid() ? *O->GetStringField(TEXT("holder")) : TEXT("?"));
			if (P->Scope == WorldStore::AccountScope())
			{
				Self->Lost.AddUnique(P->Key);
				Self->Revisions.Remove(P->Key);
				Self->HeldAccounts.Remove(P->Key);
			}
			P->bHasNext = false;
		}
		if (P->bHasNext)
		{
			P->Body = MoveTemp(P->NextBody);
			P->bHasNext = false;
			return;
		}
		Self->Pending.Remove(DocId);
	});
	Request->ProcessRequest();
}

void FSVWorldService::Renew(double Now)
{
	TArray<TSharedPtr<FJsonValue>> Names;
	{
		FScopeLock Guard(&Lock);
		Names.Add(MakeShared<FJsonValueString>(RegionLock));
		for (const FString& Account : HeldAccounts)
		{
			Names.Add(MakeShared<FJsonValueString>(WorldStore::AccountLock(Account)));
		}
		bRenewInFlight = true;
	}
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetArrayField(TEXT("names"), Names);
	FString Text;
	FJsonSerializer::Serialize(Body, TJsonWriterFactory<>::Create(&Text));
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(BaseUrl + Query(TEXT("/v1/renew"), { { TEXT("server"), ServerId } }));
	Request->SetVerb(TEXT("POST"));
	Request->SetTimeout(TimeoutSeconds);
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetContentAsString(Text);
	Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
	const TWeakPtr<FSVWorldService> Weak = AsShared();
	Request->OnProcessRequestComplete().BindLambda([Weak](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
	{
		const TSharedPtr<FSVWorldService> Self = Weak.Pin();
		if (!Self.IsValid())
		{
			return;
		}
		FScopeLock Guard(&Self->Lock);
		Self->bRenewInFlight = false;
		const int32 Code = Response.IsValid() ? Response->GetResponseCode() : 0;
		if (!bConnected || Code != 200)
		{
			Self->bReachable = false;
			Self->NextRenewAt = Clock() + Self->RetrySeconds;
			return;
		}
		Self->bReachable = true;
		Self->NextRenewAt = Clock() + Self->RenewSeconds;
		const TSharedPtr<FJsonObject> O = ParseObject(Response->GetContentAsString());
		TArray<FString> LostNames;
		if (O.IsValid())
		{
			O->TryGetStringArrayField(TEXT("lost"), LostNames);
		}
		for (const FString& Name : LostNames)
		{
			if (Name == Self->RegionLock)
			{
				// Another server took this Region while this one could not renew: two servers must never run it.
				UE_LOG(LogSolarVoidNet, Error, TEXT("SVWorldService: another server now runs %s; this server stops"), *Self->Region.ToString());
				FPlatformMisc::RequestExit(false);
				continue;
			}
			const FString Account = Name.RightChop(FString(TEXT("account/")).Len());
			UE_LOG(LogSolarVoidNet, Error, TEXT("SVWorldService: lost the lock on account %s to another server"), *Account);
			Self->HeldAccounts.Remove(Account);
			Self->Releasing.Remove(Account);
			Self->Lost.AddUnique(Account);
			Self->Pending.Remove(Id(WorldStore::AccountScope(), Account));
		}
	});
	Request->ProcessRequest();
}

void FSVWorldService::ReleaseDone()
{
	TArray<FString> Ready;
	{
		FScopeLock Guard(&Lock);
		if (!bReachable)
		{
			return;
		}
		for (const FString& Account : Releasing)
		{
			if (!Pending.Contains(Id(WorldStore::AccountScope(), Account)))
			{
				Ready.Add(Account);
			}
		}
		for (const FString& Account : Ready)
		{
			Releasing.Remove(Account);
			HeldAccounts.Remove(Account);
		}
	}
	for (const FString& Account : Ready)
	{
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(BaseUrl + Query(TEXT("/v1/unlock"), { { TEXT("name"), WorldStore::AccountLock(Account) }, { TEXT("server"), ServerId } }));
		Request->SetVerb(TEXT("POST"));
		Request->SetTimeout(TimeoutSeconds);
		Request->SetHeader(TEXT("Content-Type"), TEXT("application/json")); // the HTTP client asserts on a body without one
		Request->SetContentAsString(TEXT("{}"));
		Request->ProcessRequest();
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVWorldService: released account %s"), *Account);
	}
}

void FSVWorldService::Flush()
{
	// Shutdown and tests: send everything now and wait (bounded) for the answers.
	const double GiveUpAt = Clock() + FMath::Max(10.0, double(TimeoutSeconds) * 3.0);
	while (Clock() < GiveUpAt)
	{
		{
			FScopeLock Guard(&Lock);
			if (Pending.Num() == 0)
			{
				return;
			}
		}
		Pump(Clock());
		if (IsInGameThread())
		{
			FHttpModule::Get().GetHttpManager().Tick(0.0f);
		}
		FPlatformProcess::Sleep(0.01f);
	}
	UE_LOG(LogSolarVoidNet, Error, TEXT("SVWorldService: %d write(s) could not be stored before shutdown"), NumQueuedWrites());
}
