#include "SVPlayerRules.h"

#include "SVGameData.h"
#include "SVRules.h"
#include "SVSeed.h"

FSVAttributeSet FSVAttributeSet::NewCharacter(const FSVGameData& Data)
{
	FSVAttributeSet A;
	A.Values.Init(Data.Progression.AttributeStart, Data.Progression.Attributes.Num());
	A.Progress.Init(0.0, Data.Progression.Attributes.Num());
	return A;
}

int32 FSVAttributeSet::Sum() const
{
	int32 Total = 0;
	for (const int32 V : Values)
	{
		Total += V;
	}
	return Total;
}

int32 FSVAttributeSet::Level(const FSVGameData& Data) const
{
	return SolarVoid::Progression::Level(Data.Progression, Sum());
}

int32 FSVAttributeSet::Get(const FSVGameData& Data, FName Attribute) const
{
	const int32 Index = Data.Progression.AttributeIndex(Attribute);
	return Values.IsValidIndex(Index) ? Values[Index] : 0;
}

int32 FSVAttributeSet::PointsAboveStart(const FSVGameData& Data, FName Attribute) const
{
	return FMath::Max(0, Get(Data, Attribute) - Data.Progression.AttributeStart);
}

void FSVAttributeSet::Set(const FSVGameData& Data, FName Attribute, int32 Value)
{
	const int32 Index = Data.Progression.AttributeIndex(Attribute);
	if (Values.IsValidIndex(Index))
	{
		Values[Index] = FMath::Clamp(Value, Data.Progression.AttributeStart, Data.Progression.AttributeCap);
		Progress[Index] = 0.0;
	}
}

int32 FSVAttributeSet::AddProgress(const FSVGameData& Data, int32 AttributeIndex, double Amount)
{
	if (!Values.IsValidIndex(AttributeIndex) || Amount <= 0.0)
	{
		return 0;
	}
	const FSVProgressionData& P = Data.Progression;
	int32 Gained = 0;
	if (Values[AttributeIndex] >= P.AttributeCap)
	{
		Progress[AttributeIndex] = 0.0;
		return 0;
	}
	Progress[AttributeIndex] += Amount;
	while (Values[AttributeIndex] < P.AttributeCap)
	{
		const double Needed = double(SolarVoid::Progression::ProgressToNext(P, Values[AttributeIndex]));
		if (Progress[AttributeIndex] + 1e-9 < Needed)
		{
			break;
		}
		Progress[AttributeIndex] -= Needed;
		Values[AttributeIndex] += 1;
		Gained += 1;
	}
	if (Values[AttributeIndex] >= P.AttributeCap)
	{
		Progress[AttributeIndex] = 0.0;
	}
	return Gained;
}

FSVVitals FSVVitals::Full(const FSVGameData& Data, const FSVAttributeSet& Attributes)
{
	const FSVPlayerData::FSurvival& S = Data.Player.Survival;
	FSVVitals V;
	V.Stability = S.StabilityMax;
	V.Health = SolarVoid::PlayerRules::MaxHealth(Data, Attributes, V.Stability);
	V.Stamina = SolarVoid::PlayerRules::MaxStamina(Data, Attributes);
	V.Hunger = S.HungerMax;
	V.Thirst = S.ThirstMax;
	return V;
}

namespace SolarVoid::PlayerRules
{
	namespace
	{
		const FName Strength(TEXT("strength"));
		const FName Endurance(TEXT("endurance"));
		const FName Agility(TEXT("agility"));
		const FName Perception(TEXT("perception"));
		const FName Resolve(TEXT("resolve"));

		double Scale(const FSVGameData& Data)
		{
			return FMath::Max(Data.Server.TimeScale, 1e-6);
		}
	}

	double MaxHealth(const FSVGameData& Data, const FSVAttributeSet& A, double Stability)
	{
		const FSVPlayerData::FSurvival& S = Data.Player.Survival;
		const double Max = S.HealthBase + Data.Progression.Effects.EnduranceHealth * A.PointsAboveStart(Data, Endurance);
		return Stability < S.HalfHealthBelow ? Max * 0.5 : Max;
	}

