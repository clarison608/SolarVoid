// M4: PvP and Anchor flags (GAME_SPEC 10, 10.1), alignment (owner ruling), groups and shared markers.
#include "SVGameMode.h"

#include "SVCueSubsystem.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVLifeSubsystem.h"
#include "SVPlayerState.h"
#include "SVSaveFile.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	FString Minutes(double Seconds)
	{
		return Seconds >= 90.0 ? FString::Printf(TEXT("%.0f min"), Seconds / 60.0) : FString::Printf(TEXT("%.0f s"), FMath::Max(0.0, Seconds));
	}
}

bool ASVGameMode::IsInAnchor(const FVector& Location) const
{
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FSVZoneRuntimeState* State = (Zones && Zones->IsServerRunning()) ? Zones->GetZoneState(Zones->ZoneAt(Location)) : nullptr;
	return State && State->bPermanent;
}

bool ASVGameMode::IsOnline(const FString& Key) const
{
	return FindController(Key) != nullptr;
}

FString ASVGameMode::NameOf(const FString& Key) const
{
	const FSVCharacterRecord* Record = const_cast<ASVGameMode*>(this)->FindRecord(Key);
	return Record ? Record->Name : Key;
}

FString ASVGameMode::KeyByName(const FString& Name) const
{
	for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
	{
		const AController* C = Pair.Key.Get();
		const ASVPlayerState* PS = C ? C->GetPlayerState<ASVPlayerState>() : nullptr;
		if (PS && !PS->CharacterKey.IsEmpty() && NameOf(PS->CharacterKey).Equals(Name.TrimStartAndEnd(), ESearchCase::IgnoreCase))
		{
			return PS->CharacterKey;
		}
	}
	return FString();
}

void ASVGameMode::Notify(const FString& Key, const FString& Text, bool bAlert, bool bUrgent)
{
	ASVCharacter* Body = FindBody(Key);
	if (!Body || !Body->GetController())
	{
		return;
	}
	if (bAlert)
	{
		Body->ClientAlert(Text, bUrgent);
	}
	else
	{
		Body->ClientNotice(Text);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// PvP

bool ASVGameMode::HandlePlayerHit(ASVCharacter& Attacker, ASVCharacter& Victim, bool bDirectHit)
{
	const FSVGameData& Data = FSVGameData::Get();
	const FString A = Attacker.GetPlayerKey();
	const FString B = Victim.GetPlayerKey();
	// Approved assumption: the Anchor rules apply if either player stands in an Anchor.
	const bool bInAnchor = IsInAnchor(Attacker.GetActorLocation()) || IsInAnchor(Victim.GetActorLocation());
	const ESVPvpOutcome Outcome = Pvp.ResolveHit(Data, A, B, bInAnchor, bDirectHit);
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVPvpHit: %s -> %s %s anchor=%d direct=%d"), *A, *B, SolarVoid::Pvp::OutcomeName(Outcome), bInAnchor ? 1 : 0, bDirectHit ? 1 : 0);
	switch (Outcome)
	{
	case ESVPvpOutcome::Damage:
		++Stats.PvpHitsDamage;
		return true;
	case ESVPvpOutcome::Flagged:
	{
		++Stats.PvpHitsFlagged;
		const double Seconds = SolarVoid::Pvp::FlagSeconds(Data);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVPvp: %s attacked %s in an Anchor: no damage; flagged for %.0f s"), *A, *B, Seconds);
		Notify(A, FString::Printf(TEXT("No damage inside the Anchor. %s may fight back for %s."), *NameOf(B), *Minutes(Seconds)), true);
		Notify(B, FString::Printf(TEXT("%s attacked you. Hit them back to start a fight (%s left)."), *NameOf(A), *Minutes(Seconds)), true, true);
		return false;
	}
	case ESVPvpOutcome::CombatStarted:
		++Stats.PvpCombatsStarted;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVPvp: %s answered %s: PvP ON between them"), *A, *B);
		// GAME_SPEC 10.1: tell both, clearly, the moment PvP turns on.
		Notify(A, FString::Printf(TEXT("PvP ON with %s"), *NameOf(B)), true, true);
		Notify(B, FString::Printf(TEXT("PvP ON with %s"), *NameOf(A)), true, true);
		// ... and by sound (M6.8), heard only by the two of them.
		for (const FString* Key : { &A, &B })
		{
			if (ASVCharacter* Body = FindBody(*Key))
			{
				USVCueSubsystem::SendTo(Body->GetController(), SolarVoid::Cues::PvpOn, Body->GetActorLocation());
			}
		}
		return false;
	case ESVPvpOutcome::Ignored:
		++Stats.PvpHitsIgnored;
		return false;
	}
	return false;
}

void ASVGameMode::HandlePvpDeath(const FString& VictimKey, double VictimAlignment, const FString& KillerKey)
{
	const FSVGameData& Data = FSVGameData::Get();
	if (!KillerKey.IsEmpty() && KillerKey != VictimKey)
	{
		const FString FirstShooter = Pvp.FirstShooter(KillerKey, VictimKey);
		const double Delta = Pvp.PlayerKillAlignment(Data, KillerKey, VictimKey, VictimAlignment);
		const TCHAR* Why = Data.Alignment.IsHostile(VictimAlignment) ? TEXT("killed a Hostile player")
			: (FirstShooter == VictimKey ? TEXT("killed a player in self-defence") : TEXT("killed a player after shooting first"));
		++Stats.PlayerKills;
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVPlayerKill: %s killed %s: %s (first shot: %s), alignment %+.0f"), *KillerKey, *VictimKey, Why,
			FirstShooter.IsEmpty() ? TEXT("none recorded") : *FirstShooter, Delta);
		if (ASVCharacter* Killer = FindBody(KillerKey))
		{
			Killer->ServerCountKill(true);
			Killer->ServerAddAlignment(Delta, Why);
		}
	}
	const int32 FlagsBefore = Pvp.FlagsOf(VictimKey).Num();
	for (const FSVPvpFlag& F : Pvp.FlagsOf(VictimKey))
	{
		const FString& Other = F.Attacker == VictimKey ? F.Target : F.Attacker;
		Notify(Other, FString::Printf(TEXT("%s died: PvP flag ended"), *NameOf(VictimKey)), false);
	}
	Pvp.OnDeath(VictimKey);
	if (FlagsBefore > 0)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVPvp: %s died; %d flag(s) ended"), *VictimKey, FlagsBefore);
	}
}

