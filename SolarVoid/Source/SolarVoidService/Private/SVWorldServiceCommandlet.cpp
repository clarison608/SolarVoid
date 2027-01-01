#include "SVWorldServiceCommandlet.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "HttpPath.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SVGameData.h"
#include "SVWorldDb.h"
#include "SVWorldStoreRules.h"

DEFINE_LOG_CATEGORY(LogSolarVoidService);

IMPLEMENT_MODULE(FDefaultModuleImpl, SolarVoidService);

using namespace SolarVoid::WorldStore;

namespace
{
	double NowS()
	{
		return ToEpochSeconds(FDateTime::UtcNow());
	}

	FString Param(const FHttpServerRequest& Request, const TCHAR* Name)
	{
		const FString* Value = Request.QueryParams.Find(Name);
		return Value ? *Value : FString();
	}

	FString BodyText(const FHttpServerRequest& Request)
	{
		if (Request.Body.Num() == 0)
		{
			return FString();
		}
		const FUTF8ToTCHAR Convert(reinterpret_cast<const ANSICHAR*>(Request.Body.GetData()), Request.Body.Num());
		return FString(Convert.Length(), Convert.Get());
	}

	TUniquePtr<FHttpServerResponse> Json(EHttpServerResponseCodes Code, const TSharedRef<FJsonObject>& Object)
	{
		FString Text;
		FJsonSerializer::Serialize(Object, TJsonWriterFactory<>::Create(&Text));
		TUniquePtr<FHttpServerResponse> Response = FHttpServerResponse::Create(Text, TEXT("application/json"));
		Response->Code = Code;
		return Response;
	}

	TUniquePtr<FHttpServerResponse> Fail(EHttpServerResponseCodes Code, const FString& Why)
	{
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("error"), Why);
		return Json(Code, O);
	}
}

USVWorldServiceCommandlet::USVWorldServiceCommandlet()
{
	IsClient = false;
	IsServer = false;
	// The editor binary runs it: editor plugins loaded at start-up (the Blueprint editor among them) need GEditor.
	IsEditor = true;
	LogToConsole = true;
}

