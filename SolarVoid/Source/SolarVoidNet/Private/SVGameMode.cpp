#include "SVGameMode.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "HAL/PlatformMisc.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "SVBuildSubsystem.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeSubsystem.h"
#include "SVLootContainer.h"
#include "SVLootSubsystem.h"
#include "SVNoiseSubsystem.h"
#include "SVPlayerController.h"
#include "SVPlayerState.h"
#include "SVPlayerTypes.h"
#include "SVZoneActor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "SVZoneManagerSubsystem.h"
#include "TimerManager.h"
#include "SolarVoidNetLog.h"
#include "GameFramework/GameSession.h"
#include "SVSaveFile.h"
#include "SVWorldService.h"
#include "SVWorldStoreRules.h"

namespace
{
	const FName PlayerBody(TEXT("player_body"));
	const FName CatalystDrop(TEXT("catalyst_drop"));

	double RealSeconds(double ScaledSeconds)
	{
		return ScaledSeconds / FMath::Max(1.0, FSVGameData::Get().Server.TimeScale);
	}

	FSVDeathReport MakeReport(const FSVDeathOutcome& Outcome, const FSVCharacterRecord& Before, const FString& Cause, const FString& Place, bool bCollapse,
		const FSVGameData& Data)
	{
		FSVDeathReport R;
		R.bValid = true;
		R.Cause = Cause;
		R.Place = Place;
		R.LivesBefore = Outcome.LivesBefore;
		R.LivesAfter = Outcome.LivesAfter;
		R.bCollapse = bCollapse;
		R.bFinal = Outcome.bFinal;
		R.FinalLevel = Before.Level(Data);
		R.SecondsSurvived = float(Before.SecondsSurvived);
		R.KillsByStage = Before.KillsByStage;
		return R;
	}
}

ASVGameMode::ASVGameMode()
{
	DefaultPawnClass = ASVCharacter::StaticClass();
	PlayerControllerClass = ASVPlayerController::StaticClass();
	PlayerStateClass = ASVPlayerState::StaticClass();
}

void ASVGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);

	if (!FSVGameData::IsGlobalValid())
	{
		ErrorMessage = TEXT("Solar Void game data is invalid; see LogSolarVoidData errors.");
		UE_LOG(LogSolarVoidNet, Error, TEXT("%s"), *ErrorMessage);
		if (GetNetMode() == NM_DedicatedServer)
		{
			// A server must never run on bad balance data.
			FPlatformMisc::RequestExitWithStatus(false, 3);
		}
		return;
	}

	UE_LOG(LogSolarVoidNet, Display, TEXT("SolarVoid server ready: map=%s netmode=%d max_players=%d accounts=%s saves=%s"),
		*MapName, static_cast<int32>(GetNetMode()), FSVGameData::Get().Server.MaxPlayers,
		FSVWorldService::Get() ? TEXT("world service") : *Store.GetDirectory(), *SolarVoid::SaveFile::Describe());
}

void ASVGameMode::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
	Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
	if (!ErrorMessage.IsEmpty())
	{
		return;
	}
	const int32 MaxPlayers = FSVGameData::Get().Server.MaxPlayers;
	if (GetNumPlayers() >= MaxPlayers)
	{
		ErrorMessage = FString::Printf(TEXT("Server full (%d players)."), MaxPlayers);
		UE_LOG(LogSolarVoidNet, Warning, TEXT("Refused %s: %s"), *Address, *ErrorMessage);
		return;
	}
	// One connection per account.
	const FString Account = FSVAccountStore::CleanName(UGameplayStatics::ParseOption(Options, TEXT("SVAccount")));
	for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
	{
		if (!Account.IsEmpty() && Pair.Key.IsValid() && Pair.Value.Account.Equals(Account, ESearchCase::IgnoreCase))
		{
			ErrorMessage = FString::Printf(TEXT("Account %s is already playing."), *Account);
			UE_LOG(LogSolarVoidNet, Warning, TEXT("Refused %s: %s"), *Address, *ErrorMessage);
			return;
		}
	}
	// M7.3: with the world service, a character plays on one server at a time (its account's lock).
	if (FSVWorldService* Service = FSVWorldService::Get())
	{
		if (Account.IsEmpty())
		{
			ErrorMessage = TEXT("An account name is required on this server.");
		}
		else if (!Service->IsReachable())
		{
			// Do not wait on a service that is away (it would stall every player); the queue keeps retrying in the background.
			ErrorMessage = TEXT("The world store is not answering right now; try again in a minute.");
		}
		else
		{
			FString Holder;
			double SecondsLeft = 0.0;
			const FSVWorldService::ELockResult Result = Service->LockAccount(Account, Holder, SecondsLeft);
			if (Result == FSVWorldService::ELockResult::Unreachable)
			{
				ErrorMessage = TEXT("The world store is not answering right now; try again in a minute.");
			}
			else if (Result == FSVWorldService::ELockResult::Held)
			{
				ErrorMessage = FString::Printf(TEXT("Account %s is playing on another server (%s); try again in %.0f s."), *Account, *Holder, FMath::Max(1.0, SecondsLeft));
			}
			else
			{
				// Another server may have changed it since this one last saw it: read it again at login.
				Accounts.Remove(Account.ToLower());
				PendingLogins.Add(Account.ToLower(), GetWorld()->GetTimeSeconds());
			}
		}
		if (!ErrorMessage.IsEmpty())
		{
			UE_LOG(LogSolarVoidNet, Warning, TEXT("Refused %s: %s"), *Address, *ErrorMessage);
		}
	}
}

void ASVGameMode::SyncWorldLocks()
{
	FSVWorldService* Service = FSVWorldService::Get();
	if (!Service)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	TSet<FString> Wanted;
	for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
	{
		if (Pair.Value.Handoff == EHandoff::Gone)
		{
			continue; // passed to another server: no longer this one's
		}
		Wanted.Add(Pair.Value.Account.ToLower());
		PendingLogins.Remove(Pair.Value.Account.ToLower());
	}
	for (const TPair<FString, FSleeper>& Pair : Sleepers)
	{
		Wanted.Add(SolarVoid::WorldStore::AccountOfCharacterKey(Pair.Key).ToLower());
	}
	for (auto It = PendingLogins.CreateIterator(); It; ++It)
	{
		// A client that was let in but never arrived (it loads the map first) keeps its lock for two minutes.
		if (Now - It.Value() > 120.0)
		{
			It.RemoveCurrent();
			continue;
		}
		Wanted.Add(It.Key());
	}
	Service->SetWantedAccounts(Wanted);
	// An account this server no longer needs has had its last save queued; forget it, so a later autosave cannot send this
	// old copy after another server has stored a newer one (the service would refuse it as stale).
	for (auto It = Accounts.CreateIterator(); It; ++It)
	{
		if (!Wanted.Contains(It.Key()))
		{
			It.RemoveCurrent();
		}
	}
	for (const FString& Lost : Service->TakeLostAccounts())
	{
		// Another server has this account now: its player leaves here, and this server's copy is forgotten (never saved again).
		for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
		{
			APlayerController* PC = Cast<APlayerController>(Pair.Key.Get());
			if (PC && Pair.Value.Account.Equals(Lost, ESearchCase::IgnoreCase) && GameSession)
			{
				GameSession->KickPlayer(PC, FText::FromString(TEXT("Your character is now playing on another server.")));
			}
		}
		Accounts.Remove(Lost.ToLower());
		UE_LOG(LogSolarVoidNet, Warning, TEXT("SVWorldService: account %s was taken over by another server; its player left this one"), *Lost);
	}
}