void ASVGameMode::HandlePersonKilled(const FSVPersonKill& Kill)
{
	if (Kill.KillerKey.IsEmpty())
	{
		return;
	}
	++Stats.CitizenKills;
	if (ASVCharacter* Killer = FindBody(Kill.KillerKey))
	{
		Killer->ServerCountKill(false);
		Killer->ServerAddAlignment(FSVGameData::Get().Alignment.CitizenKill, TEXT("killed a citizen"));
	}
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVCitizenKill: %s killed a citizen at %s"), *Kill.KillerKey, *Kill.Location.ToCompactString());
}

// ---------------------------------------------------------------------------------------------------------------------
// Groups and markers

void ASVGameMode::HandleGroupRequest(ASVCharacter& Body, ESVGroupOp Op, const FString& Arg, ASVCharacter* Target)
{
	const FSVGameData& Data = FSVGameData::Get();
	const FString Me = Body.GetPlayerKey();
	FString Other = Target ? Target->GetPlayerKey() : KeyByName(Arg);
	ESVGroupResult Result = ESVGroupResult::NotFound;
	switch (Op)
	{
	case ESVGroupOp::Invite:
		if (!Other.IsEmpty())
		{
			Result = Groups.Invite(Data, Me, Other);
		}
		if (Result == ESVGroupResult::Ok)
		{
			Notify(Me, FString::Printf(TEXT("Invited %s"), *NameOf(Other)), false);
			Notify(Other, FString::Printf(TEXT("%s invites you to a group: press Y to accept"), *NameOf(Me)), true);
		}
		break;
	case ESVGroupOp::Accept:
		if (Other.IsEmpty() && Arg.IsEmpty())
		{
			const TArray<FSVGroupInvite> Invites = Groups.InvitesTo(Me);
			Other = Invites.IsEmpty() ? FString() : Invites.Last().From;
		}
		Result = Other.IsEmpty() ? ESVGroupResult::NoInvite : Groups.Accept(Data, Me, Other);
		if (Result == ESVGroupResult::Ok)
		{
			const FSVGroup* G = Groups.GroupOf(Me);
			if (G && G->Members.Num() == 2)
			{
				++Stats.GroupsFormed;
			}
			for (const FString& M : G ? G->Members : TArray<FString>())
			{
				Notify(M, FString::Printf(TEXT("%s joined the group"), *NameOf(Me)), false);
			}
		}
		break;
	case ESVGroupOp::Leave:
	{
		const FSVGroup* G = Groups.GroupOf(Me);
		const TArray<FString> Members = G ? G->Members : TArray<FString>();
		Result = Groups.Leave(Me);
		for (const FString& M : Members)
		{
			Notify(M, FString::Printf(TEXT("%s left the group"), *NameOf(Me)), false);
		}
		break;
	}
	case ESVGroupOp::Kick:
	{
		const FSVGroup* G = Groups.GroupOf(Me);
		// Kick names a member, who may be offline: look among the group, not only online players.
		if (G && Other.IsEmpty())
		{
			for (const FString& M : G->Members)
			{
				if (NameOf(M).Equals(Arg.TrimStartAndEnd(), ESearchCase::IgnoreCase)) { Other = M; }
			}
		}
		const TArray<FString> Members = G ? G->Members : TArray<FString>();
		Result = Other.IsEmpty() ? ESVGroupResult::NotFound : Groups.Kick(Me, Other);
		if (Result == ESVGroupResult::Ok)
		{
			for (const FString& M : Members)
			{
				Notify(M, FString::Printf(TEXT("%s was removed from the group"), *NameOf(Other)), false);
			}
		}
		break;
	}
	}
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVGroup: %s %s %s: %s"), *Me, *UEnum::GetValueAsString(Op), Other.IsEmpty() ? *Arg : *Other, FSVGroupState::ResultText(Result));
	if (Result != ESVGroupResult::Ok)
	{
		Notify(Me, FString::Printf(TEXT("Group: %s"), FSVGroupState::ResultText(Result)), false);
	}
	else
	{
		SaveSocial();
	}
	PushSocial();
}

