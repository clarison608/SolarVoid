#include "SVBorderSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "HttpModule.h"
#include "HttpPath.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SolarVoidNetLog.h"
#include "SVBorderRules.h"
#include "SVCharacter.h"
#include "SVCombat.h"
#include "SVGameData.h"
#include "SVGameMode.h"
#include "SVWorldService.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "SVLifeSubsystem.h"
#include "SVPlayerState.h"
#include "SVZoneActor.h"
#include "SVZoneManagerSubsystem.h"

namespace
{
	FString BodyOf(const FHttpServerRequest& Request)
	{
		if (Request.Body.Num() == 0)
		{
			return FString();
		}
		const FUTF8ToTCHAR Convert(reinterpret_cast<const ANSICHAR*>(Request.Body.GetData()), Request.Body.Num());
		return FString(Convert.Length(), Convert.Get());
	}

	FString ToText(const TSharedRef<FJsonObject>& O)
	{
		FString Text;
		FJsonSerializer::Serialize(O, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text));
		return Text;
	}

	TSharedPtr<FJsonObject> Parse(const FString& Text)
	{
		TSharedPtr<FJsonObject> O;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), O);
		return O;
	}

	void SetVector(const TSharedRef<FJsonObject>& O, const TCHAR* Prefix, const FVector& V)
	{
		O->SetNumberField(FString(Prefix) + TEXT("x"), FMath::RoundToDouble(V.X));
		O->SetNumberField(FString(Prefix) + TEXT("y"), FMath::RoundToDouble(V.Y));
		O->SetNumberField(FString(Prefix) + TEXT("z"), FMath::RoundToDouble(V.Z));
	}

	FVector GetVector(const FJsonObject& O, const TCHAR* Prefix)
	{
		return FVector(O.GetNumberField(FString(Prefix) + TEXT("x")), O.GetNumberField(FString(Prefix) + TEXT("y")), O.GetNumberField(FString(Prefix) + TEXT("z")));
	}

	TUniquePtr<FHttpServerResponse> Ok()
	{
		return FHttpServerResponse::Create(TEXT("{}"), TEXT("application/json"));
	}
}

bool USVBorderSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

double USVBorderSubsystem::WallNow() const
{
	return FPlatformTime::Seconds();
}

void USVBorderSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (InWorld.GetNetMode() == NM_Client || !FSVGameData::IsGlobalValid() || !USVZoneManagerSubsystem::IsZoneWorld(&InWorld))
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVClusterData& Cluster = Data.Cluster;
	if (!Cluster.IsEnabled())
	{
		return;
	}
	SelfIndex = Cluster.Self;
	SelfName = Cluster.Regions[SelfIndex].Name;
	ZoneSizeM = Data.Server.ZoneSizeMeters;
	Interval = 1.0 / FMath::Max(0.1, Cluster.SnapshotHz);
	for (const int32 N : SolarVoid::Border::Neighbours(Cluster, SelfIndex))
	{
		FNeighbour& Neighbour = Neighbours.AddDefaulted_GetRef();
		Neighbour.Index = N;
		Neighbour.Name = Cluster.Regions[N].Name;
		Neighbour.LinkUrl = FString::Printf(TEXT("http://127.0.0.1:%d"), Cluster.Regions[N].LinkPort);
		Neighbour.Sent = SolarVoid::Border::SentZones(Cluster, SelfIndex, N);
		Neighbour.GameAddress = Cluster.Regions[N].GameAddress;
	}
	if (!FSVWorldService::Get())
	{
		UE_LOG(LogSolarVoidNet, Error, TEXT("SVBorder: Region %s runs without -SVWorldService=; players cannot be handed to its neighbours"), *SelfName.ToString());
	}
	StartLink();
	ASVLifeCharacter::OnGhostHit = [WeakThis = TWeakObjectPtr<USVBorderSubsystem>(this)](ASVLifeCharacter& Ghost, const FSVHit& Hit)
	{
		if (USVBorderSubsystem* Self = WeakThis.Get())
		{
			Self->SendGhostHit(Ghost, Hit);
		}
	};
	bRunning = true;
	TArray<FString> Names;
	for (const FNeighbour& N : Neighbours)
	{
		Names.Add(FString::Printf(TEXT("%s (%d zones sent, link %s)"), *N.Name.ToString(), N.Sent.Num(), *N.LinkUrl));
	}
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVBorder: Region %s, link port %d, %.0f snapshots/s, neighbours: %s; %d ghost zones"), *SelfName.ToString(),
		Cluster.Regions[SelfIndex].LinkPort, Cluster.SnapshotHz, Names.IsEmpty() ? TEXT("none") : *FString::Join(Names, TEXT(", ")),
		SolarVoid::Border::GhostZones(Cluster, SelfIndex).Num());
}