FString ASVGameMode::InitNewPlayer(APlayerController* NewPlayerController, const FUniqueNetIdRepl& UniqueId, const FString& Options, const FString& Portal)
{
	const FString Result = Super::InitNewPlayer(NewPlayerController, UniqueId, Options, Portal);
	// Development accounts: ?SVAccount=name (GAME_SPEC 6.6 accounts come with the store integration later).
	FString Account = FSVAccountStore::CleanName(UGameplayStatics::ParseOption(Options, TEXT("SVAccount")));
	if (Account.IsEmpty())
	{
		const APlayerState* PS = NewPlayerController ? NewPlayerController->PlayerState.Get() : nullptr;
		Account = FSVAccountStore::CleanName(PS ? PS->GetPlayerName() : FString());
	}
	if (Account.IsEmpty())
	{
		Account = FString::Printf(TEXT("player%d"), Sessions.Num() + 1);
	}
	FSession& Session = Sessions.FindOrAdd(NewPlayerController);
	Session.Account = Account;
	Session.WantedCharacter = UGameplayStatics::ParseOption(Options, TEXT("SVCharacter"));
	return Result;
}

void ASVGameMode::PostLogin(APlayerController* NewPlayer)
{
	if (ASVPlayerController* PC = Cast<ASVPlayerController>(NewPlayer))
	{
		PC->OnRespawnRequested = [this](ASVPlayerController& Controller) { HandleRespawnRequest(Controller); };
		PC->OnPawnLeavingGame = [this](ASVPlayerController& Controller) { return HandleLeavingGame(Controller); };
	}
	Super::PostLogin(NewPlayer);
	const APlayerState* PS = NewPlayer ? NewPlayer->GetPlayerState<APlayerState>() : nullptr;
	UE_LOG(LogSolarVoidNet, Display, TEXT("Player joined: %s (%d connected)"), PS ? *PS->GetPlayerName() : TEXT("?"), GetNumPlayers());
}

void ASVGameMode::BeginPlay()
{
	Super::BeginPlay();
	BuildServices();
	BindBuild();
	BindSurvivors();
	if (USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>())
	{
		Zones->OnZoneCollapsed.AddUObject(this, &ASVGameMode::HandleZoneCollapsed);
	}
	if (USVLifeSubsystem* Life = GetWorld()->GetSubsystem<USVLifeSubsystem>())
	{
		Life->OnEchoKilled.AddUObject(this, &ASVGameMode::HandleEchoKilled);
		Life->OnPersonKilled.AddUObject(this, &ASVGameMode::HandlePersonKilled);
	}
	LoadSocial();
	LastSocialTick = GetWorld()->GetTimeSeconds();
	GetWorldTimerManager().SetTimer(RetryTimer, this, &ASVGameMode::RetryWaitingPlayers, 0.5f, true);
	GetWorldTimerManager().SetTimer(HousekeepingTimer, this, &ASVGameMode::Housekeeping, 1.0f, true);
	NextSaveAt = GetWorld()->GetTimeSeconds() + FSVGameData::Get().Server.SaveIntervalSeconds;
}

void ASVGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	SaveAll();
	Super::EndPlay(EndPlayReason);
}

void ASVGameMode::BuildServices()
{
	Services = MakeShared<FSVPlayerServices>();
	TWeakObjectPtr<ASVGameMode> WeakThis(this);
	Services->StabilityMultiplierAt = [WeakThis](const FVector& Location) -> double
	{
		const ASVGameMode* Self = WeakThis.Get();
		const USVZoneManagerSubsystem* Zones = Self ? Self->GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
		const FSVZoneRuntimeState* State = (Zones && Zones->IsServerRunning()) ? Zones->GetZoneState(Zones->ZoneAt(Location)) : nullptr;
		if (!State)
		{
			return 1.0; // outside the region or not a zone world
		}
		const FSVGameData& Data = FSVGameData::Get();
		// A dead zone drains by its own type (zones.json grey 3x, black 20x); an Anchor not at all.
		const FName TypeId = State->DeadZone == EDeadZone::Grey ? FName(TEXT("grey")) : State->DeadZone == EDeadZone::Black ? FName(TEXT("black")) : State->ProfileType;
		const FSVZoneTypeDef* Type = Data.Zones.FindType(TypeId);
		return Type ? Type->StabilityDrainMultiplier : 1.0;
	};
	Services->ZoneSecondsLeft = [WeakThis](const FVector& Location, double& OutSeconds, FString& OutZone) -> bool
	{
		const ASVGameMode* Self = WeakThis.Get();
		const USVZoneManagerSubsystem* Zones = Self ? Self->GetWorld()->GetSubsystem<USVZoneManagerSubsystem>() : nullptr;
		const FZoneCoord Coord = Zones ? Zones->ZoneAt(Location) : FZoneCoord();
		const FSVZoneRuntimeState* State = Zones ? Zones->GetZoneState(Coord) : nullptr;
		if (!State || State->bPermanent)
		{
			return false;
		}
		OutSeconds = FMath::Max(0.0, (State->CollapseUtc - Zones->Now()).GetTotalSeconds());
		OutZone = FString::Printf(TEXT("Zone %s (%s)"), *Coord.ToString(), SolarVoid::ZoneClock::StateName(State->State));
		return true;
	};
	Services->ReportNoise = [WeakThis](const FVector& Location, double RadiusCm, AActor* Source)
	{
		const ASVGameMode* Self = WeakThis.Get();
		if (USVNoiseSubsystem* Noise = Self ? Self->GetWorld()->GetSubsystem<USVNoiseSubsystem>() : nullptr)
		{
			Noise->ReportNoise(Location, float(RadiusCm), Source, TEXT("player_action"));
		}
	};
	Services->OnDied = [WeakThis](ASVCharacter& Body, const FString& Cause, const FString& KillerKey)
	{
		if (ASVGameMode* Self = WeakThis.Get())
		{
			Self->HandleBodyDied(Body, Cause, KillerKey);
		}
	};
	Services->ResolvePlayerHit = [WeakThis](ASVCharacter& Attacker, ASVCharacter& Victim, bool bDirectHit) -> bool
	{
		ASVGameMode* Self = WeakThis.Get();
		return Self && Self->HandlePlayerHit(Attacker, Victim, bDirectHit);
	};
	Services->GroupRequest = [WeakThis](ASVCharacter& Body, ESVGroupOp Op, const FString& Arg, ASVCharacter* Target)
	{
		if (ASVGameMode* Self = WeakThis.Get())
		{
			Self->HandleGroupRequest(Body, Op, Arg, Target);
		}
	};
	Services->PlaceMarker = [WeakThis](ASVCharacter& Body, const FVector& Location)
	{
		if (ASVGameMode* Self = WeakThis.Get())
		{
			Self->HandleMarker(Body, Location);
		}
	};
}

