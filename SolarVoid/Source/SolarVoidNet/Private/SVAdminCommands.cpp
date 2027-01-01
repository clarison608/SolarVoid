// Admin commands for characters (GAME_SPEC 11.4, M3 "admin command to grant characters"). Server only; from a client use
// "SVAdmin sv.Admin.<command> ..." (development builds). A target is "me" (the caller), a character name or an account name.

#include "SVGameMode.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "SVBuildSubsystem.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "Misc/CoreMisc.h"
#include "SVLifeSubsystem.h"
#include "SVLifeCharacter.h"
#include "SVLootContainer.h"
#include "SVLootSubsystem.h"
#include "SVPlayerController.h"
#include "SVPlayerState.h"
#include "SVZoneActor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/CapsuleComponent.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"

ASVCharacter* ASVGameMode::ResolveTarget(const FString& Target, FString& OutError)
{
	APlayerController* PC = nullptr;
	if (Target.Equals(TEXT("me"), ESearchCase::IgnoreCase))
	{
		PC = ASVPlayerController::CurrentAdmin.Get();
		if (!PC)
		{
			OutError = TEXT("'me' only works from a client (SVAdmin ...)");
			return nullptr;
		}
	}
	else
	{
		for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
		{
			APlayerController* Candidate = Cast<APlayerController>(Pair.Key.Get());
			const ASVPlayerState* PS = Candidate ? Candidate->GetPlayerState<ASVPlayerState>() : nullptr;
			if (PS && (PS->CharacterName.Equals(Target, ESearchCase::IgnoreCase) || PS->AccountName.Equals(Target, ESearchCase::IgnoreCase)))
			{
				PC = Candidate;
				break;
			}
		}
		if (!PC)
		{
			OutError = FString::Printf(TEXT("No player '%s' is connected (try sv.Admin.List)"), *Target);
			return nullptr;
		}
	}
	ASVCharacter* Body = Cast<ASVCharacter>(PC->GetPawn());
	if (!Body || !Body->IsLoaded())
	{
		OutError = FString::Printf(TEXT("'%s' has no living body right now"), *Target);
		return nullptr;
	}
	return Body;
}

FString ASVGameMode::AdminList() const
{
	FString Out = FString::Printf(TEXT("%d player(s):"), Sessions.Num());
	for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
	{
		const APlayerController* PC = Cast<APlayerController>(Pair.Key.Get());
		const ASVPlayerState* PS = PC ? PC->GetPlayerState<ASVPlayerState>() : nullptr;
		if (PS)
		{
			Out += FString::Printf(TEXT("\n  account %s, character %s, remaining %d, level %d%s"), *PS->AccountName,
				PS->bNoCharacter ? TEXT("(none - memorials only)") : *PS->CharacterName, PS->LivesRemaining, PS->Level,
				PC->GetPawn() ? TEXT("") : TEXT(", no body"));
		}
	}
	return Out;
}

FString ASVGameMode::AdminGrantCharacter(const FString& Target, const FString& Name)
{
	// Works for players without a body too (that is the point after a final death).
	APlayerController* PC = Target.Equals(TEXT("me"), ESearchCase::IgnoreCase) ? ASVPlayerController::CurrentAdmin.Get() : nullptr;
	FString AccountName;
	if (PC)
	{
		const FSession* Session = SessionOf(PC);
		AccountName = Session ? Session->Account : FString();
	}
	else
	{
		for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
		{
			APlayerController* Candidate = Cast<APlayerController>(Pair.Key.Get());
			const ASVPlayerState* PS = Candidate ? Candidate->GetPlayerState<ASVPlayerState>() : nullptr;
			if (PS && (PS->AccountName.Equals(Target, ESearchCase::IgnoreCase) || PS->CharacterName.Equals(Target, ESearchCase::IgnoreCase)))
			{
				PC = Candidate;
				AccountName = Pair.Value.Account;
				break;
			}
		}
		if (AccountName.IsEmpty())
		{
			AccountName = FSVAccountStore::CleanName(Target); // an offline account
		}
	}
	FSVAccount* Account = AccountName.IsEmpty() ? nullptr : GetAccount(AccountName, false);
	if (!Account)
	{
		return FString::Printf(TEXT("No account '%s'"), *Target);
	}
	const FSVGameData& Data = FSVGameData::Get();
	Account->CharacterSlots += 1;
	const FString CharacterName = Name.IsEmpty() ? FString::Printf(TEXT("%s %d"), *Account->Name, Account->Characters.Num() + Account->Memorials.Num() + 1) : Name;
	FSVCharacterRecord* Created = nullptr;
	if (!SolarVoid::Characters::Create(Data, *Account, CharacterName, Data.Region.Name, FGuid::NewGuid(), FDateTime::UtcNow(), Created))
	{
		Store.Save(*Account);
		return FString::Printf(TEXT("Granted a slot to %s but could not create the character"), *Account->Name);
	}
	Store.Save(*Account);
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVAdmin: granted character %s (remaining %d) to account %s; slots %d"), *Created->Name, Created->LivesRemaining,
		*Account->Name, Account->CharacterSlots);
	const FString Reply = FString::Printf(TEXT("Granted character '%s' to %s (%d remaining; slots %d)."), *Created->Name, *Account->Name, Created->LivesRemaining, Account->CharacterSlots);
	// Someone with nothing to play starts the new character at once.
	if (PC)
	{
		const ASVPlayerState* PS = PC->GetPlayerState<ASVPlayerState>();
		if (PS && PS->bNoCharacter)
		{
			FSession* Session = SessionOf(PC);
			if (Session)
			{
				Session->WantedCharacter = Created->Name;
			}
			if (APawn* Old = PC->GetPawn())
			{
				PC->UnPossess();
				Old->Destroy();
			}
			LoginCharacter(PC);
		}
	}
	return Reply;
}

