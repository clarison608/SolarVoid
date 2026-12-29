#include "SVGameData.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY(LogSolarVoidData);

namespace
{
	/** FJsonObject keys are FString or FSharedString depending on engine build settings. */
	template <typename KeyType>
	FString KeyToString(const KeyType& Key)
	{
		if constexpr (std::is_same_v<std::decay_t<KeyType>, FString>)
		{
			return Key;
		}
		else
		{
			return FString(Key.ToView());
		}
	}

	using FJsonObj = TSharedPtr<FJsonObject>;
	using FJsonArr = TArray<TSharedPtr<FJsonValue>>;

	/** Reads fields from one file and records every problem as "<file>.json: <path>: <message>". */
	class FReader
	{
	public:
		FReader(const FString& InFile, TArray<FString>& InErrors) : File(InFile), Errors(InErrors) {}

		void Error(const FString& Path, const FString& Message) const
		{
			Errors.Add(FString::Printf(TEXT("%s.json: %s: %s"), *File, *Path, *Message));
		}

		static FString Join(const FString& Context, const TCHAR* Key)
		{
			return Context.IsEmpty() ? FString(Key) : FString::Printf(TEXT("%s.%s"), *Context, Key);
		}

		double Number(const FJsonObj& Obj, const TCHAR* Key, const FString& Context, bool bNonNegative = true) const
		{
			double Value = 0.0;
			if (!Obj.IsValid() || !Obj->TryGetNumberField(Key, Value))
			{
				Error(Join(Context, Key), TEXT("missing or not a number"));
				return 0.0;
			}
			if (bNonNegative && Value < 0.0)
			{
				Error(Join(Context, Key), FString::Printf(TEXT("negative value %g"), Value));
			}
			return Value;
		}

		int32 Int(const FJsonObj& Obj, const TCHAR* Key, const FString& Context, bool bNonNegative = true) const
		{
			const double Value = Number(Obj, Key, Context, bNonNegative);
			if (FMath::Frac(Value) != 0.0)
			{
				Error(Join(Context, Key), FString::Printf(TEXT("must be a whole number, got %g"), Value));
			}
			return static_cast<int32>(Value);
		}

		FString String(const FJsonObj& Obj, const TCHAR* Key, const FString& Context) const
		{
			FString Value;
			if (!Obj.IsValid() || !Obj->TryGetStringField(Key, Value) || Value.IsEmpty())
			{
				Error(Join(Context, Key), TEXT("missing or empty string"));
			}
			return Value;
		}

		static bool OptionalBool(const FJsonObj& Obj, const TCHAR* Key, bool bDefault)
		{
			bool bValue = bDefault;
			if (Obj.IsValid())
			{
				Obj->TryGetBoolField(Key, bValue);
			}
			return bValue;
		}

		double OptionalNumber(const FJsonObj& Obj, const TCHAR* Key, const FString& Context, double Default) const
		{
			return (Obj.IsValid() && Obj->HasField(Key)) ? Number(Obj, Key, Context) : Default;
		}

		FJsonObj Object(const FJsonObj& Obj, const TCHAR* Key, const FString& Context) const
		{
			const FJsonObj* Value = nullptr;
			if (!Obj.IsValid() || !Obj->TryGetObjectField(Key, Value) || !Value || !Value->IsValid())
			{
				Error(Join(Context, Key), TEXT("missing or not an object"));
				return nullptr;
			}
			return *Value;
		}

		const FJsonArr* Array(const FJsonObj& Obj, const TCHAR* Key, const FString& Context) const
		{
			const FJsonArr* Value = nullptr;
			if (!Obj.IsValid() || !Obj->TryGetArrayField(Key, Value) || !Value)
			{
				Error(Join(Context, Key), TEXT("missing or not an array"));
				return nullptr;
			}
			return Value;
		}