// ---------------------------------------------------------------------------------------------------------------------
// Accounts and records

FSVAccount* ASVGameMode::GetAccount(const FString& Name, bool bCreate)
{
	const FString Key = Name.ToLower();
	if (FSVAccount* Cached = Accounts.Find(Key))
	{
		return Cached;
	}
	FSVAccount Loaded;
	if (Store.Load(Name, Loaded))
	{
		return &Accounts.Add(Key, MoveTemp(Loaded));
	}
	if (!bCreate)
	{
		return nullptr;
	}
	FSVAccount Fresh;
	Fresh.Name = Name;
	Fresh.CharacterSlots = 1;
	Fresh.CreatedUtc = FDateTime::UtcNow();
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVAccount: created account %s"), *Name);
	FSVAccount& Added = Accounts.Add(Key, MoveTemp(Fresh));
	Store.Save(Added);
	return &Added;
}

FString ASVGameMode::KeyOf(const FSVAccount& Account, const FSVCharacterRecord& Record)
{
	return Account.Name.ToLower() + TEXT("/") + Record.Id.ToString(EGuidFormats::Digits);
}

FSVCharacterRecord* ASVGameMode::FindRecord(const FString& Key, FSVAccount** OutAccount)
{
	FString AccountName, IdText;
	FGuid Id;
	if (!Key.Split(TEXT("/"), &AccountName, &IdText) || !FGuid::Parse(IdText, Id))
	{
		return nullptr;
	}
	FSVAccount* Account = GetAccount(AccountName, false);
	const int32 Index = Account ? Account->IndexOf(Id) : INDEX_NONE;
	if (Index == INDEX_NONE)
	{
		return nullptr;
	}
	if (OutAccount)
	{
		*OutAccount = Account;
	}
	return &Account->Characters[Index];
}

ASVGameMode::FSession* ASVGameMode::SessionOf(const AController* Controller)
{
	return Sessions.Find(TWeakObjectPtr<AController>(const_cast<AController*>(Controller)));
}

ASVCharacter* ASVGameMode::FindBody(const FString& Key) const
{
	for (TActorIterator<ASVCharacter> It(GetWorld()); It; ++It)
	{
		if (IsValid(*It) && !It->IsDead() && It->IsLoaded() && It->GetPlayerKey() == Key)
		{
			return *It;
		}
	}
	return nullptr;
}

APlayerController* ASVGameMode::FindController(const FString& Key) const
{
	for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
	{
		APlayerController* PC = Cast<APlayerController>(Pair.Key.Get());
		if (!PC)
		{
			continue;
		}
		const ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
		if (PS && PS->CharacterKey == Key)
		{
			return PC;
		}
	}
	return nullptr;
}

void ASVGameMode::SaveAccount(const FString& Name)
{
	if (const FSVAccount* Account = Accounts.Find(Name.ToLower()))
	{
		Store.Save(*Account);
	}
}

void ASVGameMode::StorePlacement(FSVCharacterRecord& Record, const ASVCharacter& Body) const
{
	const FSVGameData& Data = FSVGameData::Get();
	Record.bPlaced = true;
	Record.Position = Body.GetActorLocation();
	Record.Yaw = Body.GetActorRotation().Yaw;
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (Zones && Zones->IsServerRunning())
	{
		Record.Zone = Zones->ZoneAt(Record.Position);
		const FSVZoneRuntimeState* State = Zones->GetZoneState(Record.Zone);
		Record.ZoneGeneration = State ? State->Generation : 0;
		const FSVZoneTypeDef* Type = State ? Data.Zones.FindType(State->ProfileType) : nullptr;
		Record.bInAnchor = Type && Type->bPermanent && State->DeadZone == EDeadZone::None;
		if (!State)
		{
			// M7.4: over the border, in a zone another Region owns: its ghost shows the owner's generation.
			if (const ASVZoneActor* Ghost = Zones->FindGhostZone(Record.Zone))
			{
				const FSVZonePublicState& G = Ghost->GetPublicState();
				const FSVZoneTypeDef* GhostType = Data.Zones.FindType(G.ProfileType);
				Record.ZoneGeneration = G.Generation;
				Record.bInAnchor = GhostType && GhostType->bPermanent && G.DeadZone == EDeadZone::None;
			}
		}
	}
}