FString ASVGameMode::AdminSetLives(const FString& Target, int32 Lives)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	FSVCharacterRecord* Record = Body ? FindRecord(Body->GetPlayerKey()) : nullptr;
	if (!Record)
	{
		return Error.IsEmpty() ? TEXT("No record") : Error;
	}
	Record->LivesRemaining = FMath::Clamp(Lives, 0, 99);
	UpdatePlayerState(Cast<APlayerController>(Body->GetController()));
	SaveAccount(Body->GetPlayerKey().Left(Body->GetPlayerKey().Find(TEXT("/"))));
	return FString::Printf(TEXT("%s now has %d remaining"), *Record->Name, Record->LivesRemaining);
}

FString ASVGameMode::AdminSetAttribute(const FString& Target, FName Attribute, int32 Value)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	const FSVGameData& Data = FSVGameData::Get();
	if (Data.Progression.AttributeIndex(Attribute) == INDEX_NONE)
	{
		return FString::Printf(TEXT("No attribute '%s'"), *Attribute.ToString());
	}
	Body->ServerSetAttribute(Attribute, Value);
	UpdatePlayerState(Cast<APlayerController>(Body->GetController()));
	return FString::Printf(TEXT("%s = %d; level %d"), *Attribute.ToString(), Body->GetServerAttributes().Get(Data, Attribute), Body->GetServerAttributes().Level(Data));
}

FString ASVGameMode::AdminGive(const FString& Target, FName Item, int32 Count)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	if (!FSVGameData::Get().Items.Find(Item))
	{
		return FString::Printf(TEXT("No item '%s' in items.json"), *Item.ToString());
	}
	const int32 Added = Body->ServerGiveItem(Item, FMath::Max(1, Count));
	return FString::Printf(TEXT("Gave %d of %d %s (the rest did not fit)"), Added, FMath::Max(1, Count), *Item.ToString());
}

FString ASVGameMode::AdminKill(const FString& Target, bool bCollapse)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	bCollapseDeathPending = bCollapse;
	Body->ServerKill(bCollapse ? TEXT("Admin: collapse death") : TEXT("Admin: killed"));
	bCollapseDeathPending = false;
	return TEXT("Killed");
}

FString ASVGameMode::AdminTeleport(const FString& Target, const FZoneCoord& Coord)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const double SizeM = FSVGameData::Get().Server.ZoneSizeMeters;
	FVector Ground;
	// M6.7: the zone may have no shapes yet (nobody near): build them before moving the player in.
	if (Zones)
	{
		Zones->BuildZoneNow(Coord);
	}
	if (!Zones || !Zones->FindGroundNear(Coord, FVector2D(SizeM * 0.5 + 6.0, SizeM * 0.5), Ground))
	{
		return FString::Printf(TEXT("Zone %s has no world to stand in right now"), *Coord.ToString());
	}
	Body->TeleportTo(Ground + FVector(0.0, 0.0, FSVGameData::Get().Player.CapsuleHalfHeightCm + 20.0), Body->GetActorRotation());
	return FString::Printf(TEXT("Moved to zone %s at %s"), *Coord.ToString(), *Body->GetActorLocation().ToCompactString());
}