void USVBorderSubsystem::StartLink()
{
	const int32 Port = FSVGameData::Get().Cluster.Regions[SelfIndex].LinkPort;
	FHttpServerModule& Http = FModuleManager::LoadModuleChecked<FHttpServerModule>(TEXT("HTTPServer"));
	Router = Http.GetHttpRouter(uint32(Port), true);
	if (!Router.IsValid())
	{
		UE_LOG(LogSolarVoidNet, Error, TEXT("SVBorder: cannot listen on link port %d; neighbours will not see this Region"), Port);
		return;
	}
	const TWeakObjectPtr<USVBorderSubsystem> Weak(this);
	RouteHandles.Add(Router->BindRoute(FHttpPath(TEXT("/v1/border/snapshot")), EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateLambda([Weak](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		if (USVBorderSubsystem* Self = Weak.Get())
		{
			Self->ApplySnapshot(BodyOf(Request));
		}
		OnComplete(Ok());
		return true;
	})));
	RouteHandles.Add(Router->BindRoute(FHttpPath(TEXT("/v1/border/hit")), EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateLambda([Weak](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
	{
		if (USVBorderSubsystem* Self = Weak.Get())
		{
			Self->ApplyRemoteHit(BodyOf(Request));
		}
		OnComplete(Ok());
		return true;
	})));
	Http.StartAllListeners();
}

void USVBorderSubsystem::Deinitialize()
{
	if (Router.IsValid())
	{
		for (const TSharedPtr<const FHttpRouteHandleInternal>& Handle : RouteHandles)
		{
			if (Handle.IsValid())
			{
				Router->UnbindRoute(Handle);
			}
		}
	}
	RouteHandles.Reset();
	Router.Reset();
	if (bRunning)
	{
		ASVLifeCharacter::OnGhostHit = nullptr;
	}
	bRunning = false;
	Super::Deinitialize();
}

void USVBorderSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bRunning)
	{
		return;
	}
	const double Now = WallNow();
	if (Now >= NextSendAt)
	{
		NextSendAt = Now + Interval;
		SendSnapshots();
	}
	MoveGhosts(DeltaTime);
	DropQuietNeighbours(Now);
	if (Now >= NextHandoffCheckAt)
	{
		NextHandoffCheckAt = Now + 0.1;
		CheckHandoffs();
	}
	if (Now >= NextStatsAt)
	{
		if (NextStatsAt > 0.0)
		{
			TArray<FString> Parts;
			for (const FNeighbour& N : Neighbours)
			{
				Parts.Add(FString::Printf(TEXT("%s: %d snapshots in, last %.1f s ago"), *N.Name.ToString(), Received.FindRef(N.Name), Now - N.LastHeardAt));
			}
			const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVBorder stats: %d ghost zones, %d ghost bodies, hits sent %d, hits applied %d; %s"),
				Zones ? Zones->GetGhostZoneCoords().Num() : 0, Bodies.Num(), HitsSent, HitsApplied, *FString::Join(Parts, TEXT("; ")));
		}
		NextStatsAt = Now + 30.0;
	}
}