void ASVGameMode::SaveAll()
{
	for (TActorIterator<ASVCharacter> It(GetWorld()); It; ++It)
	{
		if (!IsValid(*It) || !It->IsLoaded() || It->IsDead())
		{
			continue;
		}
		if (FSVCharacterRecord* Record = FindRecord(It->GetPlayerKey()))
		{
			It->ServerSave(*Record);
			StorePlacement(*Record, **It);
		}
	}
	for (const TPair<FString, FSVAccount>& Pair : Accounts)
	{
		Store.Save(Pair.Value);
	}
	SaveSocial();
	if (const USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>(); Build && Build->IsRunning())
	{
		Build->SaveNow();
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Login, spawning, logout

void ASVGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	LoginCharacter(NewPlayer);
}

void ASVGameMode::LoginCharacter(APlayerController* Controller)
{
	FSession* Session = SessionOf(Controller);
	ASVPlayerState* PS = Controller ? Controller->GetPlayerState<ASVPlayerState>() : nullptr;
	if (!Session || !PS)
	{
		Super::HandleStartingNewPlayer_Implementation(Controller);
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	FSVAccount* Account = GetAccount(Session->Account, true);
	PS->AccountName = Account->Name;

	// A new account, or a slot an admin granted: make the character (GAME_SPEC 6.6).
	if (Account->Characters.IsEmpty() && Account->FreeSlots() > 0)
	{
		FSVCharacterRecord* Created = nullptr;
		const FString Name = Account->Memorials.IsEmpty() ? Account->Name : FString::Printf(TEXT("%s %d"), *Account->Name, Account->Memorials.Num() + 1);
		if (SolarVoid::Characters::Create(Data, *Account, Name, Data.Region.Name, FGuid::NewGuid(), FDateTime::UtcNow(), Created))
		{
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVCharacter: account %s created character %s with %d remaining"), *Account->Name, *Created->Name, Created->LivesRemaining);
			Store.Save(*Account);
		}
	}
	int32 Index = Account->Characters.IndexOfByPredicate([Session](const FSVCharacterRecord& C) { return !Session->WantedCharacter.IsEmpty() && C.Name.Equals(Session->WantedCharacter, ESearchCase::IgnoreCase); });
	if (Index == INDEX_NONE && !Account->Characters.IsEmpty())
	{
		Index = 0;
	}
	if (Index == INDEX_NONE)
	{
		// Only memorials left: no character to play until an admin grants one (GAME_SPEC 6.5, 6.6).
		PS->bNoCharacter = true;
		PS->CharacterKey.Reset();
		PS->LivesRemaining = 0;
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVLogin: account %s has no living character (%d memorial(s))"), *Account->Name, Account->Memorials.Num());
		return;
	}
	FSVCharacterRecord& Record = Account->Characters[Index];
	Session->CharacterId = Record.Id;
	const FString Key = KeyOf(*Account, Record);
	PS->bNoCharacter = false;
	PS->CharacterKey = Key;
	PS->CharacterName = Record.Name;
	PS->SetPlayerName(Record.Name);
	++Stats.Logins;

	// The body may still be lying where it logged out (logout_body_seconds): wake it.
	if (FSleeper* Sleeper = Sleepers.Find(Key))
	{
		ASVCharacter* Body = Sleeper->Body.Get();
		Sleepers.Remove(Key);
		if (IsValid(Body) && !Body->IsDead())
		{
			Controller->Possess(Body);
			++Stats.Wakes;
			UpdatePlayerState(Controller);
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVLogin: %s woke in its body, still in the world"), *Key);
			return;
		}
	}

	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (Record.bPlaced && Zones && Zones->IsServerRunning())
	{
		const FSVZoneRuntimeState* State = Zones->GetZoneState(Record.Zone);
		const int32 Generation = State ? State->Generation : -1;
		const bool bAlive = State && SolarVoid::ZoneClock::IsActive(State->State);
		const ESVLoginResult Result = SolarVoid::Characters::ResolveLogin(Record, Generation, bAlive);
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVLogin: %s zone %s saved gen %d now gen %d alive %d anchor %d -> %s"), *Key, *Record.Zone.ToString(),
			Record.ZoneGeneration, Generation, bAlive ? 1 : 0, Record.bInAnchor ? 1 : 0,
			Result == ESVLoginResult::Wake ? TEXT("wake") : Result == ESVLoginResult::Spawn ? TEXT("spawn") : TEXT("collapse death"));
		if (Result == ESVLoginResult::CollapseDeath)
		{
			// GAME_SPEC 3.4: logging into a reset zone kills; carried items are gone with the zone.
			const FSVCharacterRecord Before = Record;
			const FString Cause = TEXT("Your zone reset while you were logged out");
			const FString Place = FString::Printf(TEXT("Zone %s"), *Before.Zone.ToString());
			const FSVDeathOutcome Outcome = SolarVoid::Characters::RecordDeath(Data, *Account, Index, ESVDeathKind::Collapse, Cause, Place, FDateTime::UtcNow());
			++Stats.Deaths;
			++Stats.LoginDeaths;
			PS->LastDeath = MakeReport(Outcome, Before, Cause, Place, true, Data);
			PS->LastDeathAt = GetGameState<AGameStateBase>() ? float(GetGameState<AGameStateBase>()->GetServerWorldTimeSeconds()) : 0.0f;
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVDeath: %s login death (zone %s reset): remaining %d -> %d%s"), *Key, *Before.Zone.ToString(),
				Outcome.LivesBefore, Outcome.LivesAfter, Outcome.bFinal ? TEXT(", FINAL - memorial written") : TEXT(""));
			Store.Save(*Account);
			if (Outcome.bFinal)
			{
				++Stats.FinalDeaths;
				PS->bNoCharacter = true;
				PS->LivesRemaining = 0;
				PS->CharacterKey.Reset();
				return;
			}
			SolarVoid::Characters::PrepareRespawn(Data, Account->Characters[Index]);
			Store.Save(*Account);
		}
	}
	UpdatePlayerState(Controller);
	RestartPlayer(Controller);
}

void ASVGameMode::RestartPlayer(AController* NewPlayer)
{
	APlayerController* PC = Cast<APlayerController>(NewPlayer);
	const ASVPlayerState* PS = PC ? PC->GetPlayerState<ASVPlayerState>() : nullptr;
	FSVCharacterRecord* Record = PS ? FindRecord(PS->CharacterKey) : nullptr;
	if (!PC || !Record)
	{
		return; // no character (memorials only) or not a player
	}
	const FSVGameData& Data = FSVGameData::Get();
	const double HalfHeight = Data.Player.CapsuleHalfHeightCm;
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones || !Zones->IsServerRunning())
	{
		// Test maps without zones: the engine's player start.
		AActor* Start = FindPlayerStart(PC);
		SpawnBody(PC, Start ? Start->GetActorTransform() : FTransform(FVector(0.0, 0.0, HalfHeight + 100.0)), false);
		return;
	}
	if (Record->bPlaced)
	{
		// Wake where it logged out, once that zone's world exists on the server again.
		const ASVZoneActor* Actor = Zones->FindZoneActor(Record->Zone);
		if (!Actor || !Actor->HasWorld())
		{
			// M6.7: shapes are built only near players; ask for this spot and wait for it.
			if (Actor && Actor->HasLayout())
			{
				Zones->RequestArea(Record->Position);
			}
			WaitingForZone.AddUnique(PC);
			return;
		}
		WaitingForZone.Remove(PC);
		++Stats.Wakes;
		SpawnBody(PC, FTransform(FRotator(0.0, Record->Yaw, 0.0), Record->Position + FVector(0.0, 0.0, 10.0)), false);
		return;
	}
	// New or respawning: a random ground point in a Fresh zone of the Region (GAME_SPEC 6.4).
	FVector Ground;
	const FVector* Chosen = PendingSpawnAt.Find(PC);
	const ASVZoneActor* ChosenZone = Chosen ? Zones->FindZoneActor(Zones->ZoneAt(*Chosen)) : nullptr;
	if (Chosen && ChosenZone && ChosenZone->HasLayout())
	{
		Ground = *Chosen;
	}
	else if (!Zones->FindSpawnPoint(Ground, true))
	{
		PendingSpawnAt.Remove(PC);
		WaitingForZone.AddUnique(PC);
		return;
	}
	// M6.7: the chosen spot's zone is built first (shapes exist only near players).
	if (!Zones->IsAreaReady(Ground))
	{
		PendingSpawnAt.Add(PC, Ground);
		Zones->RequestArea(Ground);
		WaitingForZone.AddUnique(PC);
		return;
	}
	PendingSpawnAt.Remove(PC);
	WaitingForZone.Remove(PC);
	const bool bRespawn = Record->Deaths > 0;
	const FRotator Facing(0.0, FMath::FRandRange(0.0, 360.0), 0.0);
	SpawnBody(PC, FTransform(Facing, Ground + FVector(0.0, 0.0, HalfHeight + 20.0)), bRespawn);
}