		/** An object whose fields are all numbers, e.g. { "town": 24 }. */
		TMap<FName, double> NumberMap(const FJsonObj& Obj, const TCHAR* Key, const FString& Context) const
		{
			TMap<FName, double> Result;
			const FJsonObj Map = Object(Obj, Key, Context);
			if (!Map.IsValid())
			{
				return Result;
			}
			for (const auto& Pair : Map->Values)
			{
				const FString Name = KeyToString(Pair.Key);
				const FString Path = Join(Join(Context, Key), *Name);
				double Value = 0.0;
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetNumber(Value))
				{
					Error(Path, TEXT("not a number"));
					continue;
				}
				if (Value < 0.0)
				{
					Error(Path, FString::Printf(TEXT("negative value %g"), Value));
				}
				Result.Add(FName(*Name), Value);
			}
			return Result;
		}

		FString File;
		TArray<FString>& Errors;
	};

	FJsonObj ParseRoot(const FString& File, const FString& Text, TArray<FString>& Errors)
	{
		FJsonObj Root;
		const TSharedRef<TJsonReader<TCHAR>> JsonReader = TJsonReaderFactory<TCHAR>::Create(Text);
		if (!FJsonSerializer::Deserialize(JsonReader, Root) || !Root.IsValid())
		{
			Errors.Add(FString::Printf(TEXT("%s.json: not valid JSON (%s)"), *File, *JsonReader->GetErrorMessage()));
			return nullptr;
		}
		// Every saved or loaded structure is versioned (GAME_SPEC 11.4).
		FReader(File, Errors).Int(Root, TEXT("version"), FString());
		return Root;
	}

	FString Idx(const TCHAR* ArrayName, int32 Index)
	{
		return FString::Printf(TEXT("%s[%d]"), ArrayName, Index);
	}

	void ParseServer(const FJsonObj& Root, FSVServerSettings& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("server"), Errors);
		const double Seed = R.Number(Root, TEXT("world_seed"), FString());
		Out.WorldSeed = static_cast<uint64>(Seed);
		Out.TimeScale = R.Number(Root, TEXT("time_scale"), FString());
		Out.ZoneSizeMeters = R.Number(Root, TEXT("zone_size_m"), FString());
		Out.VoidMinutes = R.Number(Root, TEXT("void_minutes"), FString());
		Out.FadeMinutes = R.Number(Root, TEXT("fade_minutes"), FString());
		Out.FadeMinRealSeconds = R.Number(Root, TEXT("fade_min_real_seconds"), FString());
		Out.ZoneLifetimeHours = R.NumberMap(Root, TEXT("zone_lifetime_hours"), FString());
		Out.DayCycleMinutes = R.Number(Root, TEXT("day_cycle_minutes"), FString());
		Out.DayMinutes = R.Number(Root, TEXT("day_minutes"), FString());
		Out.LogoutBodySeconds = R.Number(Root, TEXT("logout_body_seconds"), FString());
		Out.PvpFlagSeconds = R.Number(Root, TEXT("pvp_flag_seconds"), FString());
		Out.PlotExpiryDays = R.Number(Root, TEXT("plot_expiry_days"), FString());
		Out.MaxPlayers = R.Int(Root, TEXT("max_players"), FString());
		Out.Port = R.Int(Root, TEXT("port"), FString());

		if (Out.TimeScale <= 0.0) { R.Error(TEXT("time_scale"), TEXT("must be greater than 0")); }
		if (Out.ZoneSizeMeters <= 0.0) { R.Error(TEXT("zone_size_m"), TEXT("must be greater than 0")); }
		if (Out.DayCycleMinutes <= 0.0) { R.Error(TEXT("day_cycle_minutes"), TEXT("must be greater than 0")); }
		if (Out.DayMinutes > Out.DayCycleMinutes) { R.Error(TEXT("day_minutes"), TEXT("longer than day_cycle_minutes")); }
		if (Out.MaxPlayers < 1) { R.Error(TEXT("max_players"), TEXT("must be at least 1")); }
		if (Out.Port < 1 || Out.Port > 65535) { R.Error(TEXT("port"), TEXT("must be 1-65535")); }
		for (const TPair<FName, double>& Pair : Out.ZoneLifetimeHours)
		{
			if (Pair.Value <= 0.0) { R.Error(FString::Printf(TEXT("zone_lifetime_hours.%s"), *Pair.Key.ToString()), TEXT("must be greater than 0")); }
		}
	}

	void ParseZones(const FJsonObj& Root, FSVZoneData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("zones"), Errors);
		if (const FJsonObj Life = R.Object(Root, TEXT("lifecycle"), FString()))
		{
			Out.SettledAt = R.Number(Life, TEXT("settled_at"), TEXT("lifecycle"));
			Out.OverrunAt = R.Number(Life, TEXT("overrun_at"), TEXT("lifecycle"));
			Out.CriticalAt = R.Number(Life, TEXT("critical_at"), TEXT("lifecycle"));
			if (!(0.0 < Out.SettledAt && Out.SettledAt < Out.OverrunAt && Out.OverrunAt < Out.CriticalAt && Out.CriticalAt < 1.0))
			{
				R.Error(TEXT("lifecycle"), TEXT("thresholds out of order: need 0 < settled_at < overrun_at < critical_at < 1"));
			}
		}
		if (const FJsonArr* Types = R.Array(Root, TEXT("types"), FString()))
		{
			TSet<FName> Seen;
			for (int32 I = 0; I < Types->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("types"), I);
				const FJsonObj Obj = (*Types)[I].IsValid() ? (*Types)[I]->AsObject() : nullptr;
				FSVZoneTypeDef Def;
				Def.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				Def.Loot = FName(*R.String(Obj, TEXT("loot"), Ctx));
				Def.PopulationAt1000m = R.Int(Obj, TEXT("population_at_1000m"), Ctx);
				Def.bPrototype = FReader::OptionalBool(Obj, TEXT("prototype"), false);
				Def.bPermanent = FReader::OptionalBool(Obj, TEXT("permanent"), false);
				Def.bDeadZone = FReader::OptionalBool(Obj, TEXT("dead_zone"), false);
				Def.StabilityDrainMultiplier = R.OptionalNumber(Obj, TEXT("stability_drain_multiplier"), Ctx, 1.0);
				Def.bEchoesCanEnter = FReader::OptionalBool(Obj, TEXT("echoes_can_enter"), true);
				if (Seen.Contains(Def.Id)) { R.Error(Ctx, FString::Printf(TEXT("duplicate id '%s'"), *Def.Id.ToString())); }
				Seen.Add(Def.Id);
				Out.Types.Add(Def);
			}
		}
	}

	void ParseEchoes(const FJsonObj& Root, FSVEchoData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("echoes"), Errors);
		Out.WeakPointMultiplier = R.Number(Root, TEXT("weak_point_multiplier"), FString());
		Out.MaxWardensPerZone = R.Int(Root, TEXT("max_wardens_per_zone"), FString());
		Out.MaxApexPerZone = R.Int(Root, TEXT("max_apex_per_zone"), FString());

		if (const FJsonArr* Stages = R.Array(Root, TEXT("stages"), FString()))
		{
			for (int32 I = 0; I < Stages->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("stages"), I);
				const FJsonObj Obj = (*Stages)[I].IsValid() ? (*Stages)[I]->AsObject() : nullptr;
				FSVEchoStageDef Def;
				Def.Stage = R.Int(Obj, TEXT("stage"), Ctx);
				Def.Name = R.String(Obj, TEXT("name"), Ctx);
				Def.Biomass = R.Number(Obj, TEXT("biomass"), Ctx);
				Def.HP = R.Number(Obj, TEXT("hp"), Ctx);
				Def.Armour = R.Number(Obj, TEXT("armour"), Ctx);
				Def.Damage = R.Number(Obj, TEXT("damage"), Ctx);
				Def.SpeedMps = R.Number(Obj, TEXT("speed_mps"), Ctx);
				Def.Catalyst = R.Int(Obj, TEXT("catalyst"), Ctx);
				Def.VisualId = FName(*R.String(Obj, TEXT("visual_id"), Ctx));

				if (Def.Stage != I + 1) { R.Error(Ctx, FString::Printf(TEXT("stages must be numbered 1, 2, 3... in order; expected %d, got %d"), I + 1, Def.Stage)); }
				if (Def.Armour >= 1.0) { R.Error(Ctx + TEXT(".armour"), TEXT("must be a fraction below 1")); }
				if (Def.HP <= 0.0) { R.Error(Ctx + TEXT(".hp"), TEXT("must be greater than 0")); }
				if (Def.SpeedMps <= 0.0) { R.Error(Ctx + TEXT(".speed_mps"), TEXT("must be greater than 0")); }
				if (I == 0 && Def.Biomass != 0.0) { R.Error(Ctx + TEXT(".biomass"), TEXT("the first stage must start at 0")); }
				if (I > 0 && Def.Biomass <= Out.Stages.Last().Biomass) { R.Error(Ctx + TEXT(".biomass"), TEXT("thresholds out of order: must be greater than the previous stage")); }
				Out.Stages.Add(Def);
			}
			if (Out.Stages.IsEmpty()) { R.Error(TEXT("stages"), TEXT("needs at least one stage")); }
		}

		if (const FJsonObj Limits = R.Object(Root, TEXT("home_stage_limits"), FString()))
		{
			static const TCHAR* Order[] = { TEXT("fresh"), TEXT("settled"), TEXT("overrun"), TEXT("critical") };
			int32 Previous = 0;
			for (const TCHAR* State : Order)
			{
				const int32 Limit = R.Int(Limits, State, TEXT("home_stage_limits"));
				if (Limit < 1 || Limit > Out.Stages.Num()) { R.Error(FString::Printf(TEXT("home_stage_limits.%s"), State), TEXT("must name an existing stage")); }
				if (Limit < Previous) { R.Error(FString::Printf(TEXT("home_stage_limits.%s"), State), TEXT("thresholds out of order: limits must not fall as a zone ages")); }
				Previous = Limit;
				Out.HomeStageLimits.Add(FName(State), Limit);
			}
		}
	}

	void ParseBiomass(const FJsonObj& Root, FSVBiomassData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("biomass"), Errors);
		Out.Sources = R.NumberMap(Root, TEXT("sources"), FString());
		Out.EchoFraction = R.Number(Root, TEXT("echo_fraction"), FString());
		Out.EchoMinimum = R.Number(Root, TEXT("echo_minimum"), FString());
		if (Out.EchoFraction > 1.0) { R.Error(TEXT("echo_fraction"), TEXT("must be 0-1")); }
	}

	void ParseProgression(const FJsonObj& Root, FSVProgressionData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("progression"), Errors);
		Out.LivesStartRemaining = R.Int(Root, TEXT("lives_start_remaining"), FString());
		Out.LivesMaxRemaining = R.Int(Root, TEXT("lives_max_remaining"), FString());
		Out.AttributeStart = R.Int(Root, TEXT("attribute_start"), FString());
		Out.AttributeCap = R.Int(Root, TEXT("attribute_cap"), FString());
		Out.LevelDivisor = R.Int(Root, TEXT("level_divisor"), FString());
		Out.CostCoefficient = R.Number(Root, TEXT("cost_coefficient"), FString());
		Out.CostExponent = R.Number(Root, TEXT("cost_exponent"), FString());

		if (Out.LivesStartRemaining > Out.LivesMaxRemaining) { R.Error(TEXT("lives_start_remaining"), TEXT("greater than lives_max_remaining")); }
		if (Out.AttributeStart > Out.AttributeCap) { R.Error(TEXT("attribute_start"), TEXT("greater than attribute_cap")); }
		if (Out.LevelDivisor < 1) { R.Error(TEXT("level_divisor"), TEXT("must be at least 1")); }

		if (const FJsonArr* Attributes = R.Array(Root, TEXT("attributes"), FString()))
		{
			for (int32 I = 0; I < Attributes->Num(); ++I)
			{
				FString Name;
				if (!(*Attributes)[I].IsValid() || !(*Attributes)[I]->TryGetString(Name) || Name.IsEmpty())
				{
					R.Error(Idx(TEXT("attributes"), I), TEXT("not a string"));
					continue;
				}
				if (Out.Attributes.Contains(FName(*Name))) { R.Error(Idx(TEXT("attributes"), I), TEXT("duplicate attribute")); }
				Out.Attributes.Add(FName(*Name));
			}
		}

		if (const FJsonArr* Kill = R.Array(Root, TEXT("kill_progress_by_stage"), FString()))
		{
			for (int32 I = 0; I < Kill->Num(); ++I)
			{
				double Value = 0.0;
				if (!(*Kill)[I].IsValid() || !(*Kill)[I]->TryGetNumber(Value)) { R.Error(Idx(TEXT("kill_progress_by_stage"), I), TEXT("not a number")); }
				else if (Value < 0.0) { R.Error(Idx(TEXT("kill_progress_by_stage"), I), FString::Printf(TEXT("negative value %g"), Value)); }
				Out.KillProgressByStage.Add(Value);
			}
		}

		for (const TPair<FName, double>& Pair : R.NumberMap(Root, TEXT("stage_attribute_cutoff"), FString()))
		{
			const int32 Stage = FCString::Atoi(*Pair.Key.ToString());
			if (Stage < 1) { R.Error(FString::Printf(TEXT("stage_attribute_cutoff.%s"), *Pair.Key.ToString()), TEXT("key must be a stage number")); }
			Out.StageAttributeCutoff.Add(Stage, static_cast<int32>(Pair.Value));
		}

		if (const FJsonObj Running = R.Object(Root, TEXT("running_hit"), FString()))
		{
			Out.RunningHitSprintDistanceMeters = R.Number(Running, TEXT("sprint_distance_m"), TEXT("running_hit"));
			Out.RunningHitWindowSeconds = R.Number(Running, TEXT("window_seconds"), TEXT("running_hit"));
		}

		if (const FJsonObj Splits = R.Object(Root, TEXT("method_splits"), FString()))
		{
			for (const auto& Pair : Splits->Values)
			{
				const FString Method = KeyToString(Pair.Key);
				const FJsonObj MethodObj = Splits;
				TMap<FName, double> Shares = R.NumberMap(MethodObj, *Method, TEXT("method_splits"));
				double Sum = 0.0;
				for (const TPair<FName, double>& Share : Shares)
				{
					Sum += Share.Value;
					if (!Out.Attributes.Contains(Share.Key))
					{
						R.Error(FString::Printf(TEXT("method_splits.%s.%s"), *Method, *Share.Key.ToString()), TEXT("missing reference: not a known attribute"));
					}
				}
				if (!FMath::IsNearlyEqual(Sum, 1.0, 0.001))
				{
					R.Error(FString::Printf(TEXT("method_splits.%s"), *Method), FString::Printf(TEXT("shares sum to %g, must be 1"), Sum));
				}
				Out.MethodSplits.Add(FName(*Method), MoveTemp(Shares));
			}
		}
	}

	void ParseSun(const FJsonObj& Root, FSVSunData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("sun"), Errors);
		Out.ExposureMax = R.Number(Root, TEXT("exposure_max"), FString());
		Out.BaseMinutesToTurn = R.Number(Root, TEXT("base_minutes_to_turn"), FString());
		Out.ExposureRates = R.NumberMap(Root, TEXT("exposure_rates"), FString());
		Out.PersonRateVariance = R.Number(Root, TEXT("person_rate_variance"), FString());
		Out.NightBiomassMultiplier = R.Number(Root, TEXT("night_biomass_multiplier"), FString());
		if (Out.BaseMinutesToTurn <= 0.0) { R.Error(TEXT("base_minutes_to_turn"), TEXT("must be greater than 0")); }
		if (Out.PersonRateVariance >= 1.0) { R.Error(TEXT("person_rate_variance"), TEXT("must be below 1")); }
		for (const TCHAR* Needed : { TEXT("day_outdoors"), TEXT("day_indoors"), TEXT("night") })
		{
			if (!Out.ExposureRates.Contains(FName(Needed))) { R.Error(FString::Printf(TEXT("exposure_rates.%s"), Needed), TEXT("missing")); }
		}
	}

	void ParsePlayer(const FJsonObj& Root, FSVPlayerData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("player"), Errors);
		Out.CapsuleRadiusCm = R.Number(Root, TEXT("capsule_radius_cm"), FString());
		Out.CapsuleHalfHeightCm = R.Number(Root, TEXT("capsule_half_height_cm"), FString());
		Out.EyeHeightCm = R.Number(Root, TEXT("eye_height_cm"), FString());
		Out.WalkSpeedMps = R.Number(Root, TEXT("walk_speed_mps"), FString());
		Out.SprintSpeedMps = R.Number(Root, TEXT("sprint_speed_mps"), FString());
		Out.VisualId = FName(*R.String(Root, TEXT("visual_id"), FString()));
		if (Out.CapsuleRadiusCm <= 0.0) { R.Error(TEXT("capsule_radius_cm"), TEXT("must be greater than 0")); }
		if (Out.CapsuleHalfHeightCm < Out.CapsuleRadiusCm) { R.Error(TEXT("capsule_half_height_cm"), TEXT("must be at least capsule_radius_cm")); }
		if (Out.EyeHeightCm <= 0.0 || Out.EyeHeightCm > 2.0 * Out.CapsuleHalfHeightCm) { R.Error(TEXT("eye_height_cm"), TEXT("must be inside the capsule height")); }
		if (Out.WalkSpeedMps <= 0.0) { R.Error(TEXT("walk_speed_mps"), TEXT("must be greater than 0")); }
		if (Out.SprintSpeedMps < Out.WalkSpeedMps) { R.Error(TEXT("sprint_speed_mps"), TEXT("must be at least walk_speed_mps")); }
	}

	void ParseVisuals(const FJsonObj& Root, TArray<FSVVisualDef>& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("visuals"), Errors);
		const FJsonArr* Items = R.Array(Root, TEXT("visuals"), FString());
		if (!Items)
		{
			return;
		}
		TSet<FName> Seen;
		for (int32 I = 0; I < Items->Num(); ++I)
		{
			const FString Ctx = Idx(TEXT("visuals"), I);
			const FJsonObj Obj = (*Items)[I].IsValid() ? (*Items)[I]->AsObject() : nullptr;
			FSVVisualDef Def;
			Def.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
			Def.Mesh = R.String(Obj, TEXT("mesh"), Ctx);
			Def.Material = R.String(Obj, TEXT("material"), Ctx);
			Def.bFitToCollision = FReader::OptionalBool(Obj, TEXT("fit_to_collision"), false);
			Def.bShowLabel = FReader::OptionalBool(Obj, TEXT("label"), false);
			if (const FJsonArr* Color = R.Array(Obj, TEXT("color"), Ctx))
			{
				double C[4] = { 0.0, 0.0, 0.0, 1.0 };
				if (Color->Num() < 3 || Color->Num() > 4)
				{
					R.Error(Ctx + TEXT(".color"), TEXT("needs 3 or 4 numbers"));
				}
				for (int32 C_I = 0; C_I < FMath::Min(Color->Num(), 4); ++C_I)
				{
					if (!(*Color)[C_I].IsValid() || !(*Color)[C_I]->TryGetNumber(C[C_I]) || C[C_I] < 0.0)
					{
						R.Error(Ctx + TEXT(".color"), TEXT("entries must be non-negative numbers"));
					}
				}
				Def.Color = FLinearColor(static_cast<float>(C[0]), static_cast<float>(C[1]), static_cast<float>(C[2]), static_cast<float>(C[3]));
			}
			if (Seen.Contains(Def.Id)) { R.Error(Ctx, FString::Printf(TEXT("duplicate id '%s'"), *Def.Id.ToString())); }
			Seen.Add(Def.Id);
			Out.Add(Def);
		}
	}

	void ParseLootTables(const FJsonObj& Root, TArray<FSVLootTable>& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("loot_tables"), Errors);
		const FJsonArr* Tables = R.Array(Root, TEXT("tables"), FString());
		if (!Tables)
		{
			return;
		}
		for (int32 I = 0; I < Tables->Num(); ++I)
		{
			const FString Ctx = Idx(TEXT("tables"), I);
			const FJsonObj Obj = (*Tables)[I].IsValid() ? (*Tables)[I]->AsObject() : nullptr;
			FSVLootTable Table;
			Table.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
			double Total = 0.0;
			if (const FJsonArr* Entries = R.Array(Obj, TEXT("entries"), Ctx))
			{
				for (int32 E = 0; E < Entries->Num(); ++E)
				{
					const FString EntryCtx = FString::Printf(TEXT("%s.entries[%d]"), *Ctx, E);
					const FJsonObj EntryObj = (*Entries)[E].IsValid() ? (*Entries)[E]->AsObject() : nullptr;
					FSVLootEntry Entry;
					Entry.Item = FName(*R.String(EntryObj, TEXT("item"), EntryCtx));
					Entry.Weight = R.Number(EntryObj, TEXT("weight"), EntryCtx);
					Total += FMath::Max(Entry.Weight, 0.0);
					Table.Entries.Add(Entry);
				}
			}
			if (Total <= 0.0)
			{
				R.Error(Ctx, FString::Printf(TEXT("loot table '%s' has no weight"), *Table.Id.ToString()));
			}
			Out.Add(MoveTemp(Table));
		}
	}

	/** Checks references between files (missing references). */
	void CrossValidate(const FSVGameData& Data, TArray<FString>& Errors)
	{
		for (const TPair<FName, double>& Pair : Data.Server.ZoneLifetimeHours)
		{
			if (!Data.Zones.FindType(Pair.Key))
			{
				Errors.Add(FString::Printf(TEXT("server.json: zone_lifetime_hours.%s: missing reference: no such zone type in zones.json"), *Pair.Key.ToString()));
			}
		}
		for (const FSVZoneTypeDef& Type : Data.Zones.Types)
		{
			if (!Type.bPermanent && !Type.bDeadZone && !Data.Server.ZoneLifetimeHours.Contains(Type.Id))
			{
				Errors.Add(FString::Printf(TEXT("zones.json: type '%s': missing reference: no lifetime in server.json zone_lifetime_hours"), *Type.Id.ToString()));
			}
		}
		for (const FSVEchoStageDef& Stage : Data.Echoes.Stages)
		{
			if (!Data.FindVisual(Stage.VisualId))
			{
				Errors.Add(FString::Printf(TEXT("echoes.json: stage %d visual_id '%s': missing reference: not in visuals.json"), Stage.Stage, *Stage.VisualId.ToString()));
			}
		}
		if (!Data.Player.VisualId.IsNone() && !Data.FindVisual(Data.Player.VisualId))
		{
			Errors.Add(FString::Printf(TEXT("player.json: visual_id '%s': missing reference: not in visuals.json"), *Data.Player.VisualId.ToString()));
		}
		if (Data.Progression.KillProgressByStage.Num() != Data.Echoes.Stages.Num())
		{
			Errors.Add(FString::Printf(TEXT("progression.json: kill_progress_by_stage has %d entries but echoes.json has %d stages"),
				Data.Progression.KillProgressByStage.Num(), Data.Echoes.Stages.Num()));
		}
		for (const TPair<int32, int32>& Pair : Data.Progression.StageAttributeCutoff)
		{
			if (!Data.FindEchoStage(Pair.Key))
			{
				Errors.Add(FString::Printf(TEXT("progression.json: stage_attribute_cutoff.%d: missing reference: no such stage in echoes.json"), Pair.Key));
			}
		}
	}

	struct FGlobalState
	{
		FSVGameData Data;
		TArray<FString> Errors;
		bool bLoaded = false;
		bool bValid = false;
	};

	FGlobalState& Global()
	{
		static FGlobalState State;
		return State;
	}
}