	double MaxStamina(const FSVGameData& Data, const FSVAttributeSet& A)
	{
		return Data.Player.Survival.StaminaBase + Data.Progression.Effects.EnduranceStamina * A.PointsAboveStart(Data, Endurance);
	}

	double CarryKg(const FSVGameData& Data, const FSVAttributeSet& A)
	{
		return Data.Player.BaseCarryKg + Data.Progression.Effects.StrengthCarryKg * A.PointsAboveStart(Data, Strength);
	}

	double MoveSpeedMultiplier(const FSVGameData& Data, const FSVAttributeSet& A)
	{
		return 1.0 + Data.Progression.Effects.AgilityMoveSpeed * A.PointsAboveStart(Data, Agility);
	}

	double NoiseMultiplier(const FSVGameData& Data, const FSVAttributeSet& A)
	{
		return FMath::Max(0.0, 1.0 - Data.Progression.Effects.AgilityNoise * A.PointsAboveStart(Data, Agility));
	}

	double AimMultiplier(const FSVGameData& Data, const FSVAttributeSet& A)
	{
		return FMath::Max(0.1, 1.0 - Data.Progression.Effects.PerceptionAim * A.PointsAboveStart(Data, Perception));
	}

	double MeleeDamageMultiplier(const FSVGameData& Data, const FSVAttributeSet& A)
	{
		return 1.0 + Data.Progression.Effects.StrengthMeleeDamage * A.PointsAboveStart(Data, Strength);
	}

	double StabilityDrainPerSecond(const FSVGameData& Data, const FSVAttributeSet& A, double ZoneMultiplier)
	{
		const FSVPlayerData::FSurvival& S = Data.Player.Survival;
		const double Seconds = S.StabilityMinutesToEmptyScaled * 60.0 / Scale(Data);
		const double Base = S.StabilityMax / FMath::Max(Seconds, 1e-6);
		const double Upkeep = 1.0 + S.UpkeepPerLevel * FMath::Max(0, A.Level(Data) - 1);
		const double ResolveCut = FMath::Max(0.0, 1.0 - Data.Progression.Effects.ResolveStabilityDrain * A.PointsAboveStart(Data, Resolve));
		return Base * Upkeep * ResolveCut * FMath::Max(ZoneMultiplier, 0.0);
	}

	double HungerDrainPerSecond(const FSVGameData& Data)
	{
		const FSVPlayerData::FSurvival& S = Data.Player.Survival;
		return S.HungerMinutesToEmptyScaled > 0.0 ? S.HungerMax / (S.HungerMinutesToEmptyScaled * 60.0 / Scale(Data)) : 0.0;
	}

	double ThirstDrainPerSecond(const FSVGameData& Data)
	{
		const FSVPlayerData::FSurvival& S = Data.Player.Survival;
		return S.ThirstMinutesToEmptyScaled > 0.0 ? S.ThirstMax / (S.ThirstMinutesToEmptyScaled * 60.0 / Scale(Data)) : 0.0;
	}