FString USVBorderSubsystem::BuildSnapshot(const FNeighbour& To) const
{
	UWorld* World = GetWorld();
	const USVZoneManagerSubsystem* Zones = World->GetSubsystem<USVZoneManagerSubsystem>();
	const AGameStateBase* GameState = World->GetGameState();
	const double ServerNow = GameState ? GameState->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
	TSet<FZoneCoord> Sent(To.Sent);

	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("region"), SelfName.ToString());
	if (const FSVWorldService* Service = FSVWorldService::Get())
	{
		Root->SetStringField(TEXT("server"), Service->GetServerId());
	}
	Root->SetNumberField(TEXT("seq"), Sequence);
	TArray<TSharedPtr<FJsonValue>> ZoneList;
	for (const FZoneCoord& Coord : To.Sent)
	{
		const ASVZoneActor* Actor = Zones ? Zones->FindZoneActor(Coord) : nullptr;
		if (!Actor || Actor->GetPublicState().Generation <= 0)
		{
			continue;
		}
		const FSVZonePublicState& S = Actor->GetPublicState();
		const TSharedRef<FJsonObject> Z = MakeShared<FJsonObject>();
		Z->SetNumberField(TEXT("x"), Coord.X);
		Z->SetNumberField(TEXT("y"), Coord.Y);
		Z->SetStringField(TEXT("profile"), S.ProfileType.ToString());
		Z->SetStringField(TEXT("seed"), FString::Printf(TEXT("%lld"), S.WorldSeed));
		Z->SetNumberField(TEXT("gen"), S.Generation);
		Z->SetNumberField(TEXT("ver"), S.GeneratorVersion);
		Z->SetNumberField(TEXT("attempt"), S.Attempt);
		Z->SetNumberField(TEXT("dead"), int32(S.DeadZone));
		Z->SetNumberField(TEXT("state"), int32(S.State));
		Z->SetStringField(TEXT("hash"), FString::Printf(TEXT("%lld"), S.LayoutHash));
		Z->SetNumberField(TEXT("collapse_in"), S.State == EZoneState::Fade && S.CollapseAtServerTime > 0.0 ? FMath::Max(0.0, S.CollapseAtServerTime - ServerNow) : 0.0);
		const FSVBrokenCells& Broken = Actor->GetBrokenCells();
		Z->SetNumberField(TEXT("broken_gen"), Broken.Generation);
		TArray<TSharedPtr<FJsonValue>> Cells;
		for (const int32 Cell : Broken.Cells)
		{
			Cells.Add(MakeShared<FJsonValueNumber>(Cell));
		}
		Z->SetArrayField(TEXT("broken"), Cells);
		ZoneList.Add(MakeShared<FJsonValueObject>(Z));
	}
	Root->SetArrayField(TEXT("zones"), ZoneList);

	TArray<TSharedPtr<FJsonValue>> BodyList;
	// Echoes, people and animals: from the life records (they have no actor unless one of this server's players is near).
	if (const USVLifeSubsystem* Life = World->GetSubsystem<USVLifeSubsystem>())
	{
		Life->GetSim().ForEach([&](int32 Index, const FSVLifeRecord& R)
		{
			if (!Sent.Contains(SolarVoid::Border::ZoneAt(R.Position, ZoneSizeM)))
			{
				return;
			}
			const TSharedRef<FJsonObject> B = MakeShared<FJsonObject>();
			B->SetStringField(TEXT("id"), FString::Printf(TEXT("l%llu"), R.Id));
			B->SetNumberField(TEXT("kind"), int32(R.Kind));
			B->SetNumberField(TEXT("stage"), R.Stage);
			B->SetNumberField(TEXT("exposure"), FMath::Clamp(FMath::RoundToInt(R.Exposure), 0, 100));
			B->SetNumberField(TEXT("mind"), int32(R.Mind));
			if (R.Kind == ESVLifeKind::Person)
			{
				B->SetStringField(TEXT("name"), R.Name);
				B->SetBoolField(TEXT("survivor"), R.bResists);
				B->SetStringField(TEXT("owner"), R.OwnerName);
			}
			SetVector(B, TEXT(""), R.Position);
			B->SetNumberField(TEXT("yaw"), FMath::RoundToDouble(R.Heading.Rotation().Yaw));
			BodyList.Add(MakeShared<FJsonValueObject>(B));
		});
	}
	// Players.
	for (TActorIterator<ASVCharacter> It(World); It; ++It)
	{
		ASVCharacter* Character = *It;
		if (!IsValid(Character) || Character->IsDead())
		{
			continue;
		}
		const FVector Root3 = Character->GetActorLocation();
		const FVector Feet = Root3 - FVector(0.0, 0.0, Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		if (!Sent.Contains(SolarVoid::Border::ZoneAt(Feet, ZoneSizeM)))
		{
			continue;
		}
		const ASVPlayerState* PS = Character->GetPlayerState<ASVPlayerState>();
		if (!PS || PS->CharacterKey.IsEmpty())
		{
			continue;
		}
		const TSharedRef<FJsonObject> B = MakeShared<FJsonObject>();
		B->SetStringField(TEXT("id"), TEXT("p") + PS->CharacterKey);
		B->SetBoolField(TEXT("player"), true);
		B->SetStringField(TEXT("name"), PS->GetPlayerName());
		SetVector(B, TEXT(""), Feet);
		SetVector(B, TEXT("v"), Character->GetVelocity());
		B->SetNumberField(TEXT("yaw"), FMath::RoundToDouble(Character->GetActorRotation().Yaw));
		BodyList.Add(MakeShared<FJsonValueObject>(B));
	}
	Root->SetArrayField(TEXT("bodies"), BodyList);
	return ToText(Root);
}