void ASVGameMode::SpawnBody(APlayerController* Controller, const FTransform& Where, bool bRespawn)
{
	ASVPlayerState* PS = Controller->GetPlayerState<ASVPlayerState>();
	FSVAccount* Account = nullptr;
	FSVCharacterRecord* Record = PS ? FindRecord(PS->CharacterKey, &Account) : nullptr;
	if (!Record)
	{
		return;
	}
	if (APawn* Old = Controller->GetPawn())
	{
		Controller->UnPossess();
		Old->Destroy();
	}
	RestartPlayerAtTransform(Controller, Where);
	ASVCharacter* Body = Cast<ASVCharacter>(Controller->GetPawn());
	if (!Body)
	{
		UE_LOG(LogSolarVoidNet, Error, TEXT("SVSpawn: could not spawn a body for %s"), *PS->CharacterKey);
		return;
	}
	Body->ServerLoad(*Record, PS->CharacterKey, Services);
	StorePlacement(*Record, *Body);
	PS->RespawnWaitSeconds = -1.0f;
	++Stats.Spawns;

	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	FString ZoneText = TEXT("-");
	if (Zones && Zones->IsServerRunning())
	{
		const FZoneCoord Coord = Zones->ZoneAt(Body->GetActorLocation());
		const FSVZoneRuntimeState* State = Zones->GetZoneState(Coord);
		ZoneText = FString::Printf(TEXT("%s %s"), *Coord.ToString(), State ? SolarVoid::ZoneClock::StateName(State->State) : TEXT("outside"));
		if (bRespawn)
		{
			++Stats.Respawns;
			// GAME_SPEC 6.4: only Fresh zones of the same Region (the test option -SVSpawnZone forces a zone and is exempt).
			const bool bForced = FCString::Stristr(FCommandLine::Get(), TEXT("SVSpawnZone=")) != nullptr;
			if (!bForced && (!State || State->State != EZoneState::Fresh || Record->Region != FSVGameData::Get().Region.Name))
			{
				++Stats.RespawnViolations;
				UE_LOG(LogSolarVoidNet, Error, TEXT("SVRespawnViolation: %s respawned in %s"), *PS->CharacterKey, *ZoneText);
			}
		}
	}
	UpdatePlayerState(Controller);
	SaveAccount(Account->Name);
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVSpawn: %s (%s) %s in zone %s at %s, remaining %d, level %d"), *PS->CharacterKey, *Record->Name,
		bRespawn ? TEXT("respawned") : Record->Deaths == 0 && Record->SecondsSurvived < 1.0 ? TEXT("spawned") : TEXT("woke"), *ZoneText,
		*Body->GetActorLocation().ToCompactString(), Record->LivesRemaining, Record->Level(FSVGameData::Get()));
	if (!bRespawn)
	{
		WarnPlots(PS->CharacterKey);
	}
}

void ASVGameMode::UpdatePlayerState(APlayerController* Controller)
{
	ASVPlayerState* PS = Controller ? Controller->GetPlayerState<ASVPlayerState>() : nullptr;
	const FSVCharacterRecord* Record = PS ? FindRecord(PS->CharacterKey) : nullptr;
	if (!Record)
	{
		return;
	}
	const ASVCharacter* Body = Cast<ASVCharacter>(Controller->GetPawn());
	PS->LivesRemaining = Record->LivesRemaining;
	PS->Level = (Body && Body->IsLoaded()) ? Body->GetServerAttributes().Level(FSVGameData::Get()) : Record->Level(FSVGameData::Get());
	PS->CharacterName = Record->Name;
}

bool ASVGameMode::HandleLeavingGame(ASVPlayerController& Controller)
{
	return HandleLeavingGame(static_cast<APlayerController*>(&Controller));
}

bool ASVGameMode::HandleLeavingGame(APlayerController* PC)
{
	ASVPlayerState* PS = PC ? PC->GetPlayerState<ASVPlayerState>() : nullptr;
	ASVCharacter* Body = PC ? Cast<ASVCharacter>(PC->GetPawn()) : nullptr;
	if (!Body)
	{
		return false;
	}
	if (const FSession* Session = SessionOf(PC); Session && Session->Handoff != EHandoff::None)
	{
		// M7.4: mid-handoff the character was saved already (and may belong to the next server): no save, no sleeping body.
		PC->UnPossess();
		Body->Destroy();
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVHandoff: %s left during its handoff; body removed, nothing saved here"), PS ? *PS->CharacterKey : TEXT("?"));
		return true;
	}
	FSVAccount* Account = nullptr;
	FSVCharacterRecord* Record = PS ? FindRecord(PS->CharacterKey, &Account) : nullptr;
	if (Record && Body->IsLoaded() && !Body->IsDead())
	{
		Body->ServerSave(*Record);
		StorePlacement(*Record, *Body);
		PC->UnPossess();
		if (Record->bInAnchor)
		{
			// Safe in an Anchor: the body leaves with the player (GAME_SPEC 3.4).
			Body->Destroy();
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVLogout: %s logged out in an Anchor"), *PS->CharacterKey);
		}
		else
		{
			// The body stays, asleep, for logout_body_seconds (time-scaled).
			const double Seconds = RealSeconds(FSVGameData::Get().Server.LogoutBodySeconds);
			Sleepers.Add(PS->CharacterKey, { Body, GetWorld()->GetTimeSeconds() + Seconds });
			// M6.7: the ground under a sleeping body stays built while it lies there.
			if (USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>())
			{
				Zones->RequestArea(Body->GetActorLocation(), Seconds + 5.0);
			}
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVLogout: %s logged out in zone %s gen %d; body stays %.1f s"), *PS->CharacterKey,
				*Record->Zone.ToString(), Record->ZoneGeneration, Seconds);
		}
	}
	else
	{
		PC->UnPossess();
		Body->Destroy();
	}
	if (Account)
	{
		Store.Save(*Account);
	}
	return true;
}