	bool TickVitals(const FSVGameData& Data, const FSVAttributeSet& A, FSVVitals& V, const FSVVitalsContext& Context, double DeltaS)
	{
		if (DeltaS <= 0.0 || V.Health <= 0.0)
		{
			return false;
		}
		const FSVPlayerData::FSurvival& S = Data.Player.Survival;

		V.Stability = FMath::Max(0.0, V.Stability - StabilityDrainPerSecond(Data, A, Context.ZoneStabilityMultiplier) * DeltaS);
		V.Hunger = FMath::Max(0.0, V.Hunger - HungerDrainPerSecond(Data) * DeltaS);
		V.Thirst = FMath::Max(0.0, V.Thirst - ThirstDrainPerSecond(Data) * DeltaS);

		// Stamina: sprinting spends it; it recovers after a short rest, slower when hungry or thirsty (GAME_SPEC 6.1).
		const double MaxSta = MaxStamina(Data, A);
		if (Context.bSprinting)
		{
			V.Stamina = FMath::Max(0.0, V.Stamina - S.SprintStaminaPerS * DeltaS);
			V.StaminaRestS = S.StaminaRegenDelayS;
		}
		else if (V.StaminaRestS > 0.0)
		{
			V.StaminaRestS = FMath::Max(0.0, V.StaminaRestS - DeltaS);
		}
		else
		{
			const bool bLowFood = V.Hunger < S.LowFoodBelow || V.Thirst < S.LowFoodBelow;
			const double Rate = S.StaminaRegenPerS * (bLowFood ? S.LowFoodStaminaRegenMultiplier : 1.0);
			V.Stamina = FMath::Min(MaxSta, V.Stamina + Rate * DeltaS);
		}
		V.Stamina = FMath::Min(V.Stamina, MaxSta);

		// Health: slow regeneration only up to the cap; healing effects can go above it; 0 Stability costs Health.
		const double MaxHp = MaxHealth(Data, A, V.Stability);
		if (V.Health < S.HealthRegenCap)
		{
			V.Health = FMath::Min(S.HealthRegenCap, V.Health + S.HealthRegenPerS * DeltaS);
		}
		V.Health += Context.HealPerS * DeltaS;
		if (V.Stability <= 0.0)
		{
			V.Health -= S.ZeroStabilityHealthLossPerS * DeltaS;
		}
		V.Health = FMath::Min(V.Health, MaxHp);
		if (V.Health <= 0.0)
		{
			V.Health = 0.0;
			return true;
		}
		return false;
	}

	bool SpendStamina(const FSVGameData& Data, FSVVitals& V, double Amount)
	{
		if (Amount <= 0.0)
		{
			return true;
		}
		if (V.Stamina < Amount)
		{
			return false;
		}
		V.Stamina -= Amount;
		V.StaminaRestS = Data.Player.Survival.StaminaRegenDelayS;
		return true;
	}

	void UseCatalyst(const FSVGameData& Data, FSVVitals& V)
	{
		V.Stability = FMath::Min(Data.Player.Survival.StabilityMax, V.Stability + Data.Player.Survival.CatalystRestoresStability);
	}

	bool HasTremor(const FSVGameData& Data, const FSVVitals& V)
	{
		return V.Stability < Data.Player.Survival.TremorBelow;
	}

	double AbilityPower(const FSVGameData& Data, const FSVAttributeSet& A, int32 Rank)
	{
		const FSVProgressionData& P = Data.Progression;
		const double RankMult = P.AbilityRankMultipliers.IsValidIndex(Rank - 1) ? P.AbilityRankMultipliers[Rank - 1] : 1.0;
		return RankMult * (1.0 + P.AbilityLevelBonus * A.Level(Data)) * (1.0 + P.Effects.ResolveAbilityPower * A.PointsAboveStart(Data, Resolve));
	}

	int32 AbilitySlotsAt(const FSVGameData& Data, int32 Level)
	{
		int32 Slots = 0;
		for (const int32 At : Data.Progression.AbilitySlotLevels)
		{
			Slots += Level >= At ? 1 : 0;
		}
		return Slots;
	}

	int32 RankUpCost(const FSVGameData& Data, int32 Rank)
	{
		const TArray<int32>& Costs = Data.Progression.AbilityRankCosts;
		return Costs.IsValidIndex(Rank - 1) ? Costs[Rank - 1] : -1;
	}

	TArray<FName> RollAbilityChoices(const FSVGameData& Data, const TArray<FName>& Owned, uint64 Seed)
	{
		TArray<FName> Pool;
		for (const FSVAbilityDef& Def : Data.Abilities.Abilities)
		{
			if (!Owned.Contains(Def.Id))
			{
				Pool.Add(Def.Id);
			}
		}
		// Fisher-Yates with the deterministic stream, then keep the first few.
		FSVRandom Rng(Seed);
		for (int32 I = Pool.Num() - 1; I > 0; --I)
		{
			Pool.Swap(I, Rng.RangeInt(0, I));
		}
		if (Pool.Num() > Data.Progression.AbilityChoices)
		{
			Pool.SetNum(Data.Progression.AbilityChoices);
		}
		return Pool;
	}
}