void USVBorderSubsystem::SendSnapshots()
{
	++Sequence;
	for (int32 I = 0; I < Neighbours.Num(); ++I)
	{
		FNeighbour& N = Neighbours[I];
		if (N.bInFlight)
		{
			continue; // the last one is still on its way: skip this one rather than queue behind it
		}
		N.bInFlight = true;
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(N.LinkUrl + TEXT("/v1/border/snapshot"));
		Request->SetVerb(TEXT("POST"));
		Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
		Request->SetTimeout(float(FSVGameData::Get().Cluster.LinkTimeoutSeconds));
		Request->SetContentAsString(BuildSnapshot(N));
		const TWeakObjectPtr<USVBorderSubsystem> Weak(this);
		Request->OnProcessRequestComplete().BindLambda([Weak, I](FHttpRequestPtr, FHttpResponsePtr, bool)
		{
			if (USVBorderSubsystem* Self = Weak.Get())
			{
				if (Self->Neighbours.IsValidIndex(I))
				{
					Self->Neighbours[I].bInFlight = false;
				}
			}
		});
		Request->ProcessRequest();
	}
}

void USVBorderSubsystem::ApplySnapshot(const FString& Text)
{
	const TSharedPtr<FJsonObject> Root = Parse(Text);
	if (!Root.IsValid())
	{
		return;
	}
	const FName From(*Root->GetStringField(TEXT("region")));
	FNeighbour* Neighbour = Neighbours.FindByPredicate([From](const FNeighbour& N) { return N.Name == From; });
	if (!Neighbour)
	{
		return; // not a neighbour of this Region: ignore
	}
	const double Now = WallNow();
	if (Neighbour->bWarnedQuiet)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVBorder: %s is sending again"), *From.ToString());
		Neighbour->bWarnedQuiet = false;
	}
	if (Received.FindRef(From) == 0)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVBorder: first snapshot from %s"), *From.ToString());
	}
	Neighbour->LastHeardAt = Now;
	Root->TryGetStringField(TEXT("server"), Neighbour->ServerId);
	Received.FindOrAdd(From) += 1;
	UWorld* World = GetWorld();
	USVZoneManagerSubsystem* Zones = World->GetSubsystem<USVZoneManagerSubsystem>();
	const FSVClusterData& Cluster = FSVGameData::Get().Cluster;

	const TArray<TSharedPtr<FJsonValue>>* ZoneList = nullptr;
	if (Zones && Root->TryGetArrayField(TEXT("zones"), ZoneList))
	{
		for (const TSharedPtr<FJsonValue>& V : *ZoneList)
		{
			const TSharedPtr<FJsonObject> Z = V->AsObject();
			if (!Z.IsValid())
			{
				continue;
			}
			const FZoneCoord Coord(int32(Z->GetNumberField(TEXT("x"))), int32(Z->GetNumberField(TEXT("y"))));
			if (SolarVoid::Border::OwnerOf(Cluster, Coord) != Neighbour->Index)
			{
				continue; // a Region may only speak for its own zones
			}
			FSVZonePublicState State;
			State.Coord = Coord;
			State.ProfileType = FName(*Z->GetStringField(TEXT("profile")));
			State.WorldSeed = FCString::Atoi64(*Z->GetStringField(TEXT("seed")));
			State.Generation = int32(Z->GetNumberField(TEXT("gen")));
			State.GeneratorVersion = int32(Z->GetNumberField(TEXT("ver")));
			State.Attempt = int32(Z->GetNumberField(TEXT("attempt")));
			State.DeadZone = EDeadZone(int32(Z->GetNumberField(TEXT("dead"))));
			State.State = EZoneState(int32(Z->GetNumberField(TEXT("state"))));
			State.LayoutHash = FCString::Atoi64(*Z->GetStringField(TEXT("hash")));
			FSVBrokenCells Broken;
			Broken.Generation = int32(Z->GetNumberField(TEXT("broken_gen")));
			const TArray<TSharedPtr<FJsonValue>>* Cells = nullptr;
			if (Z->TryGetArrayField(TEXT("broken"), Cells))
			{
				for (const TSharedPtr<FJsonValue>& C : *Cells)
				{
					Broken.Cells.Add(int32(C->AsNumber()));
				}
			}
			Zones->ServerShowGhostZone(State, Z->GetNumberField(TEXT("collapse_in")), Broken);
		}
	}

	TSet<FString> Keep;
	const TArray<TSharedPtr<FJsonValue>>* BodyList = nullptr;
	if (Root->TryGetArrayField(TEXT("bodies"), BodyList))
	{
		for (const TSharedPtr<FJsonValue>& V : *BodyList)
		{
			const TSharedPtr<FJsonObject> B = V->AsObject();
			if (!B.IsValid())
			{
				continue;
			}
			const FString Key = From.ToString() + TEXT("/") + B->GetStringField(TEXT("id"));
			const FVector Feet = GetVector(*B, TEXT(""));
			if (SolarVoid::Border::OwnerOf(Cluster, SolarVoid::Border::ZoneAt(Feet, ZoneSizeM)) != Neighbour->Index)
			{
				continue;
			}
			Keep.Add(Key);
			FSVLifeLook Look;
			bool bPlayer = false;
			B->TryGetBoolField(TEXT("player"), bPlayer);
			Look.bPlayer = bPlayer;
			Look.Kind = bPlayer ? uint8(ESVLifeKind::Person) : uint8(B->GetNumberField(TEXT("kind")));
			Look.Stage = bPlayer ? 1 : uint8(B->GetNumberField(TEXT("stage")));
			Look.Exposure = bPlayer ? 0 : uint8(B->GetNumberField(TEXT("exposure")));
			Look.Mind = bPlayer ? 0 : uint8(B->GetNumberField(TEXT("mind")));
			B->TryGetStringField(TEXT("name"), Look.Name);
			B->TryGetBoolField(TEXT("survivor"), Look.bSurvivor);
			B->TryGetStringField(TEXT("owner"), Look.OwnerName);
			FString Id = B->GetStringField(TEXT("id"));
			Look.RecordId = Id.StartsWith(TEXT("l")) ? FCString::Atoi64(*Id.RightChop(1)) : 0;

			FGhostBody& Ghost = Bodies.FindOrAdd(Key);
			Ghost.Region = From;
			Ghost.SeenAt = Now;
			Ghost.TargetRotation = FRotator(0.0, B->GetNumberField(TEXT("yaw")), 0.0);
			Ghost.Velocity = bPlayer ? GetVector(*B, TEXT("v")) : FVector::ZeroVector;
			ASVLifeCharacter* Actor = Ghost.Actor.Get();
			if (!Actor)
			{
				FActorSpawnParameters Params;
				Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				Actor = World->SpawnActor<ASVLifeCharacter>(ASVLifeCharacter::StaticClass(), Feet + FVector(0.0, 0.0, 100.0), Ghost.TargetRotation, Params);
				if (!Actor)
				{
					Bodies.Remove(Key);
					continue;
				}
				Ghost.Actor = Actor;
			}
			Actor->ServerMakeGhost(Look, Key);
			Ghost.Target = Feet + FVector(0.0, 0.0, Actor->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
			if (Actor->GetActorLocation().Z == Feet.Z + 100.0)
			{
				Actor->SetActorLocation(Ghost.Target, false, nullptr, ETeleportType::TeleportPhysics);
			}
		}
	}
	RemoveGhostsOf(From, &Keep);
}

