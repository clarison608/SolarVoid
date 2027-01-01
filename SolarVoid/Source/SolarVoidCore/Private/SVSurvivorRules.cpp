#include "SVSurvivorRules.h"
#include "SVSeed.h"

namespace SolarVoid::Survivors
{
	FString MakeName(const FSVSurvivorData& Data, uint64 Seed)
	{
		if (Data.NameSyllables.IsEmpty())
		{
			return TEXT("Stranger");
		}
		FSVRandom Rng(SolarVoid::Seed::Mix(Seed ^ 0x6e616d65ull));
		const int32 Parts = Rng.RangeInt(2, 3);
		FString Name;
		for (int32 I = 0; I < Parts; ++I)
		{
			Name += Data.NameSyllables[Rng.RangeInt(0, Data.NameSyllables.Num() - 1)];
		}
		Name[0] = FChar::ToUpper(Name[0]);
		return Name;
	}

	double JoinChance(const FSVSurvivorData& Data, double Alignment)
	{
		const TArray<FVector2D>& P = Data.JoinChance;
		if (P.IsEmpty())
		{
			return 0.0;
		}
		if (Alignment <= P[0].X)
		{
			return P[0].Y;
		}
		for (int32 I = 1; I < P.Num(); ++I)
		{
			if (Alignment <= P[I].X)
			{
				const double T = (Alignment - P[I - 1].X) / FMath::Max(P[I].X - P[I - 1].X, 1e-9);
				return FMath::Clamp(FMath::Lerp(P[I - 1].Y, P[I].Y, T), 0.0, 1.0);
			}
		}
		return P.Last().Y;
	}

	int32 ValueOf(const FSVSurvivorData& Data, FName Item)
	{
		const int32* V = Data.Values.Find(Item);
		return V ? *V : 0;
	}

	bool Needs(const FSVGameData& Data, const TArray<FSVItemStack>& Pack, FName Item)
	{
		const FSVItemDef* Def = Data.Items.Find(Item);
		if (!Def)
		{
			return false;
		}
		auto HasKind = [&](ESVItemKind Kind)
		{
			return Pack.ContainsByPredicate([&](const FSVItemStack& S)
			{
				const FSVItemDef* D = Data.Items.Find(S.Item);
				return D && D->Kind == Kind && S.Count > 0;
			});
		};
		switch (Def->Kind)
		{
		case ESVItemKind::Weapon: return BestWeapon(Data, Pack) == INDEX_NONE;
		case ESVItemKind::Food: return !HasKind(ESVItemKind::Food);
		case ESVItemKind::Drink: return !HasKind(ESVItemKind::Drink);
		case ESVItemKind::Ammo:
			return Pack.ContainsByPredicate([&](const FSVItemStack& S)
			{
				const FSVItemDef* D = Data.Items.Find(S.Item);
				const FSVWeaponDef* W = D && D->Kind == ESVItemKind::Weapon ? Data.Weapons.Find(D->Weapon) : nullptr;
				return W && W->IsRanged() && W->Ammo == Item;
			});
		default: return false;
		}
	}

	FSVTradeCheck CheckTrade(const FSVGameData& Data, const TArray<FSVItemStack>& Pack, const TArray<FSVItemStack>& Given, const TArray<FSVItemStack>& Taken, bool bOwnRecruit)
	{
		const FSVSurvivorData& S = Data.Survivors;
		FSVTradeCheck Out;
		if (Given.IsEmpty() && Taken.IsEmpty())
		{
			Out.Why = TEXT("Nothing offered");
			return Out;
		}
		for (const FSVItemStack& G : Given)
		{
			const int32 Value = ValueOf(S, G.Item);
			if (G.Count <= 0 || Value <= 0)
			{
				Out.Why = FString::Printf(TEXT("They will not take %s"), *G.Item.ToString());
				return Out;
			}
			Out.Give += double(Value) * G.Count * (Needs(Data, Pack, G.Item) ? S.NeedMultiplier : 1.0);
		}
		for (const FSVItemStack& T : Taken)
		{
			const int32 Value = ValueOf(S, T.Item);
			int32 Have = 0;
			for (const FSVItemStack& P : Pack)
			{
				Have += P.Item == T.Item ? P.Count : 0;
			}
			if (T.Count <= 0 || Have < T.Count)
			{
				Out.Why = FString::Printf(TEXT("They do not have %d %s"), FMath::Max(T.Count, 1), *T.Item.ToString());
				return Out;
			}
			if (Value <= 0)
			{
				Out.Why = FString::Printf(TEXT("They will not part with %s"), *T.Item.ToString());
				return Out;
			}
			Out.Take += double(Value) * T.Count;
		}
		Out.Wanted = bOwnRecruit ? 0.0 : Out.Take * S.Margin;
		Out.bAccept = bOwnRecruit || (Out.Give >= Out.Wanted - 1e-6 && Out.Give > 0.0);
		if (!Out.bAccept)
		{
			Out.Why = FString::Printf(TEXT("Not enough: they want %.0f for what you ask, you offer %.0f"), Out.Wanted, Out.Give);
		}
		return Out;
	}