FName HitMethodName(ESVHitMethod Method)
{
	switch (Method)
	{
	case ESVHitMethod::Melee: return TEXT("melee");
	case ESVHitMethod::MeleeRunning: return TEXT("melee_running");
	case ESVHitMethod::StealthKill: return TEXT("stealth_kill");
	case ESVHitMethod::Bow: return TEXT("bow");
	case ESVHitMethod::FirearmStanding: return TEXT("firearm_standing");
	case ESVHitMethod::FirearmMoving: return TEXT("firearm_moving");
	case ESVHitMethod::ExplosiveTrap: return TEXT("explosive_trap");
	case ESVHitMethod::Ability: return TEXT("ability");
	default: return NAME_None;
	}
}

double FSVDamageShare::Total() const
{
	double Sum = 0.0;
	for (const TPair<ESVHitMethod, double>& Pair : ByMethod)
	{
		Sum += Pair.Value;
	}
	return Sum;
}

namespace SolarVoid::KillCredit
{
	TMap<FString, TArray<double>> Progress(const FSVGameData& Data, int32 Stage, const TArray<FSVDamageShare>& Shares,
		TFunctionRef<const FSVAttributeSet*(const FString& PlayerKey)> AttributesOf)
	{
		TMap<FString, TArray<double>> Result;
		const FSVProgressionData& P = Data.Progression;
		if (!P.KillProgressByStage.IsValidIndex(Stage - 1))
		{
			return Result;
		}
		const double StageProgress = P.KillProgressByStage[Stage - 1];
		double AllDamage = 0.0;
		for (const FSVDamageShare& Share : Shares)
		{
			AllDamage += Share.Total();
		}
		if (AllDamage <= 0.0)
		{
			return Result;
		}
		const int32* Cutoff = P.StageAttributeCutoff.Find(Stage);
		for (const FSVDamageShare& Share : Shares)
		{
			const double Mine = Share.Total();
			if (Mine <= 0.0)
			{
				continue;
			}
			TArray<double>& Out = Result.FindOrAdd(Share.PlayerKey);
			Out.Init(0.0, P.Attributes.Num());
			const FSVAttributeSet* Current = AttributesOf(Share.PlayerKey);
			const double PlayerProgress = StageProgress * Mine / AllDamage;
			for (const TPair<ESVHitMethod, double>& Method : Share.ByMethod)
			{
				const TMap<FName, double>* Split = P.MethodSplits.Find(HitMethodName(Method.Key));
				if (!Split || Method.Value <= 0.0)
				{
					continue;
				}
				const double MethodProgress = PlayerProgress * Method.Value / Mine;
				for (const TPair<FName, double>& Part : *Split)
				{
					const int32 Index = P.AttributeIndex(Part.Key);
					if (Index == INDEX_NONE)
					{
						continue;
					}
					if (Cutoff && Current && Current->Values.IsValidIndex(Index) && Current->Values[Index] >= *Cutoff)
					{
						continue;
					}
					Out[Index] += MethodProgress * Part.Value;
				}
			}
		}
		return Result;
	}
}

void FSVSprintHistory::Record(double Now, double DistanceCm, bool bSprinting)
{
	// Keep a few seconds: drop steps older than 10 s.
	int32 Old = 0;
	while (Old < Steps.Num() && Steps[Old].Time < Now - 10.0)
	{
		++Old;
	}
	if (Old > 0)
	{
		Steps.RemoveAt(0, Old, EAllowShrinking::No);
	}
	if (bSprinting && DistanceCm > 0.0)
	{
		Steps.Add({ Now, DistanceCm });
	}
}