void USVBorderSubsystem::MoveGhosts(float DeltaTime)
{
	// Each ghost closes on the owner's latest position within about one snapshot interval (the owner simulates; this only
	// shows). Clients then smooth the replicated movement as for any other character.
	const float Alpha = FMath::Clamp(float(DeltaTime / Interval), 0.0f, 1.0f);
	for (TPair<FString, FGhostBody>& Pair : Bodies)
	{
		ASVLifeCharacter* Actor = Pair.Value.Actor.Get();
		if (!Actor)
		{
			continue;
		}
		const FVector From = Actor->GetActorLocation();
		const FVector To = Pair.Value.Target;
		if (FVector::DistSquared(From, To) > FMath::Square(1000.0))
		{
			Actor->SetActorLocationAndRotation(To, Pair.Value.TargetRotation, false, nullptr, ETeleportType::TeleportPhysics);
			continue;
		}
		const FVector Next = FMath::Lerp(From, To, Alpha);
		Actor->SetActorLocationAndRotation(Next, FMath::RInterpTo(Actor->GetActorRotation(), Pair.Value.TargetRotation, DeltaTime, 10.0f));
		if (DeltaTime > 0.0f)
		{
			Actor->GetCharacterMovement()->Velocity = (Next - From) / DeltaTime;
		}
	}
}