FString ASVGameMode::AdminGoToCrossing(const FString& Target, const FString& EdgeName, double InsideM)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	const TCHAR E = EdgeName.IsEmpty() ? TEXT('e') : FChar::ToLower(EdgeName[0]);
	const ESVEdge Edge = E == TEXT('n') ? ESVEdge::North : E == TEXT('s') ? ESVEdge::South : E == TEXT('w') ? ESVEdge::West : ESVEdge::East;
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FZoneCoord Coord = Zones ? Zones->ZoneAt(Body->GetActorLocation()) : FZoneCoord();
	const ASVZoneActor* Zone = Zones ? Zones->FindZoneActor(Coord) : nullptr;
	const TSharedPtr<const FSVZoneLayout> Layout = Zone ? Zone->GetLayout() : nullptr;
	if (!Layout.IsValid())
	{
		return TEXT("This zone has no layout");
	}
	const FSVCrossing* Crossing = Layout->Crossings.FindByPredicate([Edge](const FSVCrossing& C) { return C.Edge == Edge; });
	if (!Crossing)
	{
		return TEXT("No crossing on that edge");
	}
	const double S = Layout->SizeM;
	const double C = Crossing->CenterM;
	const FVector2D Local = Edge == ESVEdge::South ? FVector2D(C, InsideM) : Edge == ESVEdge::North ? FVector2D(C, S - InsideM)
		: Edge == ESVEdge::West ? FVector2D(InsideM, C) : FVector2D(S - InsideM, C);
	const double Yaw = Edge == ESVEdge::South ? -90.0 : Edge == ESVEdge::North ? 90.0 : Edge == ESVEdge::West ? 180.0 : 0.0;
	Zones->BuildZoneNow(Coord);
	const FVector At = Zone->GetActorLocation() + FVector(Local.X, Local.Y, Layout->HeightAt(Local.X, Local.Y)) * 100.0;
	Body->TeleportTo(At + FVector(0.0, 0.0, FSVGameData::Get().Player.CapsuleHalfHeightCm + 20.0), FRotator(0.0, Yaw, 0.0));
	if (AController* Controller = Body->GetController())
	{
		Controller->ClientSetRotation(FRotator(0.0, Yaw, 0.0));
	}
	return FString::Printf(TEXT("At the crossing %.0f m along the %s edge of %s, %.0f m inside, facing yaw %.0f"), C, *EdgeName, *Coord.ToString(), InsideM, Yaw);
}

FString ASVGameMode::AdminHitGhost(const FString& Target, double Damage)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	ASVLifeCharacter* Best = nullptr;
	double BestDist = TNumericLimits<double>::Max();
	for (TActorIterator<ASVLifeCharacter> It(GetWorld()); It; ++It)
	{
		if (It->IsGhost() && !It->GetLook().bPlayer)
		{
			const double D = FVector::Dist(It->GetActorLocation(), Body->GetActorLocation());
			if (D < BestDist)
			{
				BestDist = D;
				Best = *It;
			}
		}
	}
	if (!Best)
	{
		return TEXT("No ghost here");
	}
	FSVHit Hit;
	Hit.Damage = Damage;
	Hit.Method = ESVHitMethod::Melee;
	Hit.Location = Best->GetActorLocation();
	Hit.Instigator = Body->GetController();
	Hit.InstigatorKey = Body->GetPlayerKey();
	Hit.Cause = Body->GetCharacterName();
	Best->SVApplyHit(Hit);
	return FString::Printf(TEXT("Hit ghost %s (%.0f m away) for %.0f"), *Best->GetGhostKey(), BestDist / 100.0, Damage);
}

FString ASVGameMode::AdminProbe(const FString& Target, double YawDeg)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	// What the server's copy of the body stands on and would hit walking at YawDeg (diagnostics for the net checks).
	const UCapsuleComponent* Capsule = Body->GetCapsuleComponent();
	const UCharacterMovementComponent* Move = Body->GetCharacterMovement();
	FString Hits;
	if (Capsule)
	{
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(SVAdminProbe), false, Body);
		const FVector From = Body->GetActorLocation() + FVector(0.0, 0.0, 2.0);
		const FVector To = From + FRotator(0.0, YawDeg, 0.0).Vector() * 60.0;
		if (GetWorld()->SweepSingleByChannel(Hit, From, To, FQuat::Identity, Capsule->GetCollisionObjectType(), Capsule->GetCollisionShape(), Q))
		{
			Hits = FString::Printf(TEXT("%s.%s at %.0f cm, impact %s normal %s, start penetrating %s"), Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("?"),
				Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("?"), Hit.Distance, *Hit.ImpactPoint.ToCompactString(), *Hit.ImpactNormal.ToCompactString(),
				Hit.bStartPenetrating ? TEXT("yes") : TEXT("no"));
		}
		else
		{
			Hits = TEXT("clear");
		}
	}
	const UPrimitiveComponent* Base = Body->GetMovementBase();
	return FString::Printf(TEXT("Probe %s: at %s, mode %s, base %s.%s, speed %.0f cm/s; sweep at yaw %.0f: %s"), *Body->GetCharacterName(), *Body->GetActorLocation().ToCompactString(),
		Move ? *Move->GetMovementName() : TEXT("?"), Base && Base->GetOwner() ? *Base->GetOwner()->GetName() : TEXT("none"), Base ? *Base->GetName() : TEXT("none"),
		Body->GetVelocity().Size2D(), YawDeg, *Hits);
}

FString ASVGameMode::AdminSetStat(const FString& Target, FName Stat, double Value)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	if (Body->IsDead())
	{
		return TEXT("That character is dead: respawn first");
	}
	return Body->ServerSetVital(Stat, Value) ? FString::Printf(TEXT("%s = %.1f"), *Stat.ToString(), Value)
		: FString(TEXT("Stats: health, stamina, stability, hunger, thirst"));
}