const FSVZoneTypeDef* FSVZoneData::FindType(FName Id) const
{
	return Types.FindByPredicate([Id](const FSVZoneTypeDef& Def) { return Def.Id == Id; });
}

const TArray<FString>& FSVGameData::RequiredFiles()
{
	static const TArray<FString> Files = {
		TEXT("server"), TEXT("zones"), TEXT("echoes"), TEXT("biomass"), TEXT("progression"), TEXT("sun"), TEXT("player"), TEXT("visuals")
	};
	return Files;
}

const TArray<FString>& FSVGameData::OptionalFiles()
{
	static const TArray<FString> Files = { TEXT("loot_tables") };
	return Files;
}

FString FSVGameData::DefaultDataDirectory()
{
	FString Dir;
	if (!FParse::Value(FCommandLine::Get(), TEXT("SVDataDir="), Dir))
	{
		Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("Data"));
	}
	return FPaths::ConvertRelativePathToFull(Dir);
}

bool FSVGameData::LoadFromDirectory(const FString& Directory, TArray<FString>& OutErrors)
{
	TMap<FString, FString> Contents;
	for (const FString& Name : RequiredFiles())
	{
		const FString Path = FPaths::Combine(Directory, Name + TEXT(".json"));
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			OutErrors.Add(FString::Printf(TEXT("%s.json: missing file (looked in %s)"), *Name, *Directory));
			continue;
		}
		Contents.Add(Name, MoveTemp(Text));
	}
	for (const FString& Name : OptionalFiles())
	{
		const FString Path = FPaths::Combine(Directory, Name + TEXT(".json"));
		FString Text;
		if (IFileManager::Get().FileExists(*Path) && FFileHelper::LoadFileToString(Text, *Path))
		{
			Contents.Add(Name, MoveTemp(Text));
		}
	}
	const int32 ErrorsBefore = OutErrors.Num();
	const bool bParsed = LoadFromStrings(Contents, OutErrors);
	return bParsed && OutErrors.Num() == ErrorsBefore;
}