void USVBorderSubsystem::RemoveGhostsOf(FName Region, const TSet<FString>* Keep)
{
	for (auto It = Bodies.CreateIterator(); It; ++It)
	{
		if (It.Value().Region == Region && (!Keep || !Keep->Contains(It.Key())))
		{
			if (ASVLifeCharacter* Actor = It.Value().Actor.Get())
			{
				Actor->Destroy();
			}
			It.RemoveCurrent();
		}
	}
}

void USVBorderSubsystem::DropQuietNeighbours(double Now)
{
	const double Timeout = FSVGameData::Get().Cluster.GhostTimeoutSeconds;
	for (FNeighbour& N : Neighbours)
	{
		if (Received.FindRef(N.Name) > 0 && !N.bWarnedQuiet && Now - N.LastHeardAt > Timeout)
		{
			// The neighbour stopped (or its link did): its bodies vanish; its zones stay as they were last seen.
			N.bWarnedQuiet = true;
			UE_LOG(LogSolarVoidNet, Warning, TEXT("SVBorder: no snapshot from %s for %.1f s; its ghost bodies are removed"), *N.Name.ToString(), Now - N.LastHeardAt);
			RemoveGhostsOf(N.Name, nullptr);
		}
	}
}

void USVBorderSubsystem::SendGhostHit(ASVLifeCharacter& Ghost, const FSVHit& Hit)
{
	const FString& Key = Ghost.GetGhostKey();
	FString RegionName;
	FString Id;
	if (!Key.Split(TEXT("/"), &RegionName, &Id))
	{
		return;
	}
	if (!Id.StartsWith(TEXT("l")))
	{
		// [ASSUMPTION] No PvP across the border for now: the owner cannot check the attacker's flags (docs/DECISIONS.md M7.4).
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVBorder: hit on player ghost %s not sent (no PvP across a Region border)"), *Key);
		return;
	}
	const FNeighbour* N = Neighbours.FindByPredicate([&](const FNeighbour& X) { return X.Name == FName(*RegionName); });
	if (!N)
	{
		return;
	}
	const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
	O->SetStringField(TEXT("region"), SelfName.ToString());
	O->SetStringField(TEXT("target"), Id.RightChop(1));
	O->SetNumberField(TEXT("damage"), Hit.Damage);
	O->SetNumberField(TEXT("method"), int32(Hit.Method));
	O->SetBoolField(TEXT("weak"), Hit.bWeakPoint);
	O->SetNumberField(TEXT("stagger"), Hit.StaggerS);
	SetVector(O, TEXT(""), Hit.Location);
	O->SetStringField(TEXT("key"), Hit.InstigatorKey);
	O->SetStringField(TEXT("cause"), Hit.Cause);
	O->SetStringField(TEXT("source"), Hit.StructureSource.ToString());
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(N->LinkUrl + TEXT("/v1/border/hit"));
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetTimeout(float(FSVGameData::Get().Cluster.LinkTimeoutSeconds));
	Request->SetContentAsString(ToText(O));
	Request->ProcessRequest();
	++HitsSent;
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVBorderHit sent: %s by %s, %.1f damage%s"), *Key, *Hit.InstigatorKey, Hit.Damage, Hit.bWeakPoint ? TEXT(" (weak point)") : TEXT(""));
}

