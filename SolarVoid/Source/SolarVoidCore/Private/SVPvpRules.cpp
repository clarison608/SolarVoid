#include "SVPvpRules.h"

#include "Dom/JsonObject.h"
#include "SVGameData.h"

namespace SolarVoid::Pvp
{
	double FlagSeconds(const FSVGameData& Data)
	{
		return Data.Server.PvpFlagSeconds / FMath::Max(Data.Server.TimeScale, UE_SMALL_NUMBER);
	}

	double FirstShotMemorySeconds(const FSVGameData& Data)
	{
		return Data.Server.PvpFirstShotMemorySeconds / FMath::Max(Data.Server.TimeScale, UE_SMALL_NUMBER);
	}

	const TCHAR* OutcomeName(ESVPvpOutcome Outcome)
	{
		switch (Outcome)
		{
		case ESVPvpOutcome::Damage: return TEXT("damage");
		case ESVPvpOutcome::Flagged: return TEXT("flagged");
		case ESVPvpOutcome::CombatStarted: return TEXT("combat_started");
		case ESVPvpOutcome::Ignored: return TEXT("ignored");
		}
		return TEXT("?");
	}
}

FSVPvpFlag* FSVPvpState::FindFlagMutable(const FString& Attacker, const FString& Target)
{
	return Flags.FindByPredicate([&](const FSVPvpFlag& F) { return F.Attacker == Attacker && F.Target == Target; });
}

const FSVPvpFlag* FSVPvpState::FindFlag(const FString& Attacker, const FString& Target) const
{
	return Flags.FindByPredicate([&](const FSVPvpFlag& F) { return F.Attacker == Attacker && F.Target == Target; });
}

FSVPvpFlag* FSVPvpState::FindCombat(const FString& A, const FString& B)
{
	return Flags.FindByPredicate([&](const FSVPvpFlag& F)
	{
		return F.bCombatActive && ((F.Attacker == A && F.Target == B) || (F.Attacker == B && F.Target == A));
	});
}

bool FSVPvpState::IsCombatActive(const FString& A, const FString& B) const
{
	return const_cast<FSVPvpState*>(this)->FindCombat(A, B) != nullptr;
}

TArray<FSVPvpFlag> FSVPvpState::FlagsOf(const FString& Key) const
{
	return Flags.FilterByPredicate([&](const FSVPvpFlag& F) { return F.Attacker == Key || F.Target == Key; });
}

FString FSVPvpState::FirstShooter(const FString& A, const FString& B) const
{
	const FString& Lo = A < B ? A : B;
	const FString& Hi = A < B ? B : A;
	const FSVFirstShot* Shot = FirstShots.FindByPredicate([&](const FSVFirstShot& S) { return S.A == Lo && S.B == Hi; });
	return Shot ? Shot->FirstShooter : FString();
}

void FSVPvpState::RecordShot(const FSVGameData& Data, const FString& Attacker, const FString& Victim)
{
	const FString& Lo = Attacker < Victim ? Attacker : Victim;
	const FString& Hi = Attacker < Victim ? Victim : Attacker;
	FSVFirstShot* Shot = FirstShots.FindByPredicate([&](const FSVFirstShot& S) { return S.A == Lo && S.B == Hi; });
	if (!Shot)
	{
		Shot = &FirstShots.AddDefaulted_GetRef();
		Shot->A = Lo;
		Shot->B = Hi;
		Shot->FirstShooter = Attacker;
	}
	// Every hit between them keeps the memory of who started it.
	Shot->SecondsLeft = SolarVoid::Pvp::FirstShotMemorySeconds(Data);
}

ESVPvpOutcome FSVPvpState::ResolveHit(const FSVGameData& Data, const FString& Attacker, const FString& Victim, bool bInAnchor, bool bDirectHit)
{
	if (Attacker.IsEmpty() || Victim.IsEmpty() || Attacker == Victim)
	{
		return ESVPvpOutcome::Ignored;
	}
	// A fight already on between the two: every hit does damage, inside an Anchor or out.
	if (FSVPvpFlag* Combat = FindCombat(Attacker, Victim))
	{
		Combat->SecondsSinceDamage = 0.0;
		RecordShot(Data, Attacker, Victim);
		return ESVPvpOutcome::Damage;
	}
	if (!bInAnchor)
	{
		// PvP is always on outside Anchors (GAME_SPEC 10).
		RecordShot(Data, Attacker, Victim);
		return ESVPvpOutcome::Damage;
	}
	if (!bDirectHit)
	{
		// Area damage, traps and vehicles never flag anyone and never start a fight (GAME_SPEC 10.1).
		return ESVPvpOutcome::Ignored;
	}
	// The victim attacked this attacker earlier: this direct hit is the answer that starts the fight. It does no damage
	// and does not flag the answering player.
	if (FSVPvpFlag* Answer = FindFlagMutable(Victim, Attacker))
	{
		Answer->bCombatActive = true;
		Answer->SecondsSinceDamage = 0.0;
		RecordShot(Data, Attacker, Victim);
		return ESVPvpOutcome::CombatStarted;
	}
	// A new attack (or another one): no damage; the attacker is flagged to the victim, with a fresh timer.
	FSVPvpFlag* Flag = FindFlagMutable(Attacker, Victim);
	if (!Flag)
	{
		Flag = &Flags.AddDefaulted_GetRef();
		Flag->Attacker = Attacker;
		Flag->Target = Victim;
	}
	Flag->SecondsRemaining = SolarVoid::Pvp::FlagSeconds(Data);
	RecordShot(Data, Attacker, Victim);
	return ESVPvpOutcome::Flagged;
}