bool FSVGameData::LoadFromStrings(const TMap<FString, FString>& FileContents, TArray<FString>& OutErrors)
{
	*this = FSVGameData();
	const int32 ErrorsBefore = OutErrors.Num();

	auto Root = [&](const TCHAR* Name) -> FJsonObj
	{
		const FString* Text = FileContents.Find(Name);
		if (!Text)
		{
			if (RequiredFiles().Contains(Name))
			{
				OutErrors.Add(FString::Printf(TEXT("%s.json: missing file"), Name));
			}
			return nullptr;
		}
		return ParseRoot(Name, *Text, OutErrors);
	};

	if (const FJsonObj J = Root(TEXT("server"))) { ParseServer(J, Server, OutErrors); }
	if (const FJsonObj J = Root(TEXT("zones"))) { ParseZones(J, Zones, OutErrors); }
	if (const FJsonObj J = Root(TEXT("visuals"))) { ParseVisuals(J, Visuals, OutErrors); }
	if (const FJsonObj J = Root(TEXT("echoes"))) { ParseEchoes(J, Echoes, OutErrors); }
	if (const FJsonObj J = Root(TEXT("biomass"))) { ParseBiomass(J, Biomass, OutErrors); }
	if (const FJsonObj J = Root(TEXT("progression"))) { ParseProgression(J, Progression, OutErrors); }
	if (const FJsonObj J = Root(TEXT("sun"))) { ParseSun(J, Sun, OutErrors); }
	if (const FJsonObj J = Root(TEXT("player"))) { ParsePlayer(J, Player, OutErrors); }
	if (const FJsonObj J = Root(TEXT("loot_tables"))) { ParseLootTables(J, LootTables, OutErrors); }

	CrossValidate(*this, OutErrors);
	return OutErrors.Num() == ErrorsBefore;
}