int32 USVWorldServiceCommandlet::Main(const FString& Params)
{
	if (!FSVGameData::IsGlobalValid())
	{
		UE_LOG(LogSolarVoidService, Error, TEXT("SVWorldService: game data is invalid; see LogSolarVoidData."));
		return 2;
	}
	const FSVServerSettings& Settings = FSVGameData::Get().Server;
	FString DbPath = FPaths::ProjectSavedDir() / TEXT("SolarVoid/World.db");
	FParse::Value(FCommandLine::Get(), TEXT("SVWorldDb="), DbPath);
	int32 Port = Settings.WorldServicePort;
	FParse::Value(FCommandLine::Get(), TEXT("SVWorldPort="), Port);
	const double LockSeconds = Settings.WorldLockSeconds;

	FSVWorldDb Db;
	FString Error;
	if (!Db.Open(DbPath, Error))
	{
		UE_LOG(LogSolarVoidService, Error, TEXT("SVWorldService: %s"), *Error);
		return 3;
	}
	const double StartS = NowS();
	Db.ApplyStartGrace(StartS, LockSeconds);

	FHttpServerModule& Http = FModuleManager::LoadModuleChecked<FHttpServerModule>(TEXT("HTTPServer"));
	const TSharedPtr<IHttpRouter> Router = Http.GetHttpRouter(uint32(Port), true);
	if (!Router.IsValid())
	{
		UE_LOG(LogSolarVoidService, Error, TEXT("SVWorldService: could not listen on port %d"), Port);
		return 4;
	}
	bool bStop = false;
	int64 Requests = 0;

	Router->BindRoute(FHttpPath(TEXT("/v1/status")), EHttpServerRequestVerbs::VERB_GET,
		FHttpRequestHandler::CreateLambda([&](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetBoolField(TEXT("ok"), true);
		O->SetNumberField(TEXT("started_s"), StartS);
		O->SetNumberField(TEXT("docs"), double(Db.CountRows(TEXT("docs"))));
		O->SetNumberField(TEXT("locks"), double(Db.CountRows(TEXT("locks"))));
		O->SetNumberField(TEXT("requests"), double(Requests));
		const FString Scope = Param(Request, TEXT("scope"));
		if (!Scope.IsEmpty())
		{
			const TSharedRef<FJsonObject> Keys = MakeShared<FJsonObject>();
			for (const TPair<FString, int64>& Pair : Db.ListScope(Scope))
			{
				Keys->SetNumberField(Pair.Key, double(Pair.Value));
			}
			O->SetObjectField(TEXT("scope"), Keys);
		}
		OnComplete(Json(EHttpServerResponseCodes::Ok, O));
		return true;
	}));

	Router->BindRoute(FHttpPath(TEXT("/v1/doc")), EHttpServerRequestVerbs::VERB_GET | EHttpServerRequestVerbs::VERB_PUT,
		FHttpRequestHandler::CreateLambda([&](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		++Requests;
		const FString Scope = Param(Request, TEXT("scope"));
		const FString Key = Param(Request, TEXT("key"));
		if (Scope.IsEmpty() || Key.IsEmpty())
		{
			OnComplete(Fail(EHttpServerResponseCodes::BadRequest, TEXT("scope and key are required")));
			return true;
		}
		if (Request.Verb == EHttpServerRequestVerbs::VERB_GET)
		{
			int64 Revision = 0;
			FString Body;
			if (!Db.GetDoc(Scope, Key, Revision, Body))
			{
				OnComplete(Fail(EHttpServerResponseCodes::NotFound, TEXT("no such document")));
				return true;
			}
			TUniquePtr<FHttpServerResponse> Response = FHttpServerResponse::Create(Body, TEXT("application/json"));
			Response->Code = EHttpServerResponseCodes::Ok;
			Response->Headers.Add(TEXT("X-SV-Revision"), { FString::Printf(TEXT("%lld"), Revision) });
			OnComplete(MoveTemp(Response));
			return true;
		}
		const FString Server = Param(Request, TEXT("server"));
		const FString BaseText = Param(Request, TEXT("base"));
		const int64 Base = BaseText.IsEmpty() ? -1 : FCString::Atoi64(*BaseText);
		const FString LockName = Param(Request, TEXT("lock"));
		const FString Body = BodyText(Request);
		if (Server.IsEmpty() || Body.IsEmpty())
		{
			OnComplete(Fail(EHttpServerResponseCodes::BadRequest, TEXT("server and a body are required")));
			return true;
		}
		const FSVWorldDb::FPutResult Put = Db.PutDoc(Scope, Key, Body, Server, Base, LockName, NowS());
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetNumberField(TEXT("revision"), double(Put.Revision));
		if (Put.Result == EPutResult::LockedByOther || Put.Result == EPutResult::Stale)
		{
			O->SetStringField(TEXT("reason"), Put.Result == EPutResult::Stale ? TEXT("stale") : TEXT("locked"));
			O->SetStringField(TEXT("holder"), Put.Holder);
			UE_LOG(LogSolarVoidService, Warning, TEXT("SVWorldPut refused: %s %s/%s from %s (base %lld, stored %lld, lock %s held by %s)"),
				Put.Result == EPutResult::Stale ? TEXT("stale") : TEXT("locked"), *Scope, *Key, *Server, Base, Put.Revision, *LockName, *Put.Holder);
			OnComplete(Json(EHttpServerResponseCodes::Conflict, O));
			return true;
		}
		if (Put.Revision < 0)
		{
			OnComplete(Fail(EHttpServerResponseCodes::ServerError, Put.Error));
			return true;
		}
		UE_LOG(LogSolarVoidService, Verbose, TEXT("SVWorldPut: %s/%s rev %lld from %s (%d chars)"), *Scope, *Key, Put.Revision, *Server, Body.Len());
		OnComplete(Json(EHttpServerResponseCodes::Ok, O));
		return true;
	}));

	Router->BindRoute(FHttpPath(TEXT("/v1/lock")), EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateLambda([&](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		++Requests;
		const FString Name = Param(Request, TEXT("name"));
		const FString Server = Param(Request, TEXT("server"));
		if (Name.IsEmpty() || Server.IsEmpty())
		{
			OnComplete(Fail(EHttpServerResponseCodes::BadRequest, TEXT("name and server are required")));
			return true;
		}
		FString Holder;
		double UntilS = 0.0;
		const double Now = NowS();
		const ELockResult Result = Db.Lock(Name, Server, LockSeconds, Now, Holder, UntilS);
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("holder"), Holder);
		O->SetNumberField(TEXT("until_s"), UntilS);
		O->SetNumberField(TEXT("seconds_left"), FMath::Max(0.0, UntilS - Now));
		UE_LOG(LogSolarVoidService, Display, TEXT("SVWorldLock: %s %s for %s (holder %s, %.0f s left)"), Result == ELockResult::Granted ? TEXT("granted") : TEXT("refused"),
			*Name, *Server, *Holder, FMath::Max(0.0, UntilS - Now));
		OnComplete(Json(Result == ELockResult::Granted ? EHttpServerResponseCodes::Ok : EHttpServerResponseCodes::Conflict, O));
		return true;
	}));

	Router->BindRoute(FHttpPath(TEXT("/v1/unlock")), EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateLambda([&](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		++Requests;
		const FString Name = Param(Request, TEXT("name"));
		const FString Server = Param(Request, TEXT("server"));
		Db.Unlock(Name, Server);
		UE_LOG(LogSolarVoidService, Display, TEXT("SVWorldLock: released %s by %s"), *Name, *Server);
		OnComplete(Json(EHttpServerResponseCodes::Ok, MakeShared<FJsonObject>()));
		return true;
	}));

	// M7.4 region handoff: the server a player is leaving passes the account's lock to the server it is going to.
	Router->BindRoute(FHttpPath(TEXT("/v1/give")), EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateLambda([&](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		++Requests;
		const FString Name = Param(Request, TEXT("name"));
		const FString Server = Param(Request, TEXT("server"));
		const FString To = Param(Request, TEXT("to"));
		if (Name.IsEmpty() || Server.IsEmpty() || To.IsEmpty())
		{
			OnComplete(Fail(EHttpServerResponseCodes::BadRequest, TEXT("name, server and to are required")));
			return true;
		}
		FString Holder;
		const bool bGiven = Db.Give(Name, Server, To, LockSeconds, NowS(), Holder);
		UE_LOG(LogSolarVoidService, Display, TEXT("SVWorldLock: %s %s from %s to %s (holder %s)"), bGiven ? TEXT("gave") : TEXT("could not give"), *Name, *Server, *To, *Holder);
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("holder"), Holder);
		OnComplete(Json(bGiven ? EHttpServerResponseCodes::Ok : EHttpServerResponseCodes::Conflict, O));
		return true;
	}));

	Router->BindRoute(FHttpPath(TEXT("/v1/renew")), EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateLambda([&](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		++Requests;
		const FString Server = Param(Request, TEXT("server"));
		TSharedPtr<FJsonObject> In;
		TArray<FString> Names;
		if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(BodyText(Request)), In) && In.IsValid())
		{
			In->TryGetStringArrayField(TEXT("names"), Names);
		}
		const TArray<FString> Lost = Db.Renew(Server, Names, LockSeconds, NowS());
		for (const FString& Name : Lost)
		{
			UE_LOG(LogSolarVoidService, Warning, TEXT("SVWorldLock: %s lost %s (another server holds it)"), *Server, *Name);
		}
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> LostValues;
		for (const FString& Name : Lost)
		{
			LostValues.Add(MakeShared<FJsonValueString>(Name));
		}
		O->SetArrayField(TEXT("lost"), LostValues);
		OnComplete(Json(EHttpServerResponseCodes::Ok, O));
		return true;
	}));

	Router->BindRoute(FHttpPath(TEXT("/v1/shutdown")), EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateLambda([&](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		bStop = true;
		OnComplete(Json(EHttpServerResponseCodes::Ok, MakeShared<FJsonObject>()));
		return true;
	}));

	Http.StartAllListeners();
	UE_LOG(LogSolarVoidService, Display, TEXT("SVWorldService ready on port %d: %s (%lld docs, %lld locks; locks last %.0f s)"), Port, *DbPath,
		Db.CountRows(TEXT("docs")), Db.CountRows(TEXT("locks")), LockSeconds);

	double Last = FPlatformTime::Seconds();
	while (!bStop && !IsEngineExitRequested())
	{
		const double Now = FPlatformTime::Seconds();
		FTSTicker::GetCoreTicker().Tick(float(Now - Last));
		Last = Now;
		FPlatformProcess::Sleep(0.002f);
	}
	// Answer the shutdown request before the listeners go.
	for (int32 I = 0; I < 20; ++I)
	{
		FTSTicker::GetCoreTicker().Tick(0.01f);
		FPlatformProcess::Sleep(0.01f);
	}
	Http.StopAllListeners();
	Db.Close();
	UE_LOG(LogSolarVoidService, Display, TEXT("SVWorldService stopped after %lld requests"), Requests);
	return 0;
}