bool ASVGameMode::BeginHandoff(APlayerController* PC, FName TargetRegion, const FString& TargetServerId, const FString& TargetAddress)
{
	FSession* Session = SessionOf(PC);
	FSVWorldService* Service = FSVWorldService::Get();
	if (!Session || Session->Handoff != EHandoff::None || !Service || !Service->IsReachable() || GetWorld()->GetTimeSeconds() < Session->HandoffRetryAt)
	{
		return false;
	}
	ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
	FSVAccount* Account = nullptr;
	FSVCharacterRecord* Record = PS ? FindRecord(PS->CharacterKey, &Account) : nullptr;
	ASVCharacter* Body = Cast<ASVCharacter>(PC->GetPawn());
	if (!Record || !Account || !Body || !Body->IsLoaded() || Body->IsDead())
	{
		return false;
	}
	if (Body->GetVehicle() != nullptr)
	{
		// [ASSUMPTION] Vehicles do not cross Region borders yet (docs/DECISIONS.md M7.4): the rider stays on this server.
		return false;
	}
	Body->ServerSave(*Record);
	StorePlacement(*Record, *Body);
	Record->Region = TargetRegion;
	Body->GetCharacterMovement()->StopMovementImmediately();
	Body->GetCharacterMovement()->DisableMovement();
	Session->Handoff = EHandoff::Giving;
	Store.Save(*Account);
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVHandoff: %s crossed into %s (zone %s gen %d at %s); passing it to %s"), *PS->CharacterKey, *TargetRegion.ToString(),
		*Record->Zone.ToString(), Record->ZoneGeneration, *Record->Position.ToCompactString(), *TargetServerId);
	const TWeakObjectPtr<ASVGameMode> WeakThis(this);
	const TWeakObjectPtr<APlayerController> WeakPC(PC);
	const FString AccountName = Account->Name;
	const FString Key = PS->CharacterKey;
	const FString CharacterName = Record->Name;
	Service->GiveAccount(AccountName, TargetServerId, [WeakThis, WeakPC, AccountName, Key, CharacterName, TargetAddress, TargetRegion](bool bGiven)
	{
		if (ASVGameMode* Self = WeakThis.Get())
		{
			Self->FinishHandoff(WeakPC, AccountName, Key, CharacterName, TargetAddress, TargetRegion, bGiven);
		}
	});
	return true;
}

void ASVGameMode::FinishHandoff(TWeakObjectPtr<APlayerController> WeakPC, const FString& AccountName, const FString& Key, const FString& CharacterName,
	const FString& TargetAddress, FName TargetRegion, bool bGiven)
{
	APlayerController* PC = WeakPC.Get();
	FSession* Session = PC ? SessionOf(PC) : nullptr;
	ASVCharacter* Body = PC ? Cast<ASVCharacter>(PC->GetPawn()) : nullptr;
	if (!bGiven)
	{
		// The lock stays here: the character plays on where it stands and tries again shortly.
		if (Session)
		{
			Session->Handoff = EHandoff::None;
			Session->HandoffRetryAt = GetWorld()->GetTimeSeconds() + 5.0;
		}
		if (FSVCharacterRecord* Record = FindRecord(Key))
		{
			Record->Region = FSVGameData::Get().Region.Name;
		}
		if (Body)
		{
			Body->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		}
		UE_LOG(LogSolarVoidNet, Warning, TEXT("SVHandoff: %s could not be passed to %s; it stays here for now"), *Key, *TargetRegion.ToString());
		return;
	}
	// The next server holds the account now: this server forgets it and never saves it again.
	Accounts.Remove(AccountName.ToLower());
	Sleepers.Remove(Key);
	++HandoffsOut;
	if (!PC || !Session)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVHandoff: %s passed to %s (its player had already left)"), *Key, *TargetRegion.ToString());
		return;
	}
	Session->Handoff = EHandoff::Gone;
	if (ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>())
	{
		PS->CharacterKey.Reset();
	}
	if (Body)
	{
		PC->UnPossess();
		Body->Destroy();
	}
	FString Url = FString::Printf(TEXT("%s?SVAccount=%s"), *TargetAddress, *AccountName);
	if (!CharacterName.Contains(TEXT(" ")) && !CharacterName.Contains(TEXT("?")))
	{
		Url += TEXT("?SVCharacter=") + CharacterName;
	}
	PC->ClientTravel(Url, TRAVEL_Absolute);
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVHandoff: %s passed to %s; client sent to %s"), *Key, *TargetRegion.ToString(), *Url);
}

void ASVGameMode::Logout(AController* Exiting)
{
	// Normally the body was handled already, when the engine asked the controller to drop it (PawnLeavingGame).
	if (APlayerController* PC = Cast<APlayerController>(Exiting); PC && PC->GetPawn())
	{
		HandleLeavingGame(PC);
	}
	const APlayerState* AnyPS = Exiting ? Exiting->GetPlayerState<APlayerState>() : nullptr;
	UE_LOG(LogSolarVoidNet, Display, TEXT("Player left: %s"), AnyPS ? *AnyPS->GetPlayerName() : TEXT("?"));
	WaitingForZone.Remove(Exiting);
	PendingSpawnAt.Remove(Exiting);
	Sessions.Remove(TWeakObjectPtr<AController>(Exiting));
	Super::Logout(Exiting);
}

void ASVGameMode::RetryWaitingPlayers()
{
	const TArray<TObjectPtr<AController>> Waiting = WaitingForZone;
	for (AController* Controller : Waiting)
	{
		const ASVCharacter* Body = Controller ? Cast<ASVCharacter>(Controller->GetPawn()) : nullptr;
		if (IsValid(Controller) && (!Body || Body->IsDead()))
		{
			RestartPlayer(Controller);
		}
		else
		{
			WaitingForZone.Remove(Controller);
		}
	}
}

double ASVGameMode::EstimateFreshWait() const
{
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones || !Zones->IsServerRunning())
	{
		return -1.0;
	}
	const FDateTime Now = Zones->Now();
	double Best = -1.0;
	for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Zones->GetLifecycle().GetZones())
	{
		double Seconds = -1.0;
		if (Pair.Value.State == EZoneState::Rebuilding)
		{
			Seconds = 5.0; // generation takes seconds
		}
		else if (Pair.Value.State == EZoneState::Void)
		{
			Seconds = FMath::Max(0.0, (Pair.Value.RebuildUtc - Now).GetTotalSeconds()) + 5.0;
		}
		if (Seconds >= 0.0 && (Best < 0.0 || Seconds < Best))
		{
			Best = Seconds;
		}
	}
	return Best;
}