void FSVPvpState::Tick(const FSVGameData& Data, double DeltaSeconds, TFunctionRef<bool(const FString&)> IsOnline)
{
	for (int32 I = Flags.Num() - 1; I >= 0; --I)
	{
		FSVPvpFlag& F = Flags[I];
		if (!IsOnline(F.Attacker) || !IsOnline(F.Target))
		{
			continue;
		}
		F.SecondsRemaining -= DeltaSeconds;
		if (F.bCombatActive)
		{
			F.SecondsSinceDamage += DeltaSeconds;
		}
		// The hour is up; a fight still going on lasts until neither has damaged the other for the grace time.
		if (F.SecondsRemaining <= 0.0 && (!F.bCombatActive || F.SecondsSinceDamage >= Data.Server.PvpGraceSeconds))
		{
			Flags.RemoveAt(I);
		}
	}
	for (int32 I = FirstShots.Num() - 1; I >= 0; --I)
	{
		FSVFirstShot& S = FirstShots[I];
		// Who started it is never forgotten while a flag or fight between the two is still on.
		const bool bFlagged = FindFlag(S.A, S.B) || FindFlag(S.B, S.A);
		if (IsOnline(S.A) && IsOnline(S.B) && !bFlagged)
		{
			S.SecondsLeft -= DeltaSeconds;
		}
		if (S.SecondsLeft <= 0.0)
		{
			FirstShots.RemoveAt(I);
		}
	}
}

void FSVPvpState::OnDeath(const FString& Key)
{
	Flags.RemoveAll([&](const FSVPvpFlag& F) { return F.Attacker == Key || F.Target == Key; });
	FirstShots.RemoveAll([&](const FSVFirstShot& S) { return S.A == Key || S.B == Key; });
}

double FSVPvpState::PlayerKillAlignment(const FSVGameData& Data, const FString& Killer, const FString& Victim, double VictimAlignment) const
{
	if (Data.Alignment.IsHostile(VictimAlignment))
	{
		return Data.Alignment.PlayerKillHostile;
	}
	return FirstShooter(Killer, Victim) == Victim ? Data.Alignment.PlayerKillSelfDefence : Data.Alignment.PlayerKillShotFirst;
}

TSharedRef<FJsonObject> FSVPvpState::ToJson() const
{
	TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
	O->SetNumberField(TEXT("version"), SaveVersion);
	TArray<TSharedPtr<FJsonValue>> FlagList;
	for (const FSVPvpFlag& F : Flags)
	{
		TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetStringField(TEXT("attacker"), F.Attacker);
		J->SetStringField(TEXT("target"), F.Target);
		J->SetNumberField(TEXT("seconds_remaining"), F.SecondsRemaining);
		J->SetBoolField(TEXT("combat"), F.bCombatActive);
		J->SetNumberField(TEXT("seconds_since_damage"), F.SecondsSinceDamage);
		FlagList.Add(MakeShared<FJsonValueObject>(J));
	}
	O->SetArrayField(TEXT("flags"), FlagList);
	TArray<TSharedPtr<FJsonValue>> ShotList;
	for (const FSVFirstShot& S : FirstShots)
	{
		TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetStringField(TEXT("a"), S.A);
		J->SetStringField(TEXT("b"), S.B);
		J->SetStringField(TEXT("first"), S.FirstShooter);
		J->SetNumberField(TEXT("seconds_left"), S.SecondsLeft);
		ShotList.Add(MakeShared<FJsonValueObject>(J));
	}
	O->SetArrayField(TEXT("first_shots"), ShotList);
	return O;
}

bool FSVPvpState::FromJson(const FJsonObject& Json, FString& OutError)
{
	Flags.Reset();
	FirstShots.Reset();
	double Version = 0.0;
	if (!Json.TryGetNumberField(TEXT("version"), Version) || int32(Version) < 1 || int32(Version) > SaveVersion)
	{
		OutError = FString::Printf(TEXT("unsupported PvP save version %g"), Version);
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (Json.TryGetArrayField(TEXT("flags"), List))
	{
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* J = nullptr;
			if (!V.IsValid() || !V->TryGetObject(J))
			{
				OutError = TEXT("flags: entry is not an object");
				return false;
			}
			FSVPvpFlag F;
			F.Attacker = (*J)->GetStringField(TEXT("attacker"));
			F.Target = (*J)->GetStringField(TEXT("target"));
			F.SecondsRemaining = (*J)->GetNumberField(TEXT("seconds_remaining"));
			F.bCombatActive = (*J)->GetBoolField(TEXT("combat"));
			F.SecondsSinceDamage = (*J)->GetNumberField(TEXT("seconds_since_damage"));
			if (F.Attacker.IsEmpty() || F.Target.IsEmpty())
			{
				OutError = TEXT("flags: missing attacker or target");
				return false;
			}
			Flags.Add(F);
		}
	}
	if (Json.TryGetArrayField(TEXT("first_shots"), List))
	{
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* J = nullptr;
			if (V.IsValid() && V->TryGetObject(J))
			{
				FSVFirstShot S;
				S.A = (*J)->GetStringField(TEXT("a"));
				S.B = (*J)->GetStringField(TEXT("b"));
				S.FirstShooter = (*J)->GetStringField(TEXT("first"));
				S.SecondsLeft = (*J)->GetNumberField(TEXT("seconds_left"));
				FirstShots.Add(S);
			}
		}
	}
	return true;
}