void ASVGameMode::HandleMarker(ASVCharacter& Body, const FVector& Location)
{
	Groups.PlaceMarker(FSVGameData::Get(), Body.GetPlayerKey(), Location);
	++Stats.MarkersPlaced;
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVMarker: %s placed a marker at %s"), *Body.GetPlayerKey(), *Location.ToCompactString());
	PushSocial();
}

// ---------------------------------------------------------------------------------------------------------------------
// Ticking, the HUD feed and saving

void ASVGameMode::TickSocial(double DeltaSeconds)
{
	if (DeltaSeconds <= 0.0)
	{
		return;
	}
	const TArray<FSVPvpFlag> Before = Pvp.GetFlags();
	Pvp.Tick(FSVGameData::Get(), DeltaSeconds, [this](const FString& Key) { return IsOnline(Key); });
	for (const FSVPvpFlag& F : Before)
	{
		if (!Pvp.FindFlag(F.Attacker, F.Target))
		{
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVPvp: flag %s -> %s ended (time)%s"), *F.Attacker, *F.Target, F.bCombatActive ? TEXT(", fight over") : TEXT(""));
			Notify(F.Attacker, FString::Printf(TEXT("PvP flag with %s ended"), *NameOf(F.Target)), false);
			Notify(F.Target, FString::Printf(TEXT("PvP flag with %s ended"), *NameOf(F.Attacker)), false);
		}
	}
	Groups.Tick(DeltaSeconds);
}

void ASVGameMode::PushSocial()
{
	for (const TPair<TWeakObjectPtr<AController>, FSession>& Pair : Sessions)
	{
		const AController* C = Pair.Key.Get();
		ASVCharacter* Body = C ? Cast<ASVCharacter>(C->GetPawn()) : nullptr;
		if (!Body || !Body->IsLoaded())
		{
			continue;
		}
		const FString Me = Body->GetPlayerKey();
		TArray<FSVNetPvpFlag> Flags;
		for (const FSVPvpFlag& F : Pvp.FlagsOf(Me))
		{
			FSVNetPvpFlag& N = Flags.AddDefaulted_GetRef();
			N.bOutgoing = F.Attacker == Me;
			N.Other = NameOf(N.bOutgoing ? F.Target : F.Attacker);
			N.bCombat = F.bCombatActive;
			N.SecondsLeft = float(FMath::Max(0.0, F.SecondsRemaining));
		}
		TArray<FSVNetGroupMember> Members;
		if (const FSVGroup* G = Groups.GroupOf(Me))
		{
			for (const FString& M : G->Members)
			{
				FSVNetGroupMember& N = Members.AddDefaulted_GetRef();
				N.Name = NameOf(M);
				N.bLeader = M == G->Leader();
				const ASVCharacter* Other = FindBody(M);
				N.bOnline = IsOnline(M);
				if (Other && Other->IsLoaded())
				{
					N.Location = Other->GetActorLocation();
					const FSVVitals& V = Other->GetServerVitals();
					const double Max = SolarVoid::PlayerRules::MaxHealth(FSVGameData::Get(), Other->GetServerAttributes(), V.Stability);
					N.HealthFraction = Max > 0.0 ? float(FMath::Clamp(V.Health / Max, 0.0, 1.0)) : 0.0f;
				}
			}
		}
		TArray<FSVNetMarker> Markers;
		for (const FSVGroupMarker& M : Groups.MarkersFor(Me))
		{
			FSVNetMarker& N = Markers.AddDefaulted_GetRef();
			N.Owner = NameOf(M.Owner);
			N.Location = M.Location;
			N.SecondsLeft = float(M.SecondsLeft);
		}
		TArray<FString> Invites;
		for (const FSVGroupInvite& I : Groups.InvitesTo(Me))
		{
			Invites.Add(NameOf(I.From));
		}
		Body->ServerSetSocial(MoveTemp(Flags), MoveTemp(Members), MoveTemp(Markers), MoveTemp(Invites));
	}
}