FString ASVGameMode::AdminGrantAbility(const FString& Target, FName Ability, int32 Rank)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	return Body->ServerGrantAbility(Ability, Rank) ? FString::Printf(TEXT("%s has %s at rank %d"), *Body->GetCharacterName(), *Ability.ToString(), Rank)
		: FString::Printf(TEXT("No ability '%s' in abilities.json"), *Ability.ToString());
}

FString ASVGameMode::AdminSetSkill(const FString& Target, FName Skill, double Value)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	return Body->ServerSetSkill(Skill, Value) ? FString::Printf(TEXT("%s = %.1f"), *Skill.ToString(), Body->GetServerSkills().Get(FSVGameData::Get(), Skill))
		: FString::Printf(TEXT("No skill '%s' in progression.json"), *Skill.ToString());
}

FString ASVGameMode::AdminSetWear(const FString& Target, FName Item, int32 Wear)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	return Body->ServerSetWear(Item, Wear) ? FString::Printf(TEXT("%s wear %d of %d uses"), *Item.ToString(), Wear, FSVGameData::Get().MaxUses(Item)) // base uses
		: FString::Printf(TEXT("Not carrying %s"), *Item.ToString());
}

FString ASVGameMode::AdminHurt(const FString& Target, double Damage)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body || Body->IsDead())
	{
		return Body ? FString(TEXT("Dead")) : Error;
	}
	const double Before = Body->GetVitals().Health;
	FSVHit Hit;
	Hit.Damage = Damage;
	Hit.Cause = TEXT("Hurt by an admin");
	Body->SVApplyHit(Hit);
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVAdminHurt: %s asked %.1f"), *Body->GetPlayerKey(), Damage);
	return FString::Printf(TEXT("Hurt for %.1f (health was about %.1f)"), Damage, Before);
}

FString ASVGameMode::AdminGoToLoot(const FString& Target)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body || Body->IsDead())
	{
		return Body ? FString(TEXT("Dead")) : Error;
	}
	// The nearest loot box nobody has searched, with something in it; the player stands 1 m from it.
	ASVLootContainer* Best = nullptr;
	double BestD = TNumericLimits<double>::Max();
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		const double D = FVector::Dist(It->GetActorLocation(), Body->GetActorLocation());
		if (It->GetObjectKind() == TEXT("loot_box") && It->SearchedBy.IsEmpty() && !It->GetContents().IsEmpty() && D < BestD)
		{
			BestD = D;
			Best = *It;
		}
	}
	if (!Best)
	{
		return TEXT("No unsearched loot box");
	}
	const FVector Spot = Best->GetActorLocation() + FVector(110.0, 0.0, 100.0);
	if (!Body->TeleportTo(Spot, (Best->GetActorLocation() - Spot).Rotation(), false, false) &&
		!Body->TeleportTo(Best->GetActorLocation() + FVector(-110.0, 0.0, 100.0), FRotator::ZeroRotator, false, false))
	{
		return TEXT("No room next to the box");
	}
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVAdminGoToLoot: %s next to %s at %s (%.0f m away before), body now %s"), *Body->GetPlayerKey(), *Best->GetName(), *(Best->GetActorLocation() / 100.0).ToCompactString(), BestD / 100.0, *(Body->GetActorLocation() / 100.0).ToCompactString());
	return FString::Printf(TEXT("Next to %s"), *Best->GetName());
}

FString ASVGameMode::AdminInfo(const FString& Target)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	const FSVCharacterRecord* Record = Body ? FindRecord(Body->GetPlayerKey()) : nullptr;
	if (!Record)
	{
		return Error.IsEmpty() ? TEXT("No record") : Error;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVAttributeSet& A = Body->GetServerAttributes();
	const FSVVitals& V = Body->GetServerVitals();
	FString Attributes;
	for (int32 I = 0; I < Data.Progression.Attributes.Num() && I < A.Values.Num(); ++I)
	{
		Attributes += FString::Printf(TEXT(" %s=%d(+%.2f)"), *Data.Progression.Attributes[I].ToString(), A.Values[I], A.Progress.IsValidIndex(I) ? A.Progress[I] : 0.0);
	}
	FString Items;
	for (const FSVItemStack& S : Body->GetServerInventory().Stacks)
	{
		Items += FString::Printf(TEXT(" %s x%d"), *S.Item.ToString(), S.Count);
	}
	FString Banked;
	for (const FSVItemStack& S : Body->GetServerBank().Stacks)
	{
		Banked += FString::Printf(TEXT(" %s x%d"), *S.Item.ToString(), S.Count);
	}
	return FString::Printf(TEXT("%s (%s): remaining %d, level %d, sum %d\n  health %.1f stamina %.1f stability %.1f hunger %.1f thirst %.1f\n  attributes:%s\n  carried:%s\n  bank:%s"),
		*Record->Name, *Body->GetPlayerKey(), Record->LivesRemaining, A.Level(Data), A.Sum(), V.Health, V.Stamina, V.Stability, V.Hunger, V.Thirst,
		*Attributes, Items.IsEmpty() ? TEXT(" nothing") : *Items, Banked.IsEmpty() ? TEXT(" nothing") : *Banked);
}