void ASVGameMode::Housekeeping()
{
	const double Now = GetWorld()->GetTimeSeconds();
	SyncWorldLocks();
	// Logged-out bodies leave the world when their time is up; their record already holds where they lie.
	for (auto It = Sleepers.CreateIterator(); It; ++It)
	{
		ASVCharacter* Body = It.Value().Body.Get();
		if (!IsValid(Body))
		{
			It.RemoveCurrent();
			continue;
		}
		if (Now >= It.Value().Until)
		{
			FSVAccount* Account = nullptr;
			if (FSVCharacterRecord* Record = FindRecord(It.Key(), &Account))
			{
				Body->ServerSave(*Record);
				StorePlacement(*Record, *Body);
				Store.Save(*Account);
			}
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVLogout: %s's body left the world"), *It.Key());
			Body->Destroy();
			It.RemoveCurrent();
		}
	}
	// Test option (soak): dead players respawn by themselves, as if they pressed Space.
	static const bool bAutoRespawn = FParse::Param(FCommandLine::Get(), TEXT("SVAutoRespawn"));
	if (bAutoRespawn)
	{
		TArray<ASVPlayerController*> Dead;
		for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
		{
			ASVPlayerController* PC = Cast<ASVPlayerController>(Pair.Key.Get());
			const ASVCharacter* Body = PC ? Cast<ASVCharacter>(PC->GetPawn()) : nullptr;
			if (PC && (!Body || Body->IsDead()) && !WaitingForZone.Contains(PC))
			{
				Dead.Add(PC);
			}
		}
		for (ASVPlayerController* PC : Dead)
		{
			HandleRespawnRequest(*PC);
		}
	}
	// HUD numbers and the respawn wait.
	const double Wait = EstimateFreshWait();
	for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
	{
		APlayerController* PC = Cast<APlayerController>(Pair.Key.Get());
		if (!PC)
		{
			continue;
		}
		UpdatePlayerState(PC);
		if (ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>())
		{
			PS->RespawnWaitSeconds = WaitingForZone.Contains(PC) ? float(Wait) : -1.0f;
		}
	}
	TickSocial(Now - LastSocialTick);
	LastSocialTick = Now;
	PushSocial();
	if (Now >= NextSaveAt)
	{
		NextSaveAt = Now + FSVGameData::Get().Server.SaveIntervalSeconds;
		SaveAll();
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVAutosave: characters, accounts and social state saved (every %.0f s)"), FSVGameData::Get().Server.SaveIntervalSeconds);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Deaths and respawns

void ASVGameMode::HandleBodyDied(ASVCharacter& Body, const FString& Cause, const FString& KillerKey)
{
	const bool bCollapse = bCollapseDeathPending;
	bCollapseDeathPending = false;
	const FString Key = Body.GetPlayerKey();
	// GAME_SPEC 10.1: every flag ends on either death; a player kill changes the killer's alignment (owner ruling).
	HandlePvpDeath(Key, Body.GetServerAlignment(), KillerKey);
	FSVAccount* Account = nullptr;
	FSVCharacterRecord* Record = FindRecord(Key, &Account);
	if (!Record)
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	Body.ServerSave(*Record);
	const FSVCharacterRecord Before = *Record;
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FString Place = (Zones && Zones->IsServerRunning()) ? FString::Printf(TEXT("Zone %s"), *Zones->ZoneAt(Body.GetActorLocation()).ToString()) : FString(TEXT("-"));
	const int32 Index = Account->IndexOf(Record->Id);
	const FSVDeathOutcome Outcome = SolarVoid::Characters::RecordDeath(Data, *Account, Index, bCollapse ? ESVDeathKind::Collapse : ESVDeathKind::Normal,
		Cause, Place, FDateTime::UtcNow());
	++Stats.Deaths;

	// A normal death leaves a body holding what was carried; Echoes may eat it (GAME_SPEC 5.3, 6.3).
	const FVector Feet = Body.GetActorLocation() - FVector(0.0, 0.0, Data.Player.CapsuleHalfHeightCm);
	if (!bCollapse)
	{
		ASVLootContainer* Container = nullptr;
		if (USVLootSubsystem* Loot = GetWorld()->GetSubsystem<USVLootSubsystem>())
		{
			Container = Loot->SpawnContainer(PlayerBody, Feet, Outcome.Dropped, true);
		}
		if (USVLifeSubsystem* Life = GetWorld()->GetSubsystem<USVLifeSubsystem>(); Life && Life->IsRunning())
		{
			const uint64 FoodId = Life->AddPlayerBody(Feet);
			if (Container)
			{
				Container->BodyFoodId = FoodId;
			}
		}
	}

	APlayerController* PC = FindController(Key);
	ASVPlayerState* PS = PC ? PC->GetPlayerState<ASVPlayerState>() : nullptr;
	if (PS)
	{
		PS->LastDeath = MakeReport(Outcome, Before, Cause, Place, bCollapse, Data);
		PS->LastDeathAt = GetGameState<AGameStateBase>() ? float(GetGameState<AGameStateBase>()->GetServerWorldTimeSeconds()) : 0.0f;
		PS->LivesRemaining = Outcome.LivesAfter;
	}
	int32 DroppedItems = 0;
	for (const FSVItemStack& Stack : Outcome.Dropped)
	{
		DroppedItems += Stack.Count;
	}
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVDeath: %s (%s) %s at %s: %s; remaining %d -> %d; %s%s"), *Key, *Before.Name, bCollapse ? TEXT("collapse death") : TEXT("died"),
		*Place, *Cause, Outcome.LivesBefore, Outcome.LivesAfter,
		bCollapse ? TEXT("carried items destroyed") : *FString::Printf(TEXT("%d item(s) left at the body"), DroppedItems),
		Outcome.bFinal ? TEXT("; FINAL - only the memorial remains") : TEXT(""));

	if (Outcome.bFinal)
	{
		++Stats.FinalDeaths;
		if (PS)
		{
			PS->bNoCharacter = true;
			PS->CharacterKey.Reset();
			PS->LivesRemaining = 0;
		}
	}
	else if (FSVCharacterRecord* After = FindRecord(Key))
	{
		SolarVoid::Characters::PrepareRespawn(Data, *After);
	}
	Store.Save(*Account);
	Sleepers.Remove(Key);
	if (!PC)
	{
		Body.Destroy(); // a logged-out body: the player learns at the next login
	}
}

void ASVGameMode::HandleRespawnRequest(ASVPlayerController& Controller)
{
	ASVPlayerState* PS = Controller.GetPlayerState<ASVPlayerState>();
	const FSession* Handing = SessionOf(&Controller);
	if (!PS || (Handing && Handing->Handoff != EHandoff::None))
	{
		return; // M7.4: mid-handoff (or passed on) the character is not this server's to spawn
	}
	if (PS->bNoCharacter || !FindRecord(PS->CharacterKey))
	{
		// After a final death: play on only if an admin granted a new character.
		const FSession* Session = SessionOf(&Controller);
		FSVAccount* Account = Session ? GetAccount(Session->Account, false) : nullptr;
		if (Account && (!Account->Characters.IsEmpty() || Account->FreeSlots() > 0))
		{
			LoginCharacter(&Controller);
		}
		return;
	}
	if (WaitingForZone.Contains(&Controller))
	{
		return;
	}
	if (APawn* Old = Controller.GetPawn())
	{
		Controller.UnPossess();
		Old->Destroy();
	}
	RestartPlayer(&Controller);
}

void ASVGameMode::HandleZoneCollapsed(const FZoneCoord& Coord)
{
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Zones)
	{
		return;
	}
	TArray<ASVCharacter*> Inside;
	for (TActorIterator<ASVCharacter> It(GetWorld()); It; ++It)
	{
		if (IsValid(*It) && Zones->ZoneAt(It->GetActorLocation()) == Coord)
		{
			Inside.Add(*It);
		}
	}
	for (ASVCharacter* Body : Inside)
	{
		const FString Key = Body->GetPlayerKey();
		if (Sleepers.Contains(Key))
		{
			// Logged out here: the death happens at the next login, when the reset is found (GAME_SPEC 3.4).
			Sleepers.Remove(Key);
			Body->Destroy();
			continue;
		}
		AController* Controller = Body->GetController();
		if (Body->IsLoaded() && !Body->IsDead())
		{
			++CollapseDeaths;
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVCollapseDeath: %s died in the collapse of zone %s"), *Key, *Coord.ToString());
			bCollapseDeathPending = true;
			Body->ServerKill(FString::Printf(TEXT("Caught in the collapse of zone %s"), *Coord.ToString()));
			bCollapseDeathPending = false;
		}
		// Nothing is left standing in a Void: the player chooses when to respawn.
		if (IsValid(Body))
		{
			if (Controller)
			{
				Controller->UnPossess();
			}
			Body->Destroy();
		}
	}
}