double FSVSprintHistory::SprintedMetres(double Now, double WindowS) const
{
	double Cm = 0.0;
	for (const FStep& Step : Steps)
	{
		if (Step.Time >= Now - WindowS && Step.Time <= Now)
		{
			Cm += Step.DistanceCm;
		}
	}
	return Cm / 100.0;
}

bool FSVSprintHistory::IsRunning(const FSVGameData& Data, double Now) const
{
	return SprintedMetres(Now, Data.Progression.RunningHitWindowSeconds) >= Data.Progression.RunningHitSprintDistanceMeters;
}

void FSVSkillSet::Ensure(const FSVGameData& Data)
{
	const TArray<FName>& Ids = Data.Progression.Skills.Ids;
	if (Values.Num() < Ids.Num())
	{
		Values.SetNumZeroed(Ids.Num());
	}
	Names = Ids;
	Names.SetNum(Values.Num());
}

double FSVSkillSet::Get(const FSVGameData& Data, FName Skill) const
{
	const int32 I = Data.Progression.Skills.Index(Skill);
	return Values.IsValidIndex(I) ? Values[I] : 0.0;
}

void FSVSkillSet::Set(const FSVGameData& Data, FName Skill, double Value)
{
	const int32 I = Data.Progression.Skills.Index(Skill);
	if (I == INDEX_NONE)
	{
		return;
	}
	Ensure(Data);
	Values[I] = FMath::Clamp(Value, 0.0, Data.Progression.Skills.Max);
}

double FSVSkillSet::Gain(const FSVGameData& Data, FName Skill, FName Action, uint32 Key, double Now, double Scale)
{
	const auto& S = Data.Progression.Skills;
	const int32 I = S.Index(Skill);
	const double Base = S.Gain(Action) * Scale;
	if (I == INDEX_NONE || Base <= 0.0)
	{
		return 0.0;
	}
	Ensure(Data);
	// Forget gains older than the window (and keep the memory small).
	Recent.RemoveAll([&](const FRecent& R) { return Now - R.At > S.RepeatWindowS; });
	if (Recent.Num() > 512)
	{
		Recent.RemoveAt(0, Recent.Num() - 512);
	}
	int32 Repeats = 0;
	for (const FRecent& R : Recent)
	{
		Repeats += (R.Skill == I && R.Key == Key) ? 1 : 0;
	}
	const double Repeat = FMath::Max(S.RepeatFloor, FMath::Pow(S.RepeatFactor, double(Repeats)));
	const double Gained = Base * FMath::Max(0.0, 1.0 - Values[I] / S.Max) * Repeat;
	Values[I] = FMath::Min(S.Max, Values[I] + Gained);
	Recent.Add({ I, Key, Now });
	return Gained;
}

namespace SolarVoid::SkillRules
{
	double Effective(const FSVGameData& Data, double Skill, int32 Level)
	{
		return Skill * (1.0 + Data.Progression.Skills.LevelBonus * Level);
	}

	double Fraction(const FSVGameData& Data, const FSVSkillSet& Skills, FName Skill, int32 Level)
	{
		const double Max = Data.Progression.Skills.Max;
		return Max > 0.0 ? FMath::Clamp(Effective(Data, Skills.Get(Data, Skill), Level) / Max, 0.0, 1.0) : 0.0;
	}

	double Reduction(const FSVGameData& Data, const FSVSkillSet& Skills, FName Skill, FName Effect, int32 Level)
	{
		return 1.0 - Data.Progression.Skills.Effect(Effect) * Fraction(Data, Skills, Skill, Level);
	}

	double Bonus(const FSVGameData& Data, const FSVSkillSet& Skills, FName Skill, FName Effect, int32 Level)
	{
		return 1.0 + Data.Progression.Skills.Effect(Effect) * Fraction(Data, Skills, Skill, Level);
	}

	int32 ReducedCost(int32 Count, double Reduction)
	{
		return Count <= 0 ? Count : FMath::Max(1, FMath::CeilToInt32(Count * Reduction - 1e-9));
	}
}