namespace
{
	FString StacksText(const FSVInventory& Inventory)
	{
		TArray<FString> Out;
		for (const FSVItemStack& S : Inventory.Stacks)
		{
			Out.Add(S.Wear > 0 ? FString::Printf(TEXT("%s x%d/%d wear %d"), *S.Item.ToString(), S.Count, S.Loaded, S.Wear) : FString::Printf(TEXT("%s x%d/%d"), *S.Item.ToString(), S.Count, S.Loaded));
		}
		Out.Sort();
		return FString::Join(Out, TEXT(","));
	}
}

FString ASVGameMode::AdminSnapshot(const FString& Tag)
{
	UWorld* World = GetWorld();
	SaveAll(); // includes the Build save
	if (USVLootSubsystem* Loot = World->GetSubsystem<USVLootSubsystem>()) { Loot->Save(); }
	USVZoneManagerSubsystem* Zones = World->GetSubsystem<USVZoneManagerSubsystem>();
	if (Zones && Zones->IsServerRunning()) { Zones->SaveNow(); }
	if (USVLifeSubsystem* Life = World->GetSubsystem<USVLifeSubsystem>(); Life && Life->IsRunning()) { Life->SaveNow(); }

	int32 Lines = 0;
	auto Line = [&](const FString& Text) { ++Lines; UE_LOG(LogSolarVoidNet, Display, TEXT("SVSnap: %s %s"), *Tag, *Text); };
	Line(FString::Printf(TEXT("time utc=%lld"), FDateTime::UtcNow().GetTicks()));
	if (Zones && Zones->IsServerRunning())
	{
		TArray<FZoneCoord> Coords;
		Zones->GetLifecycle().GetZones().GetKeys(Coords);
		Coords.Sort([](const FZoneCoord& L, const FZoneCoord& R) { return L.Y != R.Y ? L.Y < R.Y : L.X < R.X; });
		for (const FZoneCoord& C : Coords)
		{
			const FSVZoneRuntimeState& Z = Zones->GetLifecycle().GetZones()[C];
			Line(FString::Printf(TEXT("zone %d,%d gen=%d state=%s collapse=%lld rebuild=%lld"), C.X, C.Y, Z.Generation,
				SolarVoid::ZoneClock::StateName(Z.State), Z.CollapseUtc.GetTicks(), Z.RebuildUtc.GetTicks()));
		}
	}
	TArray<FString> Names;
	Accounts.GetKeys(Names);
	Names.Sort();
	for (const FString& Name : Names)
	{
		const FSVAccount& Account = Accounts[Name];
		for (const FSVCharacterRecord& R : Account.Characters)
		{
			Line(FString::Printf(TEXT("char %s lives=%d alignment=%.1f citizens=%d players=%d deaths=%d level=%d equipped=%s carried=[%s] bank=[%s]"),
				*KeyOf(Account, R), R.LivesRemaining, R.Alignment, R.CitizensKilled, R.PlayersKilled, R.Deaths, R.Level(FSVGameData::Get()),
				*R.Equipped.ToString(), *StacksText(R.Inventory), *StacksText(R.Bank)));
		}
	}
	for (const FSVPvpFlag& F : Pvp.GetFlags())
	{
		Line(FString::Printf(TEXT("flag %s->%s combat=%d left=%.1f"), *F.Attacker, *F.Target, F.bCombatActive ? 1 : 0, F.SecondsRemaining));
	}
	for (const FSVGroup& G : Groups.GetGroups())
	{
		Line(FString::Printf(TEXT("group %s"), *FString::Join(G.Members, TEXT(","))));
	}
	// M5: built pieces, broken generated cells and plots must survive restarts too.
	if (const USVBuildSubsystem* Build = World->GetSubsystem<USVBuildSubsystem>(); Build && Build->IsRunning())
	{
		for (const FString& L : Build->SnapshotLines())
		{
			Line(L);
		}
	}
	return FString::Printf(TEXT("Saved everything; snapshot \"%s\" logged (%d lines)"), *Tag, Lines);
}

FString ASVGameMode::AdminShutdown(double Seconds)
{
	FTimerHandle Handle;
	GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		const FString Result = AdminSnapshot(TEXT("shutdown"));
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVShutdown: %s; exiting"), *Result);
		GLog->Flush();
		RequestEngineExit(TEXT("sv.Admin.Shutdown"));
	}), FMath::Max(0.1, Seconds), false);
	return FString::Printf(TEXT("Saving and shutting down in %.1f s"), Seconds);
}

FString ASVGameMode::AdminResetZoneOf(const FString& Target)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Body || !Zones)
	{
		return Error.IsEmpty() ? TEXT("No zone server") : Error;
	}
	return Zones->DebugSetCollapseIn(Zones->ZoneAt(Body->GetActorLocation()), 1.0);
}