static TAutoConsoleVariable<float> CVarLifeChance(TEXT("sv.Echo.LifeDropChance"), -1.0f,
	TEXT("Test: the spare-life drop chance for every Echo killed outside its home zone (-1: echoes.json)."));
static TAutoConsoleVariable<float> CVarRareChance(TEXT("sv.Echo.RareDropChance"), -1.0f,
	TEXT("Test: the chance every killed Echo drops a rare upgrade item (-1: echoes.json rare_drops)."));

void ASVGameMode::HandleEchoKilled(const FSVEchoKill& Kill)
{
	const FSVGameData& Data = FSVGameData::Get();
	++Stats.EchoKills;
	// Kill credit (GAME_SPEC 7.1): progress split by damage share, method and the method's attributes.
	const TMap<FString, TArray<double>> Progress = SolarVoid::KillCredit::Progress(Data, Kill.Stage, Kill.Shares,
		[this](const FString& Key) -> const FSVAttributeSet*
		{
			const ASVCharacter* Body = FindBody(Key);
			return Body ? &Body->GetServerAttributes() : nullptr;
		});
	for (const TPair<FString, TArray<double>>& Pair : Progress)
	{
		if (ASVCharacter* Body = FindBody(Pair.Key))
		{
			Body->ServerAddKillProgress(Pair.Value, Kill.Stage);
		}
	}
	// Alignment (owner ruling, M4): a little for every Echo, more for stronger stages, split like kill credit.
	double Total = 0.0;
	for (const FSVDamageShare& Share : Kill.Shares)
	{
		for (const TPair<ESVHitMethod, double>& M : Share.ByMethod) { Total += M.Value; }
	}
	for (const FSVDamageShare& Share : Kill.Shares)
	{
		double Mine = 0.0;
		for (const TPair<ESVHitMethod, double>& M : Share.ByMethod) { Mine += M.Value; }
		ASVCharacter* Body = FindBody(Share.PlayerKey);
		if (Body && Total > 0.0 && Mine > 0.0)
		{
			Body->ServerAddAlignment(Data.Alignment.EchoKill(Kill.Stage) * Mine / Total, FString::Printf(TEXT("stage %d Echo kill, %.0f%% of the damage"), Kill.Stage, 100.0 * Mine / Total));
		}
	}
	// Catalyst comes only from Echoes (owner ruling 2026-12-30): it drops where the Echo fell.
	const FSVEchoStageDef* Stage = Data.FindEchoStage(Kill.Stage);
	const int32 Catalyst = Stage ? Stage->Catalyst : 0;
	if (Catalyst <= 0)
	{
		return;
	}
	FVector Feet = Kill.Location;
	FHitResult Hit;
	FCollisionObjectQueryParams Objects(ECC_WorldStatic);
	if (GetWorld()->LineTraceSingleByObjectType(Hit, Kill.Location + FVector(0.0, 0.0, 50.0), Kill.Location - FVector(0.0, 0.0, 2000.0), Objects))
	{
		Feet = Hit.ImpactPoint;
	}
	FSVItemStack Drop;
	Drop.Item = Data.Items.CatalystItem;
	Drop.Count = Catalyst;
	TArray<FSVItemStack> Drops = { Drop };
	// GAME_SPEC 6.3: the only way to gain a life is a 1% drop from an Apex killed outside its home zone.
	const double LifeChance = CVarLifeChance.GetValueOnGameThread() >= 0.0f ? double(CVarLifeChance.GetValueOnGameThread()) : Stage ? Stage->LifeDropChance : 0.0;
	if (Kill.bEscapedHome && LifeChance > 0.0 && FMath::FRand() < LifeChance)
	{
		FSVItemStack Life;
		Life.Item = Data.Items.LifeItem;
		Life.Count = 1;
		Drops.Add(Life);
		++Stats.LivesDropped;
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVLifeDrop: stage %d Echo killed outside its home zone dropped a spare life at %s"), Kill.Stage, *Kill.Location.ToCompactString());
	}
	// M6.4 (owner ruling): a rare item used on weapons, by stage (echoes.json rare_drops).
	{
		const float Forced = CVarRareChance.GetValueOnGameThread();
		const double Roll = Forced >= 0.0f ? (FMath::FRand() < Forced ? 0.0 : 1.0) : FMath::FRand();
		const FName Rare = Forced >= 0.0f && Roll == 0.0 ? Data.Echoes.RareDropFor(1, -1.0, FMath::FRand()) : Data.Echoes.RareDropFor(Kill.Stage, Roll, FMath::FRand());
		if (!Rare.IsNone())
		{
			FSVItemStack Item;
			Item.Item = Rare;
			Item.Count = 1;
			Drops.Add(Item);
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVRareDrop: stage %d Echo dropped %s at %s"), Kill.Stage, *Rare.ToString(), *Kill.Location.ToCompactString());
		}
	}
	if (USVLootSubsystem* Loot = GetWorld()->GetSubsystem<USVLootSubsystem>())
	{
		Loot->SpawnContainer(CatalystDrop, Feet, Drops, true);
		Stats.CatalystDropped += Catalyst;
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVCatalystDrop: stage %d Echo dropped %d Catalyst at %s"), Kill.Stage, Catalyst, *Feet.ToCompactString());
	}
}