FString ASVGameMode::SocialSavePath() const
{
	// Next to the zone save (so test runs with -SVZoneSave= keep their own), else in Saved/SolarVoid.
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const FString ZonePath = Zones ? Zones->GetSavePath() : FString();
	return ZonePath.IsEmpty() ? FPaths::ProjectSavedDir() / TEXT("SolarVoid/social.json")
		: FPaths::GetPath(ZonePath) / FPaths::GetBaseFilename(ZonePath) + TEXT("_social.json");
}

void ASVGameMode::SaveSocial() const
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);
	Root->SetObjectField(TEXT("pvp"), Pvp.ToJson());
	Root->SetObjectField(TEXT("groups"), Groups.ToJson());
	FString Error;
	if (!SolarVoid::SaveFile::Write(SocialSavePath(), Root, Error))
	{
		UE_LOG(LogSolarVoidNet, Error, TEXT("SVSave: PvP flags and groups not saved: %s"), *Error);
	}
}

void ASVGameMode::LoadSocial()
{
	if (FParse::Param(FCommandLine::Get(), TEXT("SVZoneFresh")))
	{
		return; // a fresh world starts without flags or groups
	}
	const FString Path = SocialSavePath();
	TSharedPtr<FJsonObject> Root;
	FString Error;
	FString Aside;
	const SolarVoid::SaveFile::EReadResult Read = SolarVoid::SaveFile::Read(Path, Root, Error, &Aside);
	if (Read == SolarVoid::SaveFile::EReadResult::Missing)
	{
		return;
	}
	const TSharedPtr<FJsonObject>* PvpJson = nullptr;
	const TSharedPtr<FJsonObject>* GroupJson = nullptr;
	if (Read == SolarVoid::SaveFile::EReadResult::Bad || SolarVoid::SaveFile::VersionOf(*Root) != 1
		|| !Root->TryGetObjectField(TEXT("pvp"), PvpJson) || !Root->TryGetObjectField(TEXT("groups"), GroupJson)
		|| !Pvp.FromJson(**PvpJson, Error) || !Groups.FromJson(**GroupJson, Error))
	{
		if (Read == SolarVoid::SaveFile::EReadResult::Ok)
		{
			Aside = SolarVoid::SaveFile::MoveAside(Path);
		}
		Pvp = FSVPvpState();
		Groups = FSVGroupState();
		UE_LOG(LogSolarVoidNet, Error, TEXT("SVSave: could not load %s (%s); moved aside to %s"), *Path, *Error, *Aside);
		return;
	}
	UE_LOG(LogSolarVoidNet, Display, TEXT("SVSave: loaded %d PvP flag(s) and %d group(s) from %s"), Pvp.GetFlags().Num(), Groups.GetGroups().Num(), *Path);
}

// ---------------------------------------------------------------------------------------------------------------------
// Admin and debug

FString ASVGameMode::AdminSetAlignment(const FString& Target, double Value)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	Body->ServerAddAlignment(Value - Body->GetServerAlignment(), TEXT("admin"));
	return FString::Printf(TEXT("%s alignment = %.0f (%s)"), *NameOf(Body->GetPlayerKey()), Body->GetServerAlignment(), *Body->GetAlignmentTierName());
}

FString ASVGameMode::PvpInfo() const
{
	FString Out = FString::Printf(TEXT("PvP: %d flag(s), %d first-shot record(s); hits damage=%d flagged=%d combats=%d ignored=%d; player kills %d, citizen kills %d"),
		Pvp.GetFlags().Num(), Pvp.NumFirstShots(), Stats.PvpHitsDamage, Stats.PvpHitsFlagged, Stats.PvpCombatsStarted, Stats.PvpHitsIgnored, Stats.PlayerKills, Stats.CitizenKills);
	for (const FSVPvpFlag& F : Pvp.GetFlags())
	{
		Out += FString::Printf(TEXT("\n  %s -> %s: %.0f s left%s"), *NameOf(F.Attacker), *NameOf(F.Target), F.SecondsRemaining, F.bCombatActive ? TEXT(", FIGHT ON") : TEXT(""));
	}
	return Out;
}

FString ASVGameMode::GroupInfo() const
{
	FString Out = FString::Printf(TEXT("Groups: %d; formed %d; markers placed %d"), Groups.GetGroups().Num(), Stats.GroupsFormed, Stats.MarkersPlaced);
	for (const FSVGroup& G : Groups.GetGroups())
	{
		TArray<FString> Names;
		for (const FString& M : G.Members) { Names.Add(NameOf(M)); }
		Out += FString::Printf(TEXT("\n  group %d: %s"), G.Id, *FString::Join(Names, TEXT(", ")));
	}
	return Out;
}