void USVBorderSubsystem::ApplyRemoteHit(const FString& Text)
{
	const TSharedPtr<FJsonObject> O = Parse(Text);
	USVLifeSubsystem* Life = GetWorld()->GetSubsystem<USVLifeSubsystem>();
	if (!O.IsValid() || !Life)
	{
		return;
	}
	const FName From(*O->GetStringField(TEXT("region")));
	if (!Neighbours.ContainsByPredicate([From](const FNeighbour& N) { return N.Name == From; }))
	{
		return;
	}
	const uint64 Target = FCString::Strtoui64(*O->GetStringField(TEXT("target")), nullptr, 10);
	FSVHit Hit;
	Hit.Damage = O->GetNumberField(TEXT("damage"));
	Hit.Method = ESVHitMethod(uint8(O->GetNumberField(TEXT("method"))));
	Hit.bWeakPoint = O->GetBoolField(TEXT("weak"));
	Hit.StaggerS = O->GetNumberField(TEXT("stagger"));
	Hit.Location = GetVector(*O, TEXT(""));
	// [ASSUMPTION] The attacker is on the other server: no instigator here, so no kill credit or loot claim (M7.4).
	Hit.InstigatorKey = O->GetStringField(TEXT("key"));
	Hit.Cause = O->GetStringField(TEXT("cause"));
	Hit.StructureSource = FName(*O->GetStringField(TEXT("source")));
	const FSVLifeRecord* Before = Life->GetSim().Find(Target);
	if (!Before)
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVBorderHit from %s: record %llu is gone"), *From.ToString(), Target);
		return;
	}
	const double Dealt = Life->ApplyHitToEcho(Target, Hit);
	++HitsApplied;
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVBorderHit applied: from %s by %s on record %llu: %.1f damage dealt%s"), *From.ToString(), *Hit.InstigatorKey, Target, Dealt,
		Life->GetSim().Find(Target) ? TEXT("") : TEXT(", it died"));
}

void USVBorderSubsystem::CheckHandoffs()
{
	ASVGameMode* GameMode = GetWorld()->GetAuthGameMode<ASVGameMode>();
	if (!GameMode || !FSVWorldService::Get())
	{
		return;
	}
	const FSVClusterData& Cluster = FSVGameData::Get().Cluster;
	const double Now = WallNow();
	for (TActorIterator<ASVCharacter> It(GetWorld()); It; ++It)
	{
		ASVCharacter* Character = *It;
		APlayerController* PC = IsValid(Character) ? Cast<APlayerController>(Character->GetController()) : nullptr;
		if (!PC || Character->IsDead() || !Character->IsLoaded())
		{
			continue;
		}
		const FVector Feet = Character->GetActorLocation() - FVector(0.0, 0.0, Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		const int32 Target = SolarVoid::Border::HandoffTarget(Cluster, SelfIndex, Feet, ZoneSizeM);
		if (Target == INDEX_NONE)
		{
			continue;
		}
		const FNeighbour* N = Neighbours.FindByPredicate([Target](const FNeighbour& X) { return X.Index == Target; });
		if (!N || N->ServerId.IsEmpty() || Now - N->LastHeardAt > Cluster.GhostTimeoutSeconds)
		{
			continue; // that server is not running (or not heard from): the player stays here, on the ghost ground, until it is
		}
		GameMode->BeginHandoff(PC, N->Name, N->ServerId, N->GameAddress);
	}
}