namespace
{
	ASVGameMode* ModeFor(UWorld* World, FOutputDevice& Ar)
	{
		ASVGameMode* Mode = World ? World->GetAuthGameMode<ASVGameMode>() : nullptr;
		if (!Mode)
		{
			Ar.Log(TEXT("Run on the server (or 'SVAdmin <command>' from a client)."));
		}
		return Mode;
	}

	FString Arg(const TArray<FString>& Args, int32 Index, const TCHAR* Default = TEXT(""))
	{
		return Args.IsValidIndex(Index) ? Args[Index] : FString(Default);
	}

	using FHandler = TFunction<FString(ASVGameMode&, const TArray<FString>&)>;

	FAutoConsoleCommandWithWorldArgsAndOutputDevice* MakeCommand(const TCHAR* Name, const TCHAR* Help, int32 MinArgs, FHandler Handler)
	{
		const FString Usage = Help;
		return new FAutoConsoleCommandWithWorldArgsAndOutputDevice(Name, Help,
			FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([MinArgs, Handler, Usage](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
			{
				ASVGameMode* Mode = ModeFor(World, Ar);
				if (!Mode)
				{
					return;
				}
				if (Args.Num() < MinArgs)
				{
					Ar.Log(Usage);
					return;
				}
				const FString Reply = Handler(*Mode, Args);
				UE_LOG(LogSolarVoidNet, Display, TEXT("SVAdmin: %s"), *Reply);
				Ar.Log(Reply);
			}));
	}

	struct FAdminCommands
	{
		TArray<TUniquePtr<FAutoConsoleCommandWithWorldArgsAndOutputDevice>> Commands;

		FAdminCommands()
		{
			auto Add = [this](const TCHAR* Name, const TCHAR* Help, int32 MinArgs, FHandler Handler) { Commands.Emplace(MakeCommand(Name, Help, MinArgs, MoveTemp(Handler))); };
			Add(TEXT("sv.Admin.List"), TEXT("sv.Admin.List: connected players, their characters, remaining lives and levels."), 0,
				[](ASVGameMode& M, const TArray<FString>&) { return M.AdminList(); });
			Add(TEXT("sv.Admin.GrantCharacter"), TEXT("sv.Admin.GrantCharacter <me|player|account> [name]: give the account one more character slot with a new character (99 remaining)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminGrantCharacter(A[0], FString::Join(TArray<FString>(A.GetData() + 1, A.Num() - 1), TEXT(" "))); });
			Add(TEXT("sv.Admin.SetLives"), TEXT("sv.Admin.SetLives <me|player> <remaining 0-99>"), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSetLives(A[0], FCString::Atoi(*A[1])); });
			Add(TEXT("sv.Admin.SetAttribute"), TEXT("sv.Admin.SetAttribute <me|player> <attribute> <value>"), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSetAttribute(A[0], FName(*A[1]), FCString::Atoi(*A[2])); });
			Add(TEXT("sv.Admin.Give"), TEXT("sv.Admin.Give <me|player> <item> [count]"), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminGive(A[0], FName(*A[1]), FCString::Atoi(*Arg(A, 2, TEXT("1")))); });
			Add(TEXT("sv.Admin.Kill"), TEXT("sv.Admin.Kill <me|player> [collapse]: kill the character (collapse: carried items are destroyed)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminKill(A[0], Arg(A, 1).Equals(TEXT("collapse"), ESearchCase::IgnoreCase)); });
			Add(TEXT("sv.Admin.Teleport"), TEXT("sv.Admin.Teleport <me|player> <x> <y>: move to ground near the centre of zone (x, y)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminTeleport(A[0], FZoneCoord(FCString::Atoi(*A[1]), FCString::Atoi(*A[2]))); });
			Add(TEXT("sv.Admin.GoToCrossing"), TEXT("sv.Admin.GoToCrossing <me|player> <n|s|e|w> [inside_m=10]: stand just inside a border crossing of this zone, facing out (test)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminGoToCrossing(A[0], A[1], FCString::Atod(*Arg(A, 2, TEXT("10")))); });
			Add(TEXT("sv.Admin.Probe"), TEXT("sv.Admin.Probe <me|player> [yaw=0]: where the server has the body, what it stands on and what it would hit walking at yaw (test)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminProbe(A[0], FCString::Atod(*Arg(A, 1, TEXT("0")))); });
			Add(TEXT("sv.Admin.HitGhost"), TEXT("sv.Admin.HitGhost <me|player> [damage=25]: hit the nearest ghost from another Region; its server applies it (test)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminHitGhost(A[0], FCString::Atod(*Arg(A, 1, TEXT("25")))); });
			Add(TEXT("sv.Admin.SetStat"), TEXT("sv.Admin.SetStat <me|player> <health|stamina|stability|hunger|thirst> <value>"), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSetStat(A[0], FName(*A[1]), FCString::Atod(*A[2])); });
			Add(TEXT("sv.Admin.GrantAbility"), TEXT("sv.Admin.GrantAbility <me|player> <ability> [rank]: give an ability (a new slot) at a rank (test)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminGrantAbility(A[0], FName(*A[1]), FCString::Atoi(*Arg(A, 2, TEXT("1")))); });
			Add(TEXT("sv.Admin.SetSkill"), TEXT("sv.Admin.SetSkill <me|player> <skill> <value>"), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSetSkill(A[0], FName(*A[1]), FCString::Atod(*A[2])); });
			Add(TEXT("sv.Admin.SetWear"), TEXT("sv.Admin.SetWear <me|player> <item> <uses had>: wear a carried weapon (test)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSetWear(A[0], FName(*A[1]), FCString::Atoi(*A[2])); });
			Add(TEXT("sv.Admin.Hurt"), TEXT("sv.Admin.Hurt <me|player> <damage>: a hit of this much damage (test)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminHurt(A[0], FCString::Atod(*A[1])); });
			Add(TEXT("sv.Admin.SpawnVehicle"), TEXT("sv.Admin.SpawnVehicle <me|player> <car|sturdy_car|motorbike> [fuel L] [health fraction]: a vehicle 5 m in front (test)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSpawnVehicle(A[0], FName(*A[1]), A.Num() > 2 ? FCString::Atod(*A[2]) : 20.0, A.Num() > 3 ? FCString::Atod(*A[3]) : 1.0); });
			Add(TEXT("sv.Admin.Vehicle"), TEXT("sv.Admin.Vehicle <me|player> <fuel|health|plates> <value>: change the vehicle the player sits in or stands by (test)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminVehicle(A[0], A[1], FCString::Atod(*A[2])); });
			Add(TEXT("sv.Admin.HitVehicle"), TEXT("sv.Admin.HitVehicle <me|player> <damage> <echo stage>: an Echo strikes the player in a vehicle, or the vehicle beside them (test)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminHitVehicle(A[0], FCString::Atod(*A[1]), FCString::Atoi(*A[2])); });
			Add(TEXT("sv.Admin.SetLoaded"), TEXT("sv.Admin.SetLoaded <me|player> <item> <value>: fuel in a carried can or battery seconds in a drone (test)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSetLoaded(A[0], FName(*A[1]), FCString::Atoi(*A[2])); });
			Add(TEXT("sv.Admin.HitDrone"), TEXT("sv.Admin.HitDrone <me|player> <damage>: shoot the player's flying drone (test)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminHitDrone(A[0], FCString::Atod(*A[1])); });
			Add(TEXT("sv.Admin.GoToFuelStation"), TEXT("sv.Admin.GoToFuelStation <me|player>: stand at the nearest gas station (test)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminGoToFuelStation(A[0]); });
			Add(TEXT("sv.Vehicle.Info"), TEXT("sv.Vehicle.Info: vehicles and gas stations in the world."), 0,
				[](ASVGameMode& M, const TArray<FString>&) { return M.VehicleInfo(); });
			Add(TEXT("sv.Vehicle.ReloadFromSave"), TEXT("sv.Vehicle.ReloadFromSave: save, remove and restore every vehicle (what a restart does; test)."), 0,
				[](ASVGameMode& M, const TArray<FString>&) { return M.VehicleReload(); });
			Add(TEXT("sv.Survivor.Make"), TEXT("sv.Survivor.Make <me|player> <forward_m> <survivor|person> [item[:count],...|none] [still_s=60]: a person in front of the player carrying the items, standing still still_s seconds (test)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminMakeSurvivor(A[0], FCString::Atod(*A[1]), !A[2].Equals(TEXT("person"), ESearchCase::IgnoreCase), Arg(A, 3), FCString::Atod(*Arg(A, 4, TEXT("60")))); });
			Add(TEXT("sv.Survivor.Info"), TEXT("sv.Survivor.Info <me|player>: the player's recruits and the people within 30 m, with survivor counters."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSurvivorInfo(A[0]); });
			Add(TEXT("sv.Admin.GoToLoot"), TEXT("sv.Admin.GoToLoot <me|player>: stand next to the nearest unsearched loot box (test)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminGoToLoot(A[0]); });
			Add(TEXT("sv.Admin.Info"), TEXT("sv.Admin.Info <me|player>: stats, attributes, carried items and bank."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminInfo(A[0]); });
			Add(TEXT("sv.Admin.ResetZoneOf"), TEXT("sv.Admin.ResetZoneOf <me|player>: collapse the zone the player stands in after 1 s."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminResetZoneOf(A[0]); });
			Add(TEXT("sv.Admin.Snapshot"), TEXT("sv.Admin.Snapshot [tag]: save everything now and log the saved state (SVSnap lines)."), 0,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSnapshot(A.Num() > 0 ? A[0] : FString(TEXT("admin"))); });
			Add(TEXT("sv.Admin.Shutdown"), TEXT("sv.Admin.Shutdown [seconds]: save everything, log a snapshot and exit cleanly."), 0,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminShutdown(A.Num() > 0 ? FCString::Atod(*A[0]) : 1.0); });
			Add(TEXT("sv.Admin.Save"), TEXT("sv.Admin.Save: save every character and the loot now."), 0,
				[](ASVGameMode& M, const TArray<FString>&)
				{
					M.SaveAll();
					if (USVLootSubsystem* Loot = M.GetWorld()->GetSubsystem<USVLootSubsystem>())
					{
						Loot->Save();
					}
					return FString(TEXT("Saved"));
				});
			Add(TEXT("sv.Admin.SetAlignment"), TEXT("sv.Admin.SetAlignment <me|player> <value>: set alignment (alignment.json min..max)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminSetAlignment(A[0], FCString::Atod(*A[1])); });
			Add(TEXT("sv.Admin.Place"), TEXT("sv.Admin.Place <me|player> <piece> [forward_m] [once]: place a building.json piece in front of the player, free, without plot or reach rules."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminPlace(A[0], FName(*A[1]), FCString::Atod(*Arg(A, 2, TEXT("4"))), Arg(A, 3).Equals(TEXT("once"), ESearchCase::IgnoreCase)); });
			Add(TEXT("sv.Admin.BuildBox"), TEXT("sv.Admin.BuildBox <me|player> <material> <storeys> [width_tiles] [forward_m] [roof,chests,open_east]: build a box of pieces in front of the player (test)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminBuildBox(A[0], FName(*A[1]), FCString::Atoi(*A[2]), FCString::Atoi(*Arg(A, 3, TEXT("1"))), FCString::Atod(*Arg(A, 4, TEXT("8"))), Arg(A, 5)); });
			Add(TEXT("sv.Admin.FillChests"), TEXT("sv.Admin.FillChests <me|player> <item> <count> [radius_m]: fill every chest near the player (test)."), 3,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminFillChests(A[0], FName(*A[1]), FCString::Atoi(*A[2]), FCString::Atod(*Arg(A, 3, TEXT("30")))); });
			Add(TEXT("sv.Admin.DropAt"), TEXT("sv.Admin.DropAt <me|player> <forward_m> <item> <count>: drop a loose pile in front of the player (test)."), 4,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminDropAt(A[0], FCString::Atod(*A[1]), FName(*A[2]), FCString::Atoi(*A[3])); });
			Add(TEXT("sv.Admin.BlastBuilding"), TEXT("sv.Admin.BlastBuilding <me|player> [passes]: charges at the ground floor of the nearest generated building (test)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminBlastBuilding(A[0], FCString::Atoi(*Arg(A, 1, TEXT("1")))); });
			Add(TEXT("sv.Admin.GoToPlot"), TEXT("sv.Admin.GoToPlot <me|player> [offset_x_m]: move to the first clear plot of this Anchor, counted from its east edge (test)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminGoToPlot(A[0], FCString::Atod(*Arg(A, 1, TEXT("0")))); });
			Add(TEXT("sv.Admin.BuildRing"), TEXT("sv.Admin.BuildRing <me|player> [core]: a closed ring of chests and a Bank (and the plot's Core on its east side) around the player (test)."), 1,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminBuildRing(A[0], Arg(A, 1).Equals(TEXT("core"), ESearchCase::IgnoreCase)); });
			Add(TEXT("sv.Admin.BlastSetup"), TEXT("sv.Admin.BlastSetup <me|player> <other player>: around the player's charge, a wall, the other player, an Echo and a person in the open and an Echo behind the wall (test)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminBlastSetup(A[0], A[1]); });
			Add(TEXT("sv.Admin.BreakPiece"), TEXT("sv.Admin.BreakPiece <me|player> <piece> [any]: the nearest such piece within 30 m (any: anywhere in the player's zone) breaks as if Echoes broke it (test)."), 2,
				[](ASVGameMode& M, const TArray<FString>& A) { return M.AdminBreakPiece(A[0], FName(*A[1]), A.Num() > 2 && A[2].Equals(TEXT("any"), ESearchCase::IgnoreCase)); });
			Add(TEXT("sv.Build.Info"), TEXT("sv.Build.Info: building and destruction counters and zones with structures (GAME_SPEC 9)."), 0,
				[](ASVGameMode& M, const TArray<FString>&) { return M.AdminBuildInfo(); });
			Add(TEXT("sv.Pvp.Info"), TEXT("sv.Pvp.Info: PvP flags, fights and counts (GAME_SPEC 10.1)."), 0,
				[](ASVGameMode& M, const TArray<FString>&) { return M.PvpInfo(); });
			Add(TEXT("sv.Group.Info"), TEXT("sv.Group.Info: groups and their members."), 0,
				[](ASVGameMode& M, const TArray<FString>&) { return M.GroupInfo(); });
			Add(TEXT("sv.Loot.Info"), TEXT("sv.Loot.Info: loot boxes, bodies, Catalyst drops and banks in the world."), 0,
				[](ASVGameMode& M, const TArray<FString>&)
				{
					const USVLootSubsystem* Loot = M.GetWorld()->GetSubsystem<USVLootSubsystem>();
					return Loot ? Loot->DebugInfo() : FString(TEXT("No loot subsystem"));
				});
		}
	};
	FAdminCommands GAdminCommands;
}