const FSVVisualDef* FSVGameData::FindVisual(FName Id) const
{
	return Visuals.FindByPredicate([Id](const FSVVisualDef& Def) { return Def.Id == Id; });
}

const FSVEchoStageDef* FSVGameData::FindEchoStage(int32 Stage) const
{
	return Echoes.Stages.FindByPredicate([Stage](const FSVEchoStageDef& Def) { return Def.Stage == Stage; });
}

const FSVGameData& FSVGameData::Get()
{
	if (!Global().bLoaded)
	{
		ReloadGlobal();
	}
	return Global().Data;
}

bool FSVGameData::IsGlobalValid()
{
	Get();
	return Global().bValid;
}

const TArray<FString>& FSVGameData::GlobalErrors()
{
	Get();
	return Global().Errors;
}

bool FSVGameData::ReloadGlobal()
{
	FGlobalState& State = Global();
	const FString Dir = DefaultDataDirectory();
	State.Errors.Reset();
	State.bValid = State.Data.LoadFromDirectory(Dir, State.Errors);
	State.bLoaded = true;
	if (State.bValid)
	{
		UE_LOG(LogSolarVoidData, Log, TEXT("Loaded game data from %s"), *Dir);
	}
	else
	{
		for (const FString& Error : State.Errors)
		{
			UE_LOG(LogSolarVoidData, Error, TEXT("%s"), *Error);
		}
		UE_LOG(LogSolarVoidData, Error, TEXT("Game data in %s is invalid (%d errors)."), *Dir, State.Errors.Num());
	}
	return State.bValid;
}