	int32 RoundsFor(const FSVGameData& Data, const TArray<FSVItemStack>& Pack, int32 WeaponIndex)
	{
		if (!Pack.IsValidIndex(WeaponIndex))
		{
			return 0;
		}
		const FSVItemDef* Def = Data.Items.Find(Pack[WeaponIndex].Item);
		const FSVWeaponDef* W = Def ? Data.Weapons.Find(Def->Weapon) : nullptr;
		if (!W)
		{
			return 0;
		}
		if (!W->IsRanged())
		{
			return MAX_int32 / 2;
		}
		int32 Rounds = Pack[WeaponIndex].Loaded;
		for (const FSVItemStack& S : Pack)
		{
			Rounds += S.Item == W->Ammo ? S.Count : 0;
		}
		return Rounds;
	}

	int32 BestWeapon(const FSVGameData& Data, const TArray<FSVItemStack>& Pack)
	{
		int32 Best = INDEX_NONE;
		double BestDps = 0.0;
		for (int32 I = 0; I < Pack.Num(); ++I)
		{
			const FSVItemDef* Def = Data.Items.Find(Pack[I].Item);
			const FSVWeaponDef* W = Def && Def->Kind == ESVItemKind::Weapon ? Data.Weapons.Find(Def->Weapon) : nullptr;
			if (!W || Data.IsBroken(Pack[I]) || RoundsFor(Data, Pack, I) <= 0)
			{
				continue;
			}
			const double Dps = WeaponDps(*W, 1.0);
			if (Dps > BestDps)
			{
				BestDps = Dps;
				Best = I;
			}
		}
		return Best;
	}

	double WeaponDps(const FSVWeaponDef& Weapon, double DamageMultiplier)
	{
		return Weapon.Damage * FMath::Max(Weapon.Pellets, 1) * Weapon.RatePerS * DamageMultiplier;
	}

	double FightReachM(const FSVSurvivorData& Data, const FSVWeaponDef& Weapon)
	{
		return Weapon.IsRanged() ? FMath::Min(Data.RangedKeepM, FMath::Max(Weapon.RangeM, Data.MeleeReachM)) : Data.MeleeReachM;
	}

	bool UseRound(const FSVGameData& Data, TArray<FSVItemStack>& Pack, int32 WeaponIndex)
	{
		if (!Pack.IsValidIndex(WeaponIndex))
		{
			return false;
		}
		const FSVItemDef* Def = Data.Items.Find(Pack[WeaponIndex].Item);
		const FSVWeaponDef* W = Def ? Data.Weapons.Find(Def->Weapon) : nullptr;
		if (!W)
		{
			return false;
		}
		if (!W->IsRanged())
		{
			return true;
		}
		if (Pack[WeaponIndex].Loaded > 0)
		{
			Pack[WeaponIndex].Loaded -= 1;
			return true;
		}
		for (int32 I = Pack.Num() - 1; I >= 0; --I)
		{
			if (Pack[I].Item == W->Ammo && Pack[I].Count > 0)
			{
				if (--Pack[I].Count == 0)
				{
					Pack.RemoveAt(I);
				}
				return true;
			}
		}
		return false;
	}

	double MaxHealth(const FSVGameData& Data, int32 HealthPoints)
	{
		const FSVTrainingDef* T = Data.Survivors.FindTraining(TEXT("health"));
		return Data.Echoes.People.PersonHealth + (T ? T->Step * FMath::Clamp(HealthPoints, 0, T->MaxPoints) : 0.0);
	}

	double DamageMultiplier(const FSVGameData& Data, int32 DamagePoints)
	{
		const FSVTrainingDef* T = Data.Survivors.FindTraining(TEXT("damage"));
		return 1.0 + (T ? T->Step * FMath::Clamp(DamagePoints, 0, T->MaxPoints) : 0.0);
	}

	bool WillFight(const FSVSurvivorData& Data, int32 Stage, bool bRecruit)
	{
		return Stage >= 1 && Stage <= (bRecruit ? Data.RecruitMaxStage : Data.MaxStage);
	}

	FString CheckTraining(const FSVSurvivorData& Data, FName Stat, int32 Points, int32 CatalystCarried, int32& OutCost)
	{
		OutCost = 0;
		const FSVTrainingDef* T = Data.FindTraining(Stat);
		if (!T)
		{
			return TEXT("Nothing to train");
		}
		if (Points >= T->MaxPoints)
		{
			return FString::Printf(TEXT("%s is as high as it goes"), *T->Name);
		}
		if (CatalystCarried < T->Catalyst)
		{
			return FString::Printf(TEXT("Needs %d Catalyst"), T->Catalyst);
		}
		OutCost = T->Catalyst;
		return FString();
	}

	FSVFightOutcome Fight(double PersonDps, double PersonHealth, double EchoDps, double EchoHealth, double Seconds)
	{
		FSVFightOutcome Out;
		const double ToKillEcho = PersonDps > 0.0 ? EchoHealth / PersonDps : TNumericLimits<double>::Max();
		const double ToKillPerson = EchoDps > 0.0 ? PersonHealth / EchoDps : TNumericLimits<double>::Max();
		Out.Seconds = FMath::Max(0.0, FMath::Min3(Seconds, ToKillEcho, ToKillPerson));
		Out.EchoDamage = PersonDps * Out.Seconds;
		Out.PersonDamage = EchoDps * Out.Seconds;
		// Whoever would drop first drops; at the same moment both do.
		Out.bEchoDies = ToKillEcho <= Seconds && ToKillEcho <= ToKillPerson;
		Out.bPersonDies = ToKillPerson <= Seconds && ToKillPerson <= ToKillEcho;
		return Out;
	}
}
