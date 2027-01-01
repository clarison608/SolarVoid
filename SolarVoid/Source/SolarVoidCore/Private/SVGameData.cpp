#include "SVGameData.h"
#include "SVInventory.h"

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

		/** A two-number array [min, max] with min <= max. */
		FSVIntRange Range(const FJsonObj& Obj, const TCHAR* Key, const FString& Context) const
		{
			FSVIntRange Result;
			const FJsonArr* Values = Array(Obj, Key, Context);
			if (!Values)
			{
				return Result;
			}
			double A = 0.0;
			double B = 0.0;
			if (Values->Num() != 2 || !(*Values)[0].IsValid() || !(*Values)[1].IsValid() || !(*Values)[0]->TryGetNumber(A) || !(*Values)[1]->TryGetNumber(B))
			{
				Error(Join(Context, Key), TEXT("must be [min, max]"));
				return Result;
			}
			if (A < 0.0 || B < 0.0) { Error(Join(Context, Key), TEXT("negative value")); }
			if (A > B) { Error(Join(Context, Key), TEXT("thresholds out of order: min greater than max")); }
			Result.Min = static_cast<int32>(A);
			Result.Max = static_cast<int32>(B);
			return Result;
		}

		/** An array of non-empty strings. */
		TArray<FName> NameArray(const FJsonObj& Obj, const TCHAR* Key, const FString& Context) const
		{
			TArray<FName> Result;
			if (const FJsonArr* Values = Array(Obj, Key, Context))
			{
				for (int32 I = 0; I < Values->Num(); ++I)
				{
					FString Value;
					if (!(*Values)[I].IsValid() || !(*Values)[I]->TryGetString(Value) || Value.IsEmpty())
					{
						Error(FString::Printf(TEXT("%s[%d]"), *Join(Context, Key), I), TEXT("not a string"));
						continue;
					}
					Result.Add(FName(*Value));
				}
			}
			return Result;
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
		Out.PvpGraceSeconds = R.Number(Root, TEXT("pvp_grace_seconds"), FString());
		Out.PvpFirstShotMemorySeconds = R.Number(Root, TEXT("pvp_first_shot_memory_seconds"), FString());
		Out.GroupMaxPlayers = R.Int(Root, TEXT("group_max_players"), FString());
		Out.GroupInviteSeconds = R.Number(Root, TEXT("group_invite_seconds"), FString());
		Out.MarkerSeconds = R.Number(Root, TEXT("marker_seconds"), FString());
		Out.SaveIntervalSeconds = R.Number(Root, TEXT("save_interval_seconds"), FString());
		if (Out.PvpFlagSeconds <= 0.0) { R.Error(TEXT("pvp_flag_seconds"), TEXT("must be greater than 0")); }
		if (Out.GroupMaxPlayers < 2) { R.Error(TEXT("group_max_players"), TEXT("must be at least 2")); }
		if (Out.SaveIntervalSeconds <= 0.0) { R.Error(TEXT("save_interval_seconds"), TEXT("must be greater than 0")); }
		Out.PlotExpiryDays = R.Number(Root, TEXT("plot_expiry_days"), FString());
		Out.MaxPlayers = R.Int(Root, TEXT("max_players"), FString());
		Out.Port = R.Int(Root, TEXT("port"), FString());
		if (const FJsonObj World = R.Object(Root, TEXT("world_service"), FString()))
		{
			const FString C = TEXT("world_service");
			Out.WorldServicePort = R.Int(World, TEXT("port"), C);
			Out.WorldLockSeconds = R.Number(World, TEXT("lock_s"), C);
			Out.WorldRenewSeconds = R.Number(World, TEXT("renew_s"), C);
			Out.WorldRetrySeconds = R.Number(World, TEXT("retry_s"), C);
			Out.WorldRequestTimeoutSeconds = R.Number(World, TEXT("request_timeout_s"), C);
			Out.WorldStartupWaitSeconds = R.Number(World, TEXT("startup_wait_s"), C);
			if (Out.WorldServicePort < 1 || Out.WorldServicePort > 65535) { R.Error(TEXT("world_service.port"), TEXT("must be 1-65535")); }
			if (Out.WorldRenewSeconds <= 0.0 || Out.WorldLockSeconds < Out.WorldRenewSeconds * 2.0) { R.Error(TEXT("world_service.lock_s"), TEXT("thresholds out of order: need 0 < renew_s and lock_s >= 2 x renew_s")); }
			if (Out.WorldRetrySeconds <= 0.0 || Out.WorldRequestTimeoutSeconds <= 0.0 || Out.WorldStartupWaitSeconds <= 0.0) { R.Error(TEXT("world_service"), TEXT("retry_s, request_timeout_s and startup_wait_s must be above 0")); }
		}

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
		if (const FJsonObj G = R.Object(Root, TEXT("generation"), FString()))
		{
			const FString C = TEXT("generation");
			FSVGenerationSettings& S = Out.Generation;
			S.CellSizeM = R.Number(G, TEXT("cell_size_m"), C);
			S.SupportCellM = R.Number(G, TEXT("support_cell_m"), C);
			S.FloorHeightM = R.Number(G, TEXT("floor_height_m"), C);
			S.RegionBaseHeightM = R.Number(G, TEXT("region_base_height_m"), C);
			S.BorderBaseVariationM = R.Number(G, TEXT("border_base_variation_m"), C);
			S.BorderCliffMaxM = R.Number(G, TEXT("border_cliff_max_m"), C);
			S.BorderBandM = R.Number(G, TEXT("border_band_m"), C);
			S.CrossingHeightToleranceM = R.Number(G, TEXT("crossing_height_tolerance_m"), C);
			S.CrossingWidthM = R.Number(G, TEXT("crossing_width_m"), C);
			S.CrossingsMin = R.Int(G, TEXT("crossings_min"), C);
			S.CrossingsMax = R.Int(G, TEXT("crossings_max"), C);
			S.CrossingDepthM = R.Number(G, TEXT("crossing_depth_m"), C);
			S.CrossingRampM = R.Number(G, TEXT("crossing_ramp_m"), C);
			S.CrossingKeepoutM = R.Number(G, TEXT("crossing_keepout_m"), C);
			S.CornerMarginM = R.Number(G, TEXT("corner_margin_m"), C);
			S.NoiseBroadWavelengthM = R.Number(G, TEXT("noise_broad_wavelength_m"), C);
			S.NoiseDetailWavelengthM = R.Number(G, TEXT("noise_detail_wavelength_m"), C);
			S.DeadZoneNoiseM = R.Number(G, TEXT("dead_zone_noise_m"), C);
			S.WaterDepthFraction = R.Number(G, TEXT("water_depth_fraction"), C);
			S.WaterCrossingClearanceM = R.Number(G, TEXT("water_crossing_clearance_m"), C);
			S.RoadWidthM = R.Number(G, TEXT("road_width_m"), C);
			S.RoadBendM = R.Number(G, TEXT("road_bend_m"), C);
			S.HubJitterFraction = R.Number(G, TEXT("hub_jitter_fraction"), C);
			S.BuildingGapM = R.Number(G, TEXT("building_gap_m"), C);
			S.BuildingEdgeMarginM = R.Number(G, TEXT("building_edge_margin_m"), C);
			S.PlacementTries = R.Int(G, TEXT("placement_tries"), C);
			S.TreeRadiusM = R.Number(G, TEXT("tree_radius_m"), C);
			S.TreeHeightM = R.Range(G, TEXT("tree_height_m"), C);
			S.TreeSpacingM = R.Number(G, TEXT("tree_spacing_m"), C);
			if (const FJsonArr* V = R.Array(G, TEXT("vehicle_size_m"), C))
			{
				double W = 0.0, L = 0.0, H = 0.0;
				if (V->Num() != 3 || !(*V)[0]->TryGetNumber(W) || !(*V)[1]->TryGetNumber(L) || !(*V)[2]->TryGetNumber(H) || W <= 0.0 || L <= 0.0 || H <= 0.0)
				{
					R.Error(C + TEXT(".vehicle_size_m"), TEXT("must be [width, length, height], all greater than 0"));
				}
				S.VehicleSizeM = FVector(W, L, H);
			}
			S.CrateSizeM = R.Number(G, TEXT("crate_size_m"), C);
			S.FieldSizeM = R.Range(G, TEXT("field_size_m"), C);
			S.TankDiameterM = R.Number(G, TEXT("tank_diameter_m"), C);
			S.TankHeightM = R.Number(G, TEXT("tank_height_m"), C);
			S.FenceHeightM = R.Number(G, TEXT("fence_height_m"), C);
			S.FenceThicknessM = R.Number(G, TEXT("fence_thickness_m"), C);
			S.FenceInsetM = R.Number(G, TEXT("fence_inset_m"), C);
			S.FenceGateM = R.Number(G, TEXT("fence_gate_m"), C);
			S.FenceGateEveryM = R.Number(G, TEXT("fence_gate_every_m"), C);
			if (S.FieldSizeM.Min < 2 || S.TankDiameterM <= 0.0 || S.TankHeightM <= 0.0 || S.FenceHeightM <= 0.0 || S.FenceThicknessM <= 0.0 || S.FenceGateM <= 0.0 || S.FenceGateEveryM <= S.FenceGateM)
			{
				R.Error(C, TEXT("feature sizes: field_size_m at least 2, tank and fence sizes above 0, fence_gate_every_m above fence_gate_m"));
			}
			S.DeadZoneShapeSizeM = R.Range(G, TEXT("dead_zone_shape_size_m"), C);
			if (const FJsonArr* V = R.Array(G, TEXT("rubble_chunk_fraction"), C))
			{
				if (V->Num() != 2 || !(*V)[0]->TryGetNumber(S.RubbleChunkMin) || !(*V)[1]->TryGetNumber(S.RubbleChunkMax) || S.RubbleChunkMin <= 0.0 || S.RubbleChunkMin > S.RubbleChunkMax || S.RubbleChunkMax > 1.0)
				{
					R.Error(C + TEXT(".rubble_chunk_fraction"), TEXT("must be [min, max] with 0 < min <= max <= 1"));
				}
			}
			S.RubbleTiltDeg = R.Number(G, TEXT("rubble_tilt_deg"), C);
			S.GravityMps2 = R.Number(G, TEXT("gravity_mps2"), C);
			if (S.NoiseBroadWavelengthM <= 0.0 || S.NoiseDetailWavelengthM <= 0.0) { R.Error(C + TEXT(".noise_*_wavelength_m"), TEXT("must be greater than 0")); }
			if (S.GravityMps2 <= 0.0) { R.Error(C + TEXT(".gravity_mps2"), TEXT("must be greater than 0")); }
			if (S.PlacementTries < 1) { R.Error(C + TEXT(".placement_tries"), TEXT("must be at least 1")); }
			if (S.WaterDepthFraction > 1.0) { R.Error(C + TEXT(".water_depth_fraction"), TEXT("must be 0-1")); }
			S.MaxWalkSlopeDeg = R.Number(G, TEXT("max_walk_slope_deg"), C);
			S.MaxBuildingSlopeM = R.Number(G, TEXT("max_building_slope_m"), C);
			S.LootReachableFraction = R.Number(G, TEXT("loot_reachable_fraction"), C);
			S.FoundationBreakCells = R.Int(G, TEXT("foundation_break_cells"), C);
			S.MaxCantileverCells = R.Int(G, TEXT("max_cantilever_cells"), C);
			S.RubbleChunksPerCell = R.Int(G, TEXT("rubble_chunks_per_cell"), C);
			S.RubbleScatterM = R.Number(G, TEXT("rubble_scatter_m"), C);
			S.CollapseStaggerS = R.Number(G, TEXT("collapse_stagger_s"), C);
			S.SwapFrameBudgetMs = R.Number(G, TEXT("swap_frame_budget_ms"), C);
			S.SwapStepInstances = int32(R.Number(G, TEXT("swap_step_instances"), C));
			if (S.SwapFrameBudgetMs <= 0.0 || S.SwapStepInstances < 1)
			{
				R.Error(FReader::Join(C, TEXT("swap_frame_budget_ms")), TEXT("swap_frame_budget_ms must be above 0 and swap_step_instances at least 1"));
			}
			S.CollapseViewDistanceM = R.Number(G, TEXT("collapse_view_distance_m"), C);
			S.CollapseNoiseRadiusM = R.Number(G, TEXT("collapse_noise_radius_m"), C);
			S.MaxAttempts = R.Int(G, TEXT("max_attempts"), C);
			S.TimeBudgetS = R.Number(G, TEXT("time_budget_s"), C);
			S.MemoryBudgetMB = R.Number(G, TEXT("memory_budget_mb"), C);
			S.DeadZoneShapes = R.Int(G, TEXT("dead_zone_shapes"), C);
			{
				const FJsonObj LZ = R.Object(G, TEXT("large_zones"), C);
				const FString LC = C + TEXT(".large_zones");
				S.ReferenceZoneM = R.Number(LZ, TEXT("reference_zone_m"), LC);
				S.SettlementMaxM = R.Number(LZ, TEXT("settlement_max_m"), LC);
				S.SettlementPopulationShare = R.Number(LZ, TEXT("settlement_population_share"), LC);
				S.GroundTileCells = R.Int(LZ, TEXT("ground_tile_cells"), LC);
				if (S.ReferenceZoneM <= 0.0 || S.SettlementMaxM < S.ReferenceZoneM) { R.Error(LC, TEXT("reference_zone_m must be above 0 and settlement_max_m at least reference_zone_m")); }
				if (S.SettlementPopulationShare > 1.0) { R.Error(LC + TEXT(".settlement_population_share"), TEXT("must be 0-1")); }
				if (S.GroundTileCells < 8) { R.Error(LC + TEXT(".ground_tile_cells"), TEXT("must be at least 8")); }
				const FJsonObj ST = R.Object(G, TEXT("streaming"), C);
				const FString SC = C + TEXT(".streaming");
				S.StreamRadiusM = R.Number(ST, TEXT("radius_m"), SC);
				S.StreamDropExtraM = R.Number(ST, TEXT("drop_extra_m"), SC);
				S.StreamDropDelayS = R.Number(ST, TEXT("drop_delay_s"), SC);
				S.StreamRequestS = R.Number(ST, TEXT("request_s"), SC);
				S.MaxBodiesPerComponent = R.Int(ST, TEXT("max_bodies_per_component"), SC);
				if (S.MaxBodiesPerComponent < 1) { R.Error(SC, TEXT("max_bodies_per_component must be at least 1")); }
				if (S.StreamRadiusM <= 0.0 || S.StreamRequestS <= 0.0) { R.Error(SC, TEXT("radius_m and request_s must be above 0")); }
			}

			// GAME_SPEC 4.4 hard rules the data must allow.
			if (S.CellSizeM <= 0.0) { R.Error(C + TEXT(".cell_size_m"), TEXT("must be greater than 0")); }
			if (S.CellSizeM > 0.0 && (S.SupportCellM < S.CellSizeM || FMath::Frac(S.SupportCellM / S.CellSizeM) != 0.0)) { R.Error(C + TEXT(".support_cell_m"), TEXT("must be a whole multiple of cell_size_m")); }
			if (S.FloorHeightM <= 0.0) { R.Error(C + TEXT(".floor_height_m"), TEXT("must be greater than 0")); }
			if (S.CrossingsMin < 2) { R.Error(C + TEXT(".crossings_min"), TEXT("GAME_SPEC 4.4 needs at least 2 crossings per border")); }
			if (S.CrossingsMax < S.CrossingsMin) { R.Error(C + TEXT(".crossings_max"), TEXT("thresholds out of order: below crossings_min")); }
			if (S.CrossingWidthM < 8.0) { R.Error(C + TEXT(".crossing_width_m"), TEXT("GAME_SPEC 4.4 needs crossings at least 8 m wide")); }
			if (S.CrossingHeightToleranceM > 0.5) { R.Error(C + TEXT(".crossing_height_tolerance_m"), TEXT("GAME_SPEC 4.4 allows at most 0.5 m")); }
			if (S.BorderCliffMaxM > 15.0) { R.Error(C + TEXT(".border_cliff_max_m"), TEXT("GAME_SPEC 4.4 allows cliffs up to 15 m")); }
			if (S.BorderBaseVariationM * 2.0 >= S.BorderCliffMaxM) { R.Error(C + TEXT(".border_base_variation_m"), TEXT("twice the variation must be below border_cliff_max_m, or zone corners cannot satisfy both borders")); }
			if (S.CornerMarginM < S.CrossingWidthM * 0.5 + S.CrossingRampM) { R.Error(C + TEXT(".corner_margin_m"), TEXT("must be at least half the crossing width plus the crossing ramp")); }
			if (S.MaxAttempts < 1) { R.Error(C + TEXT(".max_attempts"), TEXT("must be at least 1")); }
			if (S.LootReachableFraction > 1.0) { R.Error(C + TEXT(".loot_reachable_fraction"), TEXT("must be 0-1")); }
			if (S.RubbleChunksPerCell < 1) { R.Error(C + TEXT(".rubble_chunks_per_cell"), TEXT("must be at least 1")); }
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
				if (Obj.IsValid() && Obj->HasField(TEXT("generation")))
				{
					const FJsonObj G = R.Object(Obj, TEXT("generation"), Ctx);
					const FString GCtx = Ctx + TEXT(".generation");
					FSVZoneGenParams& P = Def.Gen;
					Def.bHasGeneration = true;
					P.TerrainBroadM = R.Number(G, TEXT("terrain_broad_m"), GCtx);
					P.TerrainDetailM = R.Number(G, TEXT("terrain_detail_m"), GCtx);
					P.WaterChance = R.Number(G, TEXT("water_chance"), GCtx);
					P.Buildings = R.Range(G, TEXT("buildings"), GCtx);
					P.Floors = R.Range(G, TEXT("floors"), GCtx);
					P.FootprintCells = R.Range(G, TEXT("footprint_cells"), GCtx);
					P.CutBuildingChance = R.Number(G, TEXT("cut_building_chance"), GCtx);
					P.Materials = R.NameArray(G, TEXT("materials"), GCtx);
					P.Streets = R.Range(G, TEXT("streets"), GCtx);
					P.LootContainers = R.Range(G, TEXT("loot_containers"), GCtx);
					P.Props = R.Range(G, TEXT("props"), GCtx);
					P.Trees = R.Range(G, TEXT("trees"), GCtx);
					P.AnimalShare = R.Number(G, TEXT("animal_share"), GCtx);
					if (G.IsValid() && G->HasField(TEXT("features")))
					{
						const FJsonObj F = R.Object(G, TEXT("features"), GCtx);
						const FString FCtx = GCtx + TEXT(".features");
						P.VehicleShare = R.OptionalNumber(F, TEXT("vehicle_share"), FCtx, 0.4);
						if (F.IsValid() && F->HasField(TEXT("fields"))) { P.Fields = R.Range(F, TEXT("fields"), FCtx); }
						if (F.IsValid() && F->HasField(TEXT("tanks"))) { P.Tanks = R.Range(F, TEXT("tanks"), FCtx); }
						if (F.IsValid() && F->HasField(TEXT("fuel_stations"))) { P.FuelStations = R.Range(F, TEXT("fuel_stations"), FCtx); }
						P.bPerimeterFence = FReader::OptionalBool(F, TEXT("perimeter_fence"), false);
						if (P.VehicleShare < 0.0 || P.VehicleShare > 1.0) { R.Error(FCtx + TEXT(".vehicle_share"), TEXT("must be 0-1")); }
					}
					if (G.IsValid() && G->HasField(TEXT("outskirts")))
					{
						const FJsonObj O = R.Object(G, TEXT("outskirts"), GCtx);
						const FString OCtx = GCtx + TEXT(".outskirts");
						P.FarmhousesPerKm2 = R.Number(O, TEXT("farmhouses_per_km2"), OCtx);
						P.OutskirtTreesPerKm2 = R.Number(O, TEXT("trees_per_km2"), OCtx);
						P.OutskirtFieldsPerKm2 = R.Number(O, TEXT("fields_per_km2"), OCtx);
						P.OutskirtLootPerKm2 = R.Number(O, TEXT("loot_per_km2"), OCtx);
						P.OutskirtPropsPerKm2 = R.Number(O, TEXT("props_per_km2"), OCtx);
					}
					if (P.WaterChance > 1.0) { R.Error(GCtx + TEXT(".water_chance"), TEXT("must be 0-1")); }
					if (P.CutBuildingChance > 1.0) { R.Error(GCtx + TEXT(".cut_building_chance"), TEXT("must be 0-1")); }
					if (P.AnimalShare > 1.0) { R.Error(GCtx + TEXT(".animal_share"), TEXT("must be 0-1")); }
					if (P.Floors.Min < 1) { R.Error(GCtx + TEXT(".floors"), TEXT("at least 1 floor")); }
					if (P.FootprintCells.Min < 1) { R.Error(GCtx + TEXT(".footprint_cells"), TEXT("at least 1 cell")); }
					if (P.Buildings.Max > 0 && P.Materials.IsEmpty()) { R.Error(GCtx + TEXT(".materials"), TEXT("needs at least one material")); }
				}
				else if (!Def.bDeadZone)
				{
					R.Error(Ctx, TEXT("missing generation block (only dead zones may omit it)"));
				}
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
		Out.WeakPointTopFraction = R.Number(Root, TEXT("weak_point_top_fraction"), FString());
		if (Out.WeakPointTopFraction <= 0.0 || Out.WeakPointTopFraction >= 1.0) { R.Error(TEXT("weak_point_top_fraction"), TEXT("must be between 0 and 1")); }
		if (const FJsonObj D = R.Object(Root, TEXT("rare_drops"), FString()))
		{
			if (const FJsonArr* Chances = R.Array(D, TEXT("chance_by_stage"), TEXT("rare_drops")))
			{
				for (const TSharedPtr<FJsonValue>& V : *Chances)
				{
					double Chance = -1.0;
					if (!V.IsValid() || !V->TryGetNumber(Chance)) { Chance = -1.0; }
					Out.RareDropChance.Add(Chance);
				}
			}
			for (const double C : Out.RareDropChance)
			{
				if (C < 0.0 || C > 1.0) { R.Error(TEXT("rare_drops.chance_by_stage"), TEXT("every chance must be 0-1")); break; }
			}
			if (const FJsonArr* List = R.Array(D, TEXT("items"), TEXT("rare_drops")))
			{
				for (int32 I = 0; I < List->Num(); ++I)
				{
					const FString C = FString::Printf(TEXT("rare_drops.items[%d]"), I);
					const FJsonObj E = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
					FSVWeightedItem W;
					W.Item = FName(*R.String(E, TEXT("item"), C));
					W.Weight = R.Number(E, TEXT("weight"), C);
					if (W.Weight <= 0.0) { R.Error(C + TEXT(".weight"), TEXT("must be above 0")); }
					Out.RareDrops.Add(W);
				}
				if (List->IsEmpty()) { R.Error(TEXT("rare_drops.items"), TEXT("needs at least one item")); }
			}
		}
		Out.MaxWardensPerZone = R.Int(Root, TEXT("max_wardens_per_zone"), FString());
		Out.MaxApexPerZone = R.Int(Root, TEXT("max_apex_per_zone"), FString());
		if (const FJsonObj B = R.Object(Root, TEXT("stage_behaviour"), FString()))
		{
			Out.CommandRadiusM = R.Number(B, TEXT("command_radius_m"), TEXT("stage_behaviour"));
			Out.DetourFactor = R.Number(B, TEXT("detour_factor"), TEXT("stage_behaviour"));
			Out.RazeSearchM = R.Number(B, TEXT("raze_search_m"), TEXT("stage_behaviour"));
			if (Out.CommandRadiusM <= 0.0 || Out.DetourFactor < 1.0 || Out.RazeSearchM <= 0.0)
			{
				R.Error(TEXT("stage_behaviour"), TEXT("command_radius_m and raze_search_m must be above 0, detour_factor at least 1"));
			}
		}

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
				Def.CapsuleRadiusCm = R.Number(Obj, TEXT("capsule_radius_cm"), Ctx);
				Def.CapsuleHalfHeightCm = R.Number(Obj, TEXT("capsule_half_height_cm"), Ctx);
				if (Def.CapsuleRadiusCm <= 0.0 || Def.CapsuleHalfHeightCm < Def.CapsuleRadiusCm) { R.Error(Ctx + TEXT(".capsule_half_height_cm"), TEXT("capsule must have radius > 0 and half height >= radius")); }
				Def.StructureMultiplier = R.Number(Obj, TEXT("structure_multiplier"), Ctx);
				Def.bBreaksWalls = FReader::OptionalBool(Obj, TEXT("breaks_walls"), false);
				Def.bCommands = FReader::OptionalBool(Obj, TEXT("commands"), false);
				Def.bRazes = FReader::OptionalBool(Obj, TEXT("razes"), false);
				Def.LifeDropChance = R.OptionalNumber(Obj, TEXT("life_drop_chance"), Ctx, 0.0);
				if (Def.StructureMultiplier < 0.0) { R.Error(Ctx + TEXT(".structure_multiplier"), TEXT("must not be negative")); }
				if (Def.LifeDropChance < 0.0 || Def.LifeDropChance > 1.0) { R.Error(Ctx + TEXT(".life_drop_chance"), TEXT("must be a chance from 0 to 1")); }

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

		Out.MaxStageEnabled = R.Int(Root, TEXT("max_stage_enabled"), FString());
		if (Out.MaxStageEnabled < 1 || Out.MaxStageEnabled > Out.Stages.Num()) { R.Error(TEXT("max_stage_enabled"), TEXT("must name an existing stage")); }

		FSVEchoSimData& S = Out.Sim;
		if (const FJsonObj H = R.Object(Root, TEXT("hunger"), FString()))
		{
			const FString C = TEXT("hunger");
			S.HungerMax = R.Number(H, TEXT("max"), C);
			S.HungerMinutesToEmptyScaled = R.Number(H, TEXT("minutes_to_empty_scaled"), C);
			S.HungerStartFraction = R.Number(H, TEXT("start_fraction"), C);
			S.HungerPerBiomass = R.Number(H, TEXT("per_biomass"), C);
			S.HuntBelowFraction = R.Number(H, TEXT("hunt_below_fraction"), C);
			S.StarvingSenseMultiplier = R.Number(H, TEXT("starving_sense_multiplier"), C);
			if (S.HungerMax <= 0.0 || S.HungerMinutesToEmptyScaled <= 0.0) { R.Error(TEXT("hunger"), TEXT("max and minutes_to_empty_scaled must be greater than 0")); }
			if (S.HungerStartFraction > 1.0 || S.HuntBelowFraction > 1.0) { R.Error(TEXT("hunger"), TEXT("fractions must be 0-1")); }
		}
		if (const FJsonObj O = R.Object(Root, TEXT("senses"), FString()))
		{
			const FString C = TEXT("senses");
			S.SightRangeM = R.Number(O, TEXT("sight_range_m"), C);
			S.SightConeDeg = R.Number(O, TEXT("sight_cone_deg"), C);
			S.HearingMultiplier = R.Number(O, TEXT("hearing_multiplier"), C);
			S.SmellRangeM = R.Number(O, TEXT("smell_range_m"), C);
			S.FoodSearchRadiusM = R.Number(O, TEXT("food_search_radius_m"), C);
			if (S.SightConeDeg > 360.0) { R.Error(TEXT("senses.sight_cone_deg"), TEXT("must be 0-360")); }
		}
		if (const FJsonObj O = R.Object(Root, TEXT("combat"), FString()))
		{
			const FString C = TEXT("combat");
			S.AttackRangeM = R.Number(O, TEXT("attack_range_m"), C);
			S.AttackIntervalS = R.Number(O, TEXT("attack_interval_s"), C);
			S.FeedSecondsScaled = R.Number(O, TEXT("feed_seconds_scaled"), C);
			S.EncounterRadiusM = R.Number(O, TEXT("encounter_radius_m"), C);
		}
		if (const FJsonObj O = R.Object(Root, TEXT("pack"), FString()))
		{
			const FString C = TEXT("pack");
			S.KeepAwayM = R.Number(O, TEXT("keep_away_m"), C);
			S.FollowDistanceM = R.Number(O, TEXT("follow_distance_m"), C);
			S.FollowChance = R.Number(O, TEXT("follow_chance"), C);
			if (S.FollowDistanceM < S.KeepAwayM) { R.Error(TEXT("pack.follow_distance_m"), TEXT("thresholds out of order: must be at least keep_away_m")); }
			if (S.FollowChance > 1.0) { R.Error(TEXT("pack.follow_chance"), TEXT("must be 0-1")); }
		}
		if (const FJsonObj O = R.Object(Root, TEXT("movement"), FString()))
		{
			const FString C = TEXT("movement");
			S.WanderRadiusM = R.Number(O, TEXT("wander_radius_m"), C);
			S.MaxWaterDepthM = R.Number(O, TEXT("max_water_depth_m"), C);
			S.FadeLeaveChance = R.Number(O, TEXT("fade_leave_chance"), C);
			S.MaxStepM = R.Number(O, TEXT("max_step_m"), C);
			if (S.FadeLeaveChance > 1.0) { R.Error(TEXT("movement.fade_leave_chance"), TEXT("must be 0-1")); }
		}
		if (const FJsonObj O = R.Object(Root, TEXT("simulation"), FString()))
		{
			const FString C = TEXT("simulation");
			S.FullRangeM = R.Number(O, TEXT("full_range_m"), C);
			S.ReducedRangeM = R.Number(O, TEXT("reduced_range_m"), C);
			S.MaxFull = R.Int(O, TEXT("max_full"), C);
			S.MaxPromotionsPerFrame = R.Int(O, TEXT("max_promotions_per_frame"), C);
			if (S.MaxPromotionsPerFrame < 1) { R.Error(TEXT("simulation.max_promotions_per_frame"), TEXT("must be at least 1")); }
			S.MaxDemotionsPerFrame = R.Int(O, TEXT("max_demotions_per_frame"), C);
			if (S.MaxDemotionsPerFrame < 1) { R.Error(TEXT("simulation.max_demotions_per_frame"), TEXT("must be at least 1")); }
			S.FullThinkS = R.Number(O, TEXT("full_think_s"), C);
			S.ReducedTickS = R.Number(O, TEXT("reduced_tick_s"), C);
			S.TravelIntervalS = R.Number(O, TEXT("travel_interval_s"), C);
			S.TravelSpeedFactor = R.Number(O, TEXT("travel_speed_factor"), C);
			S.TravelUpdatesPerFrame = R.Int(O, TEXT("travel_updates_per_frame"), C);
			S.TravelBudgetMs = R.Number(O, TEXT("travel_budget_ms"), C);
			S.MaxActors = R.Int(O, TEXT("max_actors"), C);
			S.SendHzFull = R.Number(O, TEXT("send_hz_full"), C);
			S.SendHzReduced = R.Number(O, TEXT("send_hz_reduced"), C);
			S.SendHzMin = R.Number(O, TEXT("send_hz_min"), C);
			if (S.SendHzMin <= 0.0 || S.SendHzReduced < S.SendHzMin || S.SendHzFull < S.SendHzReduced) { R.Error(TEXT("simulation.send_hz_min"), TEXT("thresholds out of order: need 0 < send_hz_min <= send_hz_reduced <= send_hz_full")); }
			if (S.TravelBudgetMs <= 0.0) { R.Error(TEXT("simulation.travel_budget_ms"), TEXT("must be greater than 0")); }
			if (S.MaxActors < 1) { R.Error(TEXT("simulation.max_actors"), TEXT("must be at least 1")); }
			S.NoiseMemoryS = R.Number(O, TEXT("noise_memory_s"), C);
			S.CoarseCellM = R.Number(O, TEXT("coarse_cell_m"), C);
			S.PathMaxNodes = R.Int(O, TEXT("path_max_nodes"), C);
			S.SpeedTolerance = R.Number(O, TEXT("speed_tolerance"), C);
			if (S.ReducedRangeM < S.FullRangeM) { R.Error(TEXT("simulation.reduced_range_m"), TEXT("thresholds out of order: must be at least full_range_m")); }
			if (S.TravelIntervalS <= 0.0 || S.TravelUpdatesPerFrame < 1 || S.CoarseCellM <= 0.0 || S.PathMaxNodes < 1) { R.Error(TEXT("simulation"), TEXT("travel_interval_s, travel_updates_per_frame, coarse_cell_m and path_max_nodes must be greater than 0")); }
			if (S.TravelSpeedFactor > 1.0) { R.Error(TEXT("simulation.travel_speed_factor"), TEXT("must be 0-1: travel logic never moves an Echo faster than it can walk")); }
		}
		S.NoiseRadiiM = R.NumberMap(Root, TEXT("noise_radii_m"), FString());
		for (const TCHAR* Needed : { TEXT("crouch"), TEXT("walk"), TEXT("sprint") })
		{
			if (!S.NoiseRadiiM.Contains(FName(Needed))) { R.Error(FString::Printf(TEXT("noise_radii_m.%s"), Needed), TEXT("missing")); }
		}
		S.NoiseReportIntervalS = R.Number(Root, TEXT("noise_report_interval_s"), FString());

		if (const FJsonObj O = R.Object(Root, TEXT("people"), FString()))
		{
			FSVPeopleData& P = Out.People;
			const FString C = TEXT("people");
			P.ResistShare = R.Number(O, TEXT("resist_share"), C);
			P.UneasyAt = R.Number(O, TEXT("uneasy_at"), C);
			P.NearTurningAt = R.Number(O, TEXT("near_turning_at"), C);
			P.PersonSpeedMps = R.Number(O, TEXT("person_speed_mps"), C);
			P.PersonFleeSpeedMps = R.Number(O, TEXT("person_flee_speed_mps"), C);
			P.AnimalSpeedMps = R.Number(O, TEXT("animal_speed_mps"), C);
			P.AnimalFleeSpeedMps = R.Number(O, TEXT("animal_flee_speed_mps"), C);
			P.WanderRadiusM = R.Number(O, TEXT("wander_radius_m"), C);
			P.FleeRangeM = R.Number(O, TEXT("flee_range_m"), C);
			P.AvoidPeopleM = R.Number(O, TEXT("avoid_people_m"), C);
			P.PersonVisualId = FName(*R.String(O, TEXT("person_visual_id"), C));
			P.AnimalVisualId = FName(*R.String(O, TEXT("animal_visual_id"), C));
			P.PersonCapsuleRadiusCm = R.Number(O, TEXT("person_capsule_radius_cm"), C);
			P.PersonCapsuleHalfHeightCm = R.Number(O, TEXT("person_capsule_half_height_cm"), C);
			P.AnimalCapsuleRadiusCm = R.Number(O, TEXT("animal_capsule_radius_cm"), C);
			P.AnimalCapsuleHalfHeightCm = R.Number(O, TEXT("animal_capsule_half_height_cm"), C);
			P.PersonHealth = R.Number(O, TEXT("person_health"), C);
			P.PersonFleeWhenHurtS = R.Number(O, TEXT("person_flee_when_hurt_s"), C);
			if (P.PersonHealth <= 0.0) { R.Error(TEXT("people.person_health"), TEXT("must be greater than 0")); }
			if (P.ResistShare > 1.0) { R.Error(TEXT("people.resist_share"), TEXT("must be 0-1")); }
			if (P.UneasyAt > P.NearTurningAt) { R.Error(TEXT("people.uneasy_at"), TEXT("thresholds out of order: must not be above near_turning_at")); }
			if (P.PersonSpeedMps <= 0.0 || P.AnimalSpeedMps <= 0.0) { R.Error(TEXT("people"), TEXT("speeds must be greater than 0")); }
			if (P.PersonCapsuleHalfHeightCm < P.PersonCapsuleRadiusCm || P.AnimalCapsuleHalfHeightCm < P.AnimalCapsuleRadiusCm || P.PersonCapsuleRadiusCm <= 0.0 || P.AnimalCapsuleRadiusCm <= 0.0)
			{
				R.Error(TEXT("people"), TEXT("capsules must have radius > 0 and half height >= radius"));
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

	/** A number array; each must be non-negative. */
	TArray<double> NumberList(const FReader& R, const FJsonObj& Obj, const TCHAR* Key)
	{
		TArray<double> Result;
		if (const FJsonArr* Values = R.Array(Obj, Key, FString()))
		{
			for (int32 I = 0; I < Values->Num(); ++I)
			{
				double Value = 0.0;
				if (!(*Values)[I].IsValid() || !(*Values)[I]->TryGetNumber(Value)) { R.Error(Idx(Key, I), TEXT("not a number")); }
				else if (Value < 0.0) { R.Error(Idx(Key, I), FString::Printf(TEXT("negative value %g"), Value)); }
				Result.Add(Value);
			}
		}
		return Result;
	}

	/** True if the list never goes down (strictly up if bStrict). */
	bool InOrder(const TArray<double>& Values, bool bStrict)
	{
		for (int32 I = 1; I < Values.Num(); ++I)
		{
			if (bStrict ? Values[I] <= Values[I - 1] : Values[I] < Values[I - 1]) { return false; }
		}
		return true;
	}

	void ParseProgressionM3(const FJsonObj& Root, FSVProgressionData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("progression"), Errors);
		if (const FJsonObj E = R.Object(Root, TEXT("attribute_effects"), FString()))
		{
			const FString C = TEXT("attribute_effects");
			Out.Effects.StrengthMeleeDamage = R.Number(E, TEXT("strength_melee_damage"), C);
			Out.Effects.StrengthCarryKg = R.Number(E, TEXT("strength_carry_kg"), C);
			Out.Effects.EnduranceHealth = R.Number(E, TEXT("endurance_health"), C);
			Out.Effects.EnduranceStamina = R.Number(E, TEXT("endurance_stamina"), C);
			Out.Effects.AgilityMoveSpeed = R.Number(E, TEXT("agility_move_speed"), C);
			Out.Effects.AgilityNoise = R.Number(E, TEXT("agility_noise"), C);
			Out.Effects.PerceptionDetection = R.Number(E, TEXT("perception_detection"), C);
			Out.Effects.PerceptionAim = R.Number(E, TEXT("perception_aim"), C);
			Out.Effects.ResolveStabilityDrain = R.Number(E, TEXT("resolve_stability_drain"), C);
			Out.Effects.ResolveAbilityPower = R.Number(E, TEXT("resolve_ability_power"), C);
			// Agility and Resolve at the cap must not reduce noise or drain below zero.
			const double Points = FMath::Max(0, Out.AttributeCap - Out.AttributeStart);
			if (Out.Effects.AgilityNoise * Points >= 1.0) { R.Error(TEXT("attribute_effects.agility_noise"), TEXT("would remove all noise at the attribute cap")); }
			if (Out.Effects.ResolveStabilityDrain * Points >= 1.0) { R.Error(TEXT("attribute_effects.resolve_stability_drain"), TEXT("would remove all drain at the attribute cap")); }
		}
		const TArray<double> Levels = NumberList(R, Root, TEXT("ability_slot_levels"));
		if (!InOrder(Levels, true)) { R.Error(TEXT("ability_slot_levels"), TEXT("thresholds out of order")); }
		for (const double L : Levels) { Out.AbilitySlotLevels.Add(int32(L)); }
		Out.AbilityChoices = R.Int(Root, TEXT("ability_choices"), FString());
		if (Out.AbilityChoices < 1) { R.Error(TEXT("ability_choices"), TEXT("must be at least 1")); }
		const TArray<double> Costs = NumberList(R, Root, TEXT("ability_rank_costs"));
		if (!InOrder(Costs, true)) { R.Error(TEXT("ability_rank_costs"), TEXT("thresholds out of order")); }
		for (const double C : Costs) { Out.AbilityRankCosts.Add(int32(C)); }
		Out.AbilityRankMultipliers = NumberList(R, Root, TEXT("ability_rank_multipliers"));
		if (!InOrder(Out.AbilityRankMultipliers, true)) { R.Error(TEXT("ability_rank_multipliers"), TEXT("thresholds out of order")); }
		if (Out.AbilityRankMultipliers.Num() != Out.AbilityRankCosts.Num() + 1)
		{
			R.Error(TEXT("ability_rank_multipliers"), TEXT("needs one more entry than ability_rank_costs (rank 1 is free)"));
		}
		Out.AbilityLevelBonus = R.Number(Root, TEXT("ability_level_bonus"), FString());
		Out.MaxDamageReduction = R.Number(Root, TEXT("max_damage_reduction"), FString());
		if (const FJsonObj S = R.Object(Root, TEXT("skills"), FString()))
		{
			const FString C = TEXT("skills");
			if (const FJsonArr* Ids = R.Array(S, TEXT("ids"), C))
			{
				for (const TSharedPtr<FJsonValue>& V : *Ids) { FString Id; if (V.IsValid() && V->TryGetString(Id)) { Out.Skills.Ids.AddUnique(FName(*Id)); } }
			}
			// The code names these skills (GAME_SPEC 7.4); the data must have every one.
			for (const TCHAR* Needed : { TEXT("firearms"), TEXT("melee"), TEXT("stealth"), TEXT("crafting"), TEXT("building"), TEXT("medicine"), TEXT("driving"), TEXT("scavenging") })
			{
				if (Out.Skills.Index(FName(Needed)) == INDEX_NONE) { R.Error(TEXT("skills.ids"), FString::Printf(TEXT("missing '%s'"), Needed)); }
			}
			Out.Skills.Max = R.Number(S, TEXT("max"), C);
			Out.Skills.LevelBonus = R.Number(S, TEXT("level_bonus"), C);
			Out.Skills.RepeatWindowS = R.Number(S, TEXT("repeat_window_s"), C);
			Out.Skills.RepeatFactor = R.Number(S, TEXT("repeat_factor"), C);
			Out.Skills.RepeatFloor = R.Number(S, TEXT("repeat_floor"), C);
			if (Out.Skills.Max <= 0.0) { R.Error(TEXT("skills.max"), TEXT("must be above 0")); }
			if (Out.Skills.RepeatFactor <= 0.0 || Out.Skills.RepeatFactor > 1.0) { R.Error(TEXT("skills.repeat_factor"), TEXT("must be in (0, 1]")); }
			if (Out.Skills.RepeatFloor > 1.0) { R.Error(TEXT("skills.repeat_floor"), TEXT("must be at most 1")); }
			auto ReadMap = [&](const TCHAR* Key, TMap<FName, double>& Into, std::initializer_list<const TCHAR*> Needed, double MaxValue)
			{
				const FJsonObj M = R.Object(S, Key, C);
				for (const TCHAR* Name : Needed)
				{
					const double V = R.Number(M, Name, C + TEXT(".") + Key);
					if (V > MaxValue) { R.Error(FString::Printf(TEXT("skills.%s.%s"), Key, Name), FString::Printf(TEXT("must be at most %.2f"), MaxValue)); }
					Into.Add(FName(Name), V);
				}
			};
			ReadMap(TEXT("gains"), Out.Skills.Gains, { TEXT("firearms_hit"), TEXT("melee_hit"), TEXT("stealth_hit"), TEXT("medicine_per_health"), TEXT("scavenging_container"),
				TEXT("building_piece"), TEXT("crafting_item"), TEXT("driving_per_km") }, Out.Skills.Max);
			// Reductions stay below 1 so nothing becomes free or silent; bonuses are capped at doubling.
			ReadMap(TEXT("effects"), Out.Skills.Effects, { TEXT("firearms_spread"), TEXT("firearms_reload"), TEXT("melee_stamina"), TEXT("stealth_noise"), TEXT("building_cost"), TEXT("crafting_time") }, 0.95);
			ReadMap(TEXT("effects"), Out.Skills.Effects, { TEXT("melee_damage"), TEXT("medicine_heal"), TEXT("scavenging_extra_roll") }, 1.0);
		}
		if (Out.MaxDamageReduction >= 1.0) { R.Error(TEXT("max_damage_reduction"), TEXT("must be below 1")); }
	}

	void ParseSun(const FJsonObj& Root, FSVSunData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("sun"), Errors);
		Out.ExposureMax = R.Number(Root, TEXT("exposure_max"), FString());
		Out.BaseMinutesToTurn = R.Number(Root, TEXT("base_minutes_to_turn"), FString());
		Out.ExposureRates = R.NumberMap(Root, TEXT("exposure_rates"), FString());
		Out.PersonRateVariance = R.Number(Root, TEXT("person_rate_variance"), FString());
		Out.NightBiomassMultiplier = R.Number(Root, TEXT("night_biomass_multiplier"), FString());
		Out.bBuildingsShelter = FReader::OptionalBool(Root, TEXT("buildings_shelter"), true);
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
		Out.CrouchSpeedMps = R.Number(Root, TEXT("crouch_speed_mps"), FString());
		if (Out.CrouchSpeedMps <= 0.0 || Out.CrouchSpeedMps > Out.WalkSpeedMps) { R.Error(TEXT("crouch_speed_mps"), TEXT("must be above 0 and at most walk_speed_mps")); }

		if (const FJsonObj S = R.Object(Root, TEXT("survival"), FString()))
		{
			const FString C = TEXT("survival");
			FSVPlayerData::FSurvival& V = Out.Survival;
			V.HealthBase = R.Number(S, TEXT("health_base"), C);
			V.StaminaBase = R.Number(S, TEXT("stamina_base"), C);
			V.StabilityMax = R.Number(S, TEXT("stability_max"), C);
			V.HungerMax = R.Number(S, TEXT("hunger_max"), C);
			V.ThirstMax = R.Number(S, TEXT("thirst_max"), C);
			V.HealthRegenPerS = R.Number(S, TEXT("health_regen_per_s"), C);
			V.HealthRegenCap = R.Number(S, TEXT("health_regen_cap"), C);
			V.StabilityMinutesToEmptyScaled = R.Number(S, TEXT("stability_minutes_to_empty_scaled"), C);
			V.UpkeepPerLevel = R.Number(S, TEXT("upkeep_per_level"), C);
			V.CatalystRestoresStability = R.Number(S, TEXT("catalyst_restores_stability"), C);
			V.TremorBelow = R.Number(S, TEXT("tremor_below"), C);
			V.HalfHealthBelow = R.Number(S, TEXT("half_health_below"), C);
			V.ZeroStabilityHealthLossPerS = R.Number(S, TEXT("zero_stability_health_loss_per_s"), C);
			V.HungerMinutesToEmptyScaled = R.Number(S, TEXT("hunger_minutes_to_empty_scaled"), C);
			V.ThirstMinutesToEmptyScaled = R.Number(S, TEXT("thirst_minutes_to_empty_scaled"), C);
			V.LowFoodBelow = R.Number(S, TEXT("low_food_below"), C);
			V.LowFoodStaminaRegenMultiplier = R.Number(S, TEXT("low_food_stamina_regen_multiplier"), C);
			V.StaminaRegenPerS = R.Number(S, TEXT("stamina_regen_per_s"), C);
			V.StaminaRegenDelayS = R.Number(S, TEXT("stamina_regen_delay_s"), C);
			V.SprintStaminaPerS = R.Number(S, TEXT("sprint_stamina_per_s"), C);
			V.MinStaminaToSprint = R.Number(S, TEXT("min_stamina_to_sprint"), C);
			for (const TPair<const TCHAR*, double> Positive : { TPair<const TCHAR*, double>(TEXT("health_base"), V.HealthBase), { TEXT("stamina_base"), V.StaminaBase },
				{ TEXT("stability_max"), V.StabilityMax }, { TEXT("hunger_max"), V.HungerMax }, { TEXT("thirst_max"), V.ThirstMax },
				{ TEXT("stability_minutes_to_empty_scaled"), V.StabilityMinutesToEmptyScaled } })
			{
				if (Positive.Value <= 0.0) { R.Error(FString::Printf(TEXT("survival.%s"), Positive.Key), TEXT("must be greater than 0")); }
			}
			if (V.HealthRegenCap > V.HealthBase) { R.Error(TEXT("survival.health_regen_cap"), TEXT("greater than health_base")); }
			if (V.HalfHealthBelow > V.TremorBelow || V.TremorBelow > V.StabilityMax) { R.Error(TEXT("survival.half_health_below"), TEXT("thresholds out of order: half_health_below <= tremor_below <= stability_max")); }
			if (V.LowFoodStaminaRegenMultiplier > 1.0) { R.Error(TEXT("survival.low_food_stamina_regen_multiplier"), TEXT("must be at most 1")); }
			if (V.MinStaminaToSprint > V.StaminaBase) { R.Error(TEXT("survival.min_stamina_to_sprint"), TEXT("greater than stamina_base")); }
		}
		if (const FJsonObj T = R.Object(Root, TEXT("tremor"), FString()))
		{
			Out.TremorAimSpreadDeg = R.Number(T, TEXT("aim_spread_deg"), TEXT("tremor"));
			Out.TremorCameraShakeDeg = R.Number(T, TEXT("camera_shake_deg"), TEXT("tremor"));
		}
		if (const FJsonObj Inv = R.Object(Root, TEXT("inventory"), FString()))
		{
			Out.BaseCarryKg = R.Number(Inv, TEXT("base_carry_kg"), TEXT("inventory"));
			Out.Slots = R.Int(Inv, TEXT("slots"), TEXT("inventory"));
			Out.InteractReachM = R.Number(Inv, TEXT("interact_reach_m"), TEXT("inventory"));
			if (Out.Slots < 1) { R.Error(TEXT("inventory.slots"), TEXT("must be at least 1")); }
			if (Out.InteractReachM <= 0.0) { R.Error(TEXT("inventory.interact_reach_m"), TEXT("must be greater than 0")); }
			if (const FJsonArr* Items = R.Array(Inv, TEXT("respawn_items"), TEXT("inventory")))
			{
				for (int32 I = 0; I < Items->Num(); ++I)
				{
					const FString Ctx = FString::Printf(TEXT("inventory.respawn_items[%d]"), I);
					const FJsonObj Obj = (*Items)[I].IsValid() ? (*Items)[I]->AsObject() : nullptr;
					const FName Item(*R.String(Obj, TEXT("item"), Ctx));
					const int32 Count = R.Int(Obj, TEXT("count"), Ctx);
					if (Count < 1) { R.Error(Ctx + TEXT(".count"), TEXT("must be at least 1")); }
					Out.RespawnItems.Add(TPair<FName, int32>(Item, Count));
				}
			}
		}
		if (const FJsonObj Req = R.Object(Root, TEXT("requests"), FString()))
		{
			Out.RequestRatePerS = R.Number(Req, TEXT("rate_per_s"), TEXT("requests"));
			Out.RequestBurst = R.Number(Req, TEXT("burst"), TEXT("requests"));
			Out.AimOriginToleranceCm = R.Number(Req, TEXT("aim_origin_tolerance_cm"), TEXT("requests"));
			Out.InviteReachM = R.Number(Req, TEXT("invite_reach_m"), TEXT("requests"));
			Out.MarkerRangeM = R.Number(Req, TEXT("marker_range_m"), TEXT("requests"));
			if (Out.RequestRatePerS <= 0.0 || Out.RequestBurst < 1.0) { R.Error(TEXT("requests"), TEXT("rate_per_s must be above 0 and burst at least 1")); }
		}
		if (const FJsonObj Remote = R.Object(Root, TEXT("remote_bodies"), FString()))
		{
			Out.ProxyCheckS = R.Number(Remote, TEXT("check_s"), TEXT("remote_bodies"));
			Out.ProxyDriftCm = R.Number(Remote, TEXT("drift_cm"), TEXT("remote_bodies"));
			if (Out.ProxyCheckS <= 0.0 || Out.ProxyDriftCm <= 0.0) { R.Error(TEXT("remote_bodies"), TEXT("check_s and drift_cm must be above 0")); }
		}
		if (const FJsonObj Net = R.Object(Root, TEXT("net"), FString()))
		{
			Out.SendHz = R.Number(Net, TEXT("send_hz"), TEXT("net"));
			Out.MinSendHz = R.Number(Net, TEXT("min_send_hz"), TEXT("net"));
			if (Out.MinSendHz <= 0.0 || Out.SendHz < Out.MinSendHz) { R.Error(TEXT("net"), TEXT("thresholds out of order: need 0 < min_send_hz <= send_hz")); }
		}
	}

	void ParseWeapons(const FJsonObj& Root, FSVWeaponData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("weapons"), Errors);
		Out.MovingShotSpeedMps = R.Number(Root, TEXT("moving_shot_speed_mps"), FString());
		Out.BehindAngleDeg = R.Number(Root, TEXT("behind_angle_deg"), FString());
		Out.RateTolerance = R.Number(Root, TEXT("rate_tolerance"), FString());
		Out.RateJitterS = R.Number(Root, TEXT("rate_jitter_s"), FString());
		if (Out.RateJitterS < 0.0 || Out.RateJitterS > 1.0) { R.Error(TEXT("rate_jitter_s"), TEXT("must be in [0, 1]")); }
		if (Out.BehindAngleDeg <= 0.0 || Out.BehindAngleDeg > 180.0) { R.Error(TEXT("behind_angle_deg"), TEXT("must be in (0, 180]")); }
		if (const FJsonArr* List = R.Array(Root, TEXT("weapons"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("weapons"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVWeaponDef W;
				W.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				const FString Kind = R.String(Obj, TEXT("kind"), Ctx);
				if (Kind == TEXT("melee")) { W.Kind = ESVWeaponKind::Melee; }
				else if (Kind == TEXT("firearm")) { W.Kind = ESVWeaponKind::Firearm; }
				else if (Kind == TEXT("bow")) { W.Kind = ESVWeaponKind::Bow; }
				else if (!Kind.IsEmpty()) { R.Error(Ctx + TEXT(".kind"), FString::Printf(TEXT("unknown kind '%s' (melee, firearm, bow)"), *Kind)); }
				W.Durability = R.Int(Obj, TEXT("durability"), Ctx);
				W.Key = R.Int(Obj, TEXT("key"), Ctx);
				if (W.Key < 1 || W.Key > 3) { R.Error(Ctx + TEXT(".key"), TEXT("must be 1, 2 or 3")); }
				if (W.Durability < 1) { R.Error(Ctx + TEXT(".durability"), TEXT("must be at least 1")); }
				W.Damage = R.Number(Obj, TEXT("damage"), Ctx);
				W.RatePerS = R.Number(Obj, TEXT("rate_per_s"), Ctx);
				W.NoiseM = R.Number(Obj, TEXT("noise_m"), Ctx);
				W.RangeM = R.Number(Obj, TEXT("range_m"), Ctx);
				W.Stamina = R.Number(Obj, TEXT("stamina"), Ctx);
				if (W.Damage <= 0.0 || W.RatePerS <= 0.0 || W.RangeM <= 0.0) { R.Error(Ctx, TEXT("damage, rate_per_s and range_m must be greater than 0")); }
				if (W.Kind == ESVWeaponKind::Melee)
				{
					W.BehindMultiplier = R.Number(Obj, TEXT("behind_multiplier"), Ctx);
					W.StaggerS = R.Number(Obj, TEXT("stagger_s"), Ctx);
					if (W.BehindMultiplier < 1.0) { R.Error(Ctx + TEXT(".behind_multiplier"), TEXT("must be at least 1")); }
				}
				else if (W.Kind == ESVWeaponKind::Bow)
				{
					W.Ammo = FName(*R.String(Obj, TEXT("ammo"), Ctx));
					W.SpreadDeg = R.Number(Obj, TEXT("spread_deg"), Ctx);
				}
				else
				{
					W.Magazine = R.Int(Obj, TEXT("magazine"), Ctx);
					W.ReloadS = R.Number(Obj, TEXT("reload_s"), Ctx);
					W.Ammo = FName(*R.String(Obj, TEXT("ammo"), Ctx));
					W.SpreadDeg = R.Number(Obj, TEXT("spread_deg"), Ctx);
					W.Pellets = int32(R.OptionalNumber(Obj, TEXT("pellets"), Ctx, 1.0));
					if (W.Magazine < 1) { R.Error(Ctx + TEXT(".magazine"), TEXT("must be at least 1")); }
					if (W.Pellets < 1 || W.Pellets > 32) { R.Error(Ctx + TEXT(".pellets"), TEXT("must be 1 to 32")); }
				}
				if (Out.Find(W.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate weapon")); }
				Out.Weapons.Add(W);
			}
		}
		if (const FJsonArr* List = R.Array(Root, TEXT("explosives"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("explosives"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVExplosiveDef E;
				E.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				E.Damage = R.Number(Obj, TEXT("damage"), Ctx);
				E.RadiusM = R.Number(Obj, TEXT("radius_m"), Ctx);
				E.FuseS = R.Number(Obj, TEXT("fuse_s"), Ctx);
				E.NoiseM = R.Number(Obj, TEXT("noise_m"), Ctx);
				E.PlaceReachM = R.Number(Obj, TEXT("place_reach_m"), Ctx);
				if (E.Damage <= 0.0 || E.RadiusM <= 0.0 || E.PlaceReachM <= 0.0) { R.Error(Ctx, TEXT("damage, radius_m and place_reach_m must be greater than 0")); }
				if (Out.FindExplosive(E.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate explosive")); }
				Out.Explosives.Add(E);
			}
		}
	}

	void ParseItems(const FJsonObj& Root, FSVItemData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("items"), Errors);
		Out.CatalystItem = FName(*R.String(Root, TEXT("catalyst_item"), FString()));
		Out.LifeItem = FName(*R.String(Root, TEXT("life_item"), FString()));
		if (const FJsonObj Tiers = R.Object(Root, TEXT("tier_durability"), FString()))
		{
			for (const auto& Pair : Tiers->Values)
			{
				double M = 0.0;
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetNumber(M) || M <= 0.0) { R.Error(TEXT("tier_durability.") + KeyToString(Pair.Key), TEXT("must be a number above 0")); }
				Out.TierDurability.Add(FName(*KeyToString(Pair.Key)), M);
			}
		}
		{
			const TArray<double> Wear = NumberList(R, Root, TEXT("loot_wear"));
			if (Wear.Num() != 2 || Wear[0] < 0.0 || Wear[1] < Wear[0] || Wear[1] >= 1.0) { R.Error(TEXT("loot_wear"), TEXT("must be [min, max] with 0 <= min <= max < 1")); }
			else { Out.LootWear = FVector2D(Wear[0], Wear[1]); }
		}
		static const TMap<FString, ESVItemKind> Kinds = { { TEXT("catalyst"), ESVItemKind::Catalyst }, { TEXT("weapon"), ESVItemKind::Weapon },
			{ TEXT("ammo"), ESVItemKind::Ammo }, { TEXT("food"), ESVItemKind::Food }, { TEXT("drink"), ESVItemKind::Drink }, { TEXT("clothing"), ESVItemKind::Clothing },
			{ TEXT("material"), ESVItemKind::Material }, { TEXT("explosive"), ESVItemKind::Explosive }, { TEXT("life"), ESVItemKind::Life },
			{ TEXT("placeable"), ESVItemKind::Placeable }, { TEXT("upgrade"), ESVItemKind::Upgrade }, { TEXT("tool"), ESVItemKind::Tool } };
		if (const FJsonArr* List = R.Array(Root, TEXT("items"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("items"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVItemDef Def;
				Def.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				Def.Name = R.String(Obj, TEXT("name"), Ctx);
				const FString Kind = R.String(Obj, TEXT("kind"), Ctx);
				if (const ESVItemKind* K = Kinds.Find(Kind)) { Def.Kind = *K; }
				else if (!Kind.IsEmpty()) { R.Error(Ctx + TEXT(".kind"), FString::Printf(TEXT("unknown kind '%s'"), *Kind)); }
				Def.Tier = FName(*R.String(Obj, TEXT("tier"), Ctx));
				Def.WeightKg = R.Number(Obj, TEXT("weight_kg"), Ctx);
				Def.Stack = R.Int(Obj, TEXT("stack"), Ctx);
				if (Def.Stack < 1) { R.Error(Ctx + TEXT(".stack"), TEXT("must be at least 1")); }
				if (Def.Kind == ESVItemKind::Weapon) { Def.Weapon = FName(*R.String(Obj, TEXT("weapon"), Ctx)); }
				if (Def.Kind == ESVItemKind::Explosive) { Def.Explosive = FName(*R.String(Obj, TEXT("explosive"), Ctx)); }
				if (Def.Kind == ESVItemKind::Food || Def.Kind == ESVItemKind::Drink) { Def.Restores = R.Number(Obj, TEXT("restores"), Ctx); }
				if (Def.Kind == ESVItemKind::Placeable) { Def.Piece = FName(*R.String(Obj, TEXT("piece"), Ctx)); }
				if (Def.Kind == ESVItemKind::Tool)
				{
					static const TSet<FString> Tools = { TEXT("fuel_can"), TEXT("hand_pump"), TEXT("vehicle_plate"), TEXT("drone") };
					const FString Tool = R.String(Obj, TEXT("tool"), Ctx);
					Def.Tool = FName(*Tool);
					if (!Tools.Contains(Tool)) { R.Error(Ctx + TEXT(".tool"), FString::Printf(TEXT("unknown tool '%s' (fuel_can, hand_pump, vehicle_plate or drone)"), *Tool)); }
					if (Tool == TEXT("fuel_can") || Tool == TEXT("drone"))
					{
						Def.Capacity = R.Int(Obj, TEXT("capacity"), Ctx);
						if (Def.Capacity < 1) { R.Error(Ctx + TEXT(".capacity"), TEXT("must be at least 1")); }
						if (Def.Stack != 1) { R.Error(Ctx + TEXT(".stack"), TEXT("a tool with a capacity must stack 1 (its fill is kept per item)")); }
					}
				}
				if (Def.Kind == ESVItemKind::Upgrade)
				{
					const FString UC = Ctx + TEXT(".upgrade");
					if (const FJsonObj U = R.Object(Obj, TEXT("upgrade"), Ctx))
					{
						const FString Effect = R.String(U, TEXT("effect"), UC);
						if (Effect == TEXT("damage")) { Def.UpgradeEffect = ESVUpgradeEffect::Damage; }
						else if (Effect == TEXT("durability")) { Def.UpgradeEffect = ESVUpgradeEffect::Durability; }
						else { R.Error(UC + TEXT(".effect"), TEXT("must be damage or durability")); }
						Def.UpgradeStep = R.Number(U, TEXT("step"), UC);
						Def.UpgradeMax = R.Int(U, TEXT("max"), UC);
						if (Def.UpgradeStep <= 0.0 || Def.UpgradeStep > 1.0) { R.Error(UC + TEXT(".step"), TEXT("must be above 0 and at most 1")); }
						if (Def.UpgradeMax < 1 || Def.UpgradeMax > 10) { R.Error(UC + TEXT(".max"), TEXT("must be 1-10")); }
					}
				}
				if (Out.Find(Def.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate item")); }
				Out.Items.Add(Def);
			}
		}
		if (const FJsonObj Objects = R.Object(Root, TEXT("world_objects"), FString()))
		{
			for (const auto& Pair : Objects->Values)
			{
				const FString Name = KeyToString(Pair.Key);
				const FString Ctx = FString::Printf(TEXT("world_objects.%s"), *Name);
				const FJsonObj Obj = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
				FSVWorldObjectDef Def;
				const TArray<double> Size = [&]() { TArray<double> S; if (const FJsonArr* A = R.Array(Obj, TEXT("size_cm"), Ctx)) { for (const TSharedPtr<FJsonValue>& V : *A) { double D = 0.0; if (V.IsValid() && V->TryGetNumber(D)) { S.Add(D); } } } return S; }();
				if (Size.Num() != 3 || Size[0] <= 0.0 || Size[1] <= 0.0 || Size[2] <= 0.0) { R.Error(Ctx + TEXT(".size_cm"), TEXT("must be three sizes above 0")); }
				else { Def.SizeCm = FVector(Size[0], Size[1], Size[2]); }
				Def.VisualId = FName(*R.String(Obj, TEXT("visual_id"), Ctx));
				Out.WorldObjects.Add(FName(*Name), Def);
			}
			for (const TCHAR* Needed : { TEXT("loot_box"), TEXT("player_body"), TEXT("catalyst_drop"), TEXT("bank") })
			{
				if (!Out.WorldObjects.Contains(FName(Needed))) { R.Error(FString::Printf(TEXT("world_objects.%s"), Needed), TEXT("missing")); }
			}
		}
	}

	void ParseAbilities(const FJsonObj& Root, FSVAbilityData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("abilities"), Errors);
		if (const FJsonArr* List = R.Array(Root, TEXT("abilities"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("abilities"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVAbilityDef Def;
				Def.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				Def.Name = R.String(Obj, TEXT("name"), Ctx);
				Def.Stability = R.Number(Obj, TEXT("stability"), Ctx);
				Def.CooldownS = R.Number(Obj, TEXT("cooldown_s"), Ctx);
				Def.DurationS = R.Number(Obj, TEXT("duration_s"), Ctx);
				Def.Amount = R.Number(Obj, TEXT("amount"), Ctx);
				const FString Scales = R.String(Obj, TEXT("scales"), Ctx);
				if (Scales == TEXT("strength")) { Def.Scales = ESVAbilityScales::Strength; }
				else if (Scales == TEXT("duration")) { Def.Scales = ESVAbilityScales::Duration; }
				else if (!Scales.IsEmpty()) { R.Error(Ctx + TEXT(".scales"), TEXT("must be strength or duration")); }
				Def.RangeM = R.OptionalNumber(Obj, TEXT("range_m"), Ctx, 0.0);
				Def.ConeDeg = R.OptionalNumber(Obj, TEXT("cone_deg"), Ctx, 0.0);
				Def.SpeedMps = R.OptionalNumber(Obj, TEXT("speed_mps"), Ctx, 0.0);
				if (Out.Find(Def.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate ability")); }
				Out.Abilities.Add(Def);
			}
		}
	}

	void ParseAlignment(const FJsonObj& Root, FSVAlignmentData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("alignment"), Errors);
		Out.Min = R.Number(Root, TEXT("min"), FString(), false);
		Out.Max = R.Number(Root, TEXT("max"), FString(), false);
		Out.Start = R.Number(Root, TEXT("start"), FString(), false);
		Out.CitizenKill = R.Number(Root, TEXT("citizen_kill"), FString(), false);
		Out.PlayerKillShotFirst = R.Number(Root, TEXT("player_kill_shot_first"), FString(), false);
		Out.PlayerKillSelfDefence = R.Number(Root, TEXT("player_kill_self_defence"), FString(), false);
		Out.PlayerKillHostile = R.Number(Root, TEXT("player_kill_hostile"), FString(), false);
		Out.HostileAtOrBelow = R.Number(Root, TEXT("hostile_at_or_below"), FString(), false);
		Out.TrustedAtOrAbove = R.Number(Root, TEXT("trusted_at_or_above"), FString(), false);
		if (const FJsonArr* List = R.Array(Root, TEXT("echo_kill_by_stage"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				double Value = 0.0;
				if (!(*List)[I].IsValid() || !(*List)[I]->TryGetNumber(Value)) { R.Error(Idx(TEXT("echo_kill_by_stage"), I), TEXT("not a number")); }
				else if (Value < 0.0) { R.Error(Idx(TEXT("echo_kill_by_stage"), I), TEXT("Echo kills must not lower alignment")); }
				Out.EchoKillByStage.Add(Value);
			}
		}
		if (const FJsonObj Tiers = R.Object(Root, TEXT("tiers"), FString()))
		{
			Out.HostileName = R.String(Tiers, TEXT("hostile"), TEXT("tiers"));
			Out.NeutralName = R.String(Tiers, TEXT("neutral"), TEXT("tiers"));
			Out.TrustedName = R.String(Tiers, TEXT("trusted"), TEXT("tiers"));
		}
		if (!(Out.Min < Out.Max)) { R.Error(TEXT("min"), TEXT("must be below max")); }
		if (Out.Start < Out.Min || Out.Start > Out.Max) { R.Error(TEXT("start"), TEXT("must be between min and max")); }
		if (!(Out.Min <= Out.HostileAtOrBelow && Out.HostileAtOrBelow < Out.TrustedAtOrAbove && Out.TrustedAtOrAbove <= Out.Max))
		{
			R.Error(TEXT("hostile_at_or_below"), TEXT("thresholds out of order: need min <= hostile < trusted <= max"));
		}
		if (Out.CitizenKill > 0.0 || Out.PlayerKillShotFirst > 0.0) { R.Error(TEXT("citizen_kill"), TEXT("killing citizens or murder must not raise alignment")); }
	}

	/** "origin": [x, y] and "rows" (north first) of one Region; Context names it in errors. */
	void ParseZoneRows(const FReader& R, const FJsonObj& Region, const FString& Context, int32& OutOriginX, int32& OutOriginY, int32& OutWidth, int32& OutHeight, TMap<FZoneCoord, FName>& OutTypes)
	{
		OutOriginX = 0;
		OutOriginY = 0;
		OutWidth = 0;
		OutHeight = 0;
		OutTypes.Reset();
		if (const FJsonArr* Origin = R.Array(Region, TEXT("origin"), Context))
		{
			double X = 0.0;
			double Y = 0.0;
			if (Origin->Num() != 2 || !(*Origin)[0]->TryGetNumber(X) || !(*Origin)[1]->TryGetNumber(Y))
			{
				R.Error(Context + TEXT(".origin"), TEXT("must be [x, y]"));
			}
			OutOriginX = static_cast<int32>(X);
			OutOriginY = static_cast<int32>(Y);
		}
		const FJsonArr* Rows = R.Array(Region, TEXT("rows"), Context);
		if (!Rows)
		{
			return;
		}
		OutHeight = Rows->Num();
		for (int32 RowIndex = 0; RowIndex < Rows->Num(); ++RowIndex)
		{
			const FJsonArr* Row = nullptr;
			if (!(*Rows)[RowIndex].IsValid() || !(*Rows)[RowIndex]->TryGetArray(Row) || !Row)
			{
				R.Error(FString::Printf(TEXT("%s.rows[%d]"), *Context, RowIndex), TEXT("not an array"));
				continue;
			}
			if (RowIndex == 0) { OutWidth = Row->Num(); }
			if (Row->Num() != OutWidth) { R.Error(FString::Printf(TEXT("%s.rows[%d]"), *Context, RowIndex), TEXT("all rows must be the same length")); }
			// Rows are written north (top) to south: the first row has the highest Y.
			const int32 Y = OutOriginY + (Rows->Num() - 1 - RowIndex);
			for (int32 Col = 0; Col < Row->Num(); ++Col)
			{
				FString Type;
				if (!(*Row)[Col].IsValid() || !(*Row)[Col]->TryGetString(Type) || Type.IsEmpty())
				{
					R.Error(FString::Printf(TEXT("%s.rows[%d][%d]"), *Context, RowIndex, Col), TEXT("not a zone type id"));
					continue;
				}
				OutTypes.Add(FZoneCoord(OutOriginX + Col, Y), FName(*Type));
			}
		}
		if (OutWidth < 1 || OutHeight < 1) { R.Error(Context + TEXT(".rows"), TEXT("region is empty")); }
	}

	/** zone_profiles.json. OutFileName: the Region's name as written (before -SVRegion=). */
	void ParseRegion(const FJsonObj& Root, FSVRegionData& Out, FName& OutFileName, TArray<FString>& Errors)
	{
		const FReader R(TEXT("zone_profiles"), Errors);
		const FJsonObj Region = R.Object(Root, TEXT("region"), FString());
		if (!Region.IsValid())
		{
			return;
		}
		Out.Name = FName(*R.String(Region, TEXT("name"), TEXT("region")));
		OutFileName = Out.Name;
		// M7.3: -SVRegion=<name> runs this server as another Region (a second region server on the same data). M7.4: a name
		// listed in regions.json runs as that entry, with its zones (ApplyCluster).
		FString RegionOverride;
		if (FParse::Value(FCommandLine::Get(), TEXT("SVRegion="), RegionOverride) && !RegionOverride.IsEmpty())
		{
			Out.Name = FName(*RegionOverride);
		}
		Out.MapPath = R.String(Region, TEXT("map"), TEXT("region"));
		ParseZoneRows(R, Region, TEXT("region"), Out.OriginX, Out.OriginY, Out.Width, Out.Height, Out.Types);
	}

	/**
	 * M7.4 regions.json: the cluster's Regions and border settings. An entry without "rows" is the zone_profiles.json
	 * Region (it must carry that file's name) and takes its origin and rows. This server is the entry named RunName.
	 */
	void ParseCluster(const FJsonObj& Root, const FSVRegionData& Profiles, FName ProfilesName, FName RunName, FSVClusterData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("regions"), Errors);
		if (const FJsonObj B = R.Object(Root, TEXT("border"), FString()))
		{
			Out.SnapshotHz = R.Number(B, TEXT("snapshot_hz"), TEXT("border"));
			Out.DepthZones = R.Int(B, TEXT("depth_zones"), TEXT("border"));
			Out.HandoffMarginM = R.Number(B, TEXT("handoff_margin_m"), TEXT("border"));
			Out.LinkTimeoutSeconds = R.Number(B, TEXT("link_timeout_s"), TEXT("border"));
			Out.GhostTimeoutSeconds = R.Number(B, TEXT("ghost_timeout_s"), TEXT("border"));
			if (Out.SnapshotHz <= 0.0 || Out.SnapshotHz > 60.0) { R.Error(TEXT("border.snapshot_hz"), TEXT("must be above 0 and at most 60")); }
			if (Out.DepthZones < 1) { R.Error(TEXT("border.depth_zones"), TEXT("must be at least 1")); }
			if (Out.LinkTimeoutSeconds <= 0.0) { R.Error(TEXT("border.link_timeout_s"), TEXT("must be above 0")); }
			if (Out.GhostTimeoutSeconds * Out.SnapshotHz < 3.0) { R.Error(TEXT("border.ghost_timeout_s"), TEXT("must cover at least 3 snapshots")); }
		}
		const FJsonArr* List = R.Array(Root, TEXT("regions"), FString());
		if (!List)
		{
			return;
		}
		for (int32 I = 0; I < List->Num(); ++I)
		{
			const FString Ctx = FString::Printf(TEXT("regions[%d]"), I);
			const FJsonObj* E = nullptr;
			if (!(*List)[I].IsValid() || !(*List)[I]->TryGetObject(E) || !E || !E->IsValid())
			{
				R.Error(Ctx, TEXT("not an object"));
				continue;
			}
			FSVClusterRegion Region;
			Region.Name = FName(*R.String(*E, TEXT("name"), Ctx));
			Region.GameAddress = R.String(*E, TEXT("game_address"), Ctx);
			Region.LinkPort = R.Int(*E, TEXT("link_port"), Ctx);
			if (Region.LinkPort < 1 || Region.LinkPort > 65535) { R.Error(Ctx + TEXT(".link_port"), TEXT("must be a port (1-65535)")); }
			if ((*E)->HasField(TEXT("rows")))
			{
				ParseZoneRows(R, *E, Ctx, Region.OriginX, Region.OriginY, Region.Width, Region.Height, Region.Types);
			}
			else if (Region.Name == ProfilesName)
			{
				Region.OriginX = Profiles.OriginX;
				Region.OriginY = Profiles.OriginY;
				Region.Width = Profiles.Width;
				Region.Height = Profiles.Height;
				Region.Types = Profiles.Types;
			}
			else
			{
				R.Error(Ctx + TEXT(".rows"), FString::Printf(TEXT("missing (only the zone_profiles.json Region '%s' may leave its rows there)"), *ProfilesName.ToString()));
			}
			for (const FSVClusterRegion& Other : Out.Regions)
			{
				if (Other.Name == Region.Name) { R.Error(Ctx + TEXT(".name"), FString::Printf(TEXT("duplicate Region '%s'"), *Region.Name.ToString())); }
				if (Other.LinkPort == Region.LinkPort) { R.Error(Ctx + TEXT(".link_port"), FString::Printf(TEXT("%d is also %s's"), Region.LinkPort, *Other.Name.ToString())); }
				for (const TPair<FZoneCoord, FName>& Pair : Region.Types)
				{
					if (Other.Contains(Pair.Key))
					{
						R.Error(Ctx, FString::Printf(TEXT("zone %s is also in Region '%s' (Regions must not overlap)"), *Pair.Key.ToString(), *Other.Name.ToString()));
						break;
					}
				}
			}
			if (Region.Name == RunName)
			{
				Out.Self = Out.Regions.Num();
			}
			Out.Regions.Add(MoveTemp(Region));
		}
	}

	/** M7.4: a server picked into the cluster runs its entry's zones. */
	void ApplyCluster(const FSVClusterData& Cluster, FSVRegionData& Region)
	{
		if (const FSVClusterRegion* Self = Cluster.SelfRegion())
		{
			Region.Name = Self->Name;
			Region.OriginX = Self->OriginX;
			Region.OriginY = Self->OriginY;
			Region.Width = Self->Width;
			Region.Height = Self->Height;
			Region.Types = Self->Types;
		}
	}
	void ParseLighting(const FJsonObj& Root, FSVLightingData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("visuals"), Errors);
		const FString C = TEXT("lighting");
		if (const FJsonObj L = R.Object(Root, TEXT("lighting"), FString()))
		{
			Out.SunLux = R.Number(L, TEXT("sun_lux"), C);
			Out.MoonLux = R.Number(L, TEXT("moon_lux"), C);
			Out.SunPeakElevationDeg = R.Number(L, TEXT("sun_peak_elevation_deg"), C);
			Out.NightDepthDeg = R.Number(L, TEXT("night_depth_deg"), C);
			Out.MoonElevationDeg = R.Number(L, TEXT("moon_elevation_deg"), C);
			Out.FadeMinSaturation = R.Number(L, TEXT("fade_min_saturation"), C);
			Out.FadeNeighbourDrain = R.Number(L, TEXT("fade_neighbour_drain"), C);
			Out.VoidHeightM = R.Number(L, TEXT("void_height_m"), C);
			Out.ZoneLabelHeightM = R.Number(L, TEXT("zone_label_height_m"), C);
			if (Out.SunPeakElevationDeg <= 0.0 || Out.SunPeakElevationDeg > 90.0) { R.Error(C + TEXT(".sun_peak_elevation_deg"), TEXT("must be 0-90")); }
			if (Out.FadeMinSaturation > 1.0) { R.Error(C + TEXT(".fade_min_saturation"), TEXT("must be 0-1")); }
			if (Out.FadeNeighbourDrain > 1.0) { R.Error(C + TEXT(".fade_neighbour_drain"), TEXT("must be 0-1")); }
		}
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
			// mesh may be empty for surfaces drawn by generated geometry (ground, roads).
			if (!Obj.IsValid() || !Obj->TryGetStringField(TEXT("mesh"), Def.Mesh))
			{
				R.Error(Ctx + TEXT(".mesh"), TEXT("missing (use \"\" for generated surfaces)"));
			}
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

	/** M6.8: an [r, g, b] or [r, g, b, a] array of non-negative numbers. */
	FLinearColor ReadColor(const FReader& R, const FJsonObj& Obj, const FString& Ctx)
	{
		double C[4] = { 1.0, 1.0, 1.0, 1.0 };
		if (const FJsonArr* Color = R.Array(Obj, TEXT("color"), Ctx))
		{
			if (Color->Num() < 3 || Color->Num() > 4)
			{
				R.Error(Ctx + TEXT(".color"), TEXT("needs 3 or 4 numbers"));
			}
			for (int32 I = 0; I < FMath::Min(Color->Num(), 4); ++I)
			{
				if (!(*Color)[I].IsValid() || !(*Color)[I]->TryGetNumber(C[I]) || C[I] < 0.0)
				{
					R.Error(Ctx + TEXT(".color"), TEXT("entries must be non-negative numbers"));
				}
			}
		}
		return FLinearColor(float(C[0]), float(C[1]), float(C[2]), float(C[3]));
	}

	/** M6.8 visuals.json: sounds, effects, cues and audio settings. */
	void ParseAudio(const FJsonObj& Root, FSVGameData& Data, TArray<FString>& Errors)
	{
		const FReader R(TEXT("visuals"), Errors);
		if (const FJsonObj A = R.Object(Root, TEXT("audio"), FString()))
		{
			const FString C = TEXT("audio");
			FSVAudioData& Out = Data.Audio;
			Out.SampleRate = R.Int(A, TEXT("sample_rate"), C);
			Out.AmbientSound = FName(*R.String(A, TEXT("ambient_sound"), C));
			Out.AmbientVolume = R.Number(A, TEXT("ambient_volume"), C);
			Out.FadeAmbientVolume = R.Number(A, TEXT("fade_ambient_volume"), C);
			Out.FadeLowPassHz = R.Number(A, TEXT("fade_lowpass_hz"), C);
			Out.SubtitleSeconds = R.Number(A, TEXT("subtitle_seconds"), C);
			Out.MaxSubtitles = R.Int(A, TEXT("max_subtitles"), C);
			Out.EchoIdleMinS = R.Number(A, TEXT("echo_idle_min_s"), C);
			Out.EchoIdleMaxS = R.Number(A, TEXT("echo_idle_max_s"), C);
			Out.EnginePitchMin = R.Number(A, TEXT("engine_pitch_min"), C);
			Out.EnginePitchMax = R.Number(A, TEXT("engine_pitch_max"), C);
			Out.EngineSpeedForMaxMps = R.Number(A, TEXT("engine_speed_for_max_mps"), C);
			if (Out.SampleRate < 8000 || Out.SampleRate > 48000) { R.Error(C + TEXT(".sample_rate"), TEXT("must be 8000-48000")); }
			if (Out.FadeAmbientVolume > Out.AmbientVolume) { R.Error(C + TEXT(".fade_ambient_volume"), TEXT("must not be louder than ambient_volume (the Fade dulls it)")); }
			if (Out.EchoIdleMinS <= 0.0 || Out.EchoIdleMaxS < Out.EchoIdleMinS) { R.Error(C + TEXT(".echo_idle_min_s"), TEXT("must be above 0 and not above echo_idle_max_s")); }
			if (Out.EnginePitchMin <= 0.0 || Out.EnginePitchMax < Out.EnginePitchMin) { R.Error(C + TEXT(".engine_pitch_min"), TEXT("must be above 0 and not above engine_pitch_max")); }
			if (Out.EngineSpeedForMaxMps <= 0.0) { R.Error(C + TEXT(".engine_speed_for_max_mps"), TEXT("must be above 0")); }
		}

		TSet<FName> Seen;
		if (const FJsonArr* Items = R.Array(Root, TEXT("sounds"), FString()))
		{
			for (int32 I = 0; I < Items->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("sounds"), I);
				const FJsonObj Obj = (*Items)[I].IsValid() ? (*Items)[I]->AsObject() : nullptr;
				FSVSoundDef Def;
				Def.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				if (Obj.IsValid()) { Obj->TryGetStringField(TEXT("asset"), Def.Asset); }
				FString Wave;
				if (Obj.IsValid()) { Obj->TryGetStringField(TEXT("wave"), Wave); }
				if (Wave == TEXT("sine") || Wave.IsEmpty()) { Def.Wave = ESVWave::Sine; }
				else if (Wave == TEXT("square")) { Def.Wave = ESVWave::Square; }
				else if (Wave == TEXT("saw")) { Def.Wave = ESVWave::Saw; }
				else if (Wave == TEXT("noise")) { Def.Wave = ESVWave::Noise; }
				else { R.Error(Ctx + TEXT(".wave"), FString::Printf(TEXT("unknown wave '%s' (sine, square, saw, noise)"), *Wave)); }
				Def.PitchHz = R.Number(Obj, TEXT("pitch_hz"), Ctx);
				Def.PitchEndHz = R.OptionalNumber(Obj, TEXT("pitch_end_hz"), Ctx, Def.PitchHz);
				Def.DurationS = R.Number(Obj, TEXT("duration_s"), Ctx);
				Def.Volume = R.Number(Obj, TEXT("volume"), Ctx);
				Def.AttackS = R.OptionalNumber(Obj, TEXT("attack_s"), Ctx, 0.01);
				Def.ReleaseS = R.OptionalNumber(Obj, TEXT("release_s"), Ctx, 0.05);
				Def.TremoloHz = R.OptionalNumber(Obj, TEXT("tremolo_hz"), Ctx, 0.0);
				Def.TremoloDepth = R.OptionalNumber(Obj, TEXT("tremolo_depth"), Ctx, 0.0);
				Def.Pulses = int32(R.OptionalNumber(Obj, TEXT("pulses"), Ctx, 1.0));
				Def.RadiusM = R.Number(Obj, TEXT("radius_m"), Ctx);
				Def.bLoop = FReader::OptionalBool(Obj, TEXT("loop"), false);
				if (Def.PitchHz <= 0.0 || Def.PitchEndHz <= 0.0) { R.Error(Ctx + TEXT(".pitch_hz"), TEXT("must be above 0")); }
				if (Def.DurationS <= 0.0 || Def.DurationS > 10.0) { R.Error(Ctx + TEXT(".duration_s"), TEXT("must be above 0 and at most 10")); }
				if (Def.Volume > 1.0) { R.Error(Ctx + TEXT(".volume"), TEXT("must be 0-1")); }
				if (Def.TremoloDepth > 1.0) { R.Error(Ctx + TEXT(".tremolo_depth"), TEXT("must be 0-1")); }
				if (Def.Pulses < 1) { R.Error(Ctx + TEXT(".pulses"), TEXT("must be at least 1")); }
				if (Def.RadiusM <= 0.0) { R.Error(Ctx + TEXT(".radius_m"), TEXT("must be above 0")); }
				if (Def.AttackS + Def.ReleaseS > Def.DurationS / Def.Pulses + 1e-9 && !Def.bLoop) { R.Error(Ctx + TEXT(".attack_s"), TEXT("attack_s + release_s must fit in one pulse (duration_s / pulses)")); }
				if (Seen.Contains(Def.Id)) { R.Error(Ctx, FString::Printf(TEXT("duplicate id '%s'"), *Def.Id.ToString())); }
				Seen.Add(Def.Id);
				Data.Sounds.Add(Def);
			}
		}

		Seen.Reset();
		if (const FJsonArr* Items = R.Array(Root, TEXT("effects"), FString()))
		{
			for (int32 I = 0; I < Items->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("effects"), I);
				const FJsonObj Obj = (*Items)[I].IsValid() ? (*Items)[I]->AsObject() : nullptr;
				FSVEffectDef Def;
				Def.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				Def.Mesh = R.String(Obj, TEXT("mesh"), Ctx);
				Def.Material = R.String(Obj, TEXT("material"), Ctx);
				Def.Color = ReadColor(R, Obj, Ctx);
				Def.Count = R.Int(Obj, TEXT("count"), Ctx);
				Def.SizeM = R.Number(Obj, TEXT("size_m"), Ctx);
				Def.EndSizeM = R.OptionalNumber(Obj, TEXT("end_size_m"), Ctx, Def.SizeM);
				Def.SpreadM = R.OptionalNumber(Obj, TEXT("spread_m"), Ctx, 0.0);
				Def.RiseMps = R.OptionalNumber(Obj, TEXT("rise_mps"), Ctx, 0.0);
				Def.DurationS = R.Number(Obj, TEXT("duration_s"), Ctx);
				if (Def.Count < 1 || Def.Count > 64) { R.Error(Ctx + TEXT(".count"), TEXT("must be 1-64")); }
				if (Def.SizeM <= 0.0) { R.Error(Ctx + TEXT(".size_m"), TEXT("must be above 0")); }
				if (Def.DurationS <= 0.0) { R.Error(Ctx + TEXT(".duration_s"), TEXT("must be above 0")); }
				if (Seen.Contains(Def.Id)) { R.Error(Ctx, FString::Printf(TEXT("duplicate id '%s'"), *Def.Id.ToString())); }
				Seen.Add(Def.Id);
				Data.Effects.Add(Def);
			}
		}

		Seen.Reset();
		if (const FJsonArr* Items = R.Array(Root, TEXT("cues"), FString()))
		{
			for (int32 I = 0; I < Items->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("cues"), I);
				const FJsonObj Obj = (*Items)[I].IsValid() ? (*Items)[I]->AsObject() : nullptr;
				FSVCueDef Def;
				Def.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				FString S;
				if (Obj.IsValid() && Obj->TryGetStringField(TEXT("sound"), S)) { Def.Sound = FName(*S); }
				S.Reset();
				if (Obj.IsValid() && Obj->TryGetStringField(TEXT("effect"), S)) { Def.Effect = FName(*S); }
				if (Obj.IsValid()) { Obj->TryGetStringField(TEXT("subtitle"), Def.Subtitle); }
				Def.MinGapS = R.OptionalNumber(Obj, TEXT("min_gap_s"), Ctx, 0.0);
				if (Def.Sound.IsNone() && Def.Effect.IsNone()) { R.Error(Ctx, TEXT("needs a sound, an effect or both")); }
				if (Seen.Contains(Def.Id)) { R.Error(Ctx, FString::Printf(TEXT("duplicate id '%s'"), *Def.Id.ToString())); }
				Seen.Add(Def.Id);
				Data.Cues.Add(Def);
			}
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
			if (Obj.IsValid() && Obj->HasField(TEXT("rolls")))
			{
				Table.Rolls = R.Range(Obj, TEXT("rolls"), Ctx);
				if (Table.Rolls.Min < 1) { R.Error(Ctx + TEXT(".rolls"), TEXT("must be at least 1")); }
			}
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
					if (EntryObj.IsValid() && EntryObj->HasField(TEXT("count")))
					{
						Entry.Count = R.Range(EntryObj, TEXT("count"), EntryCtx);
						if (Entry.Count.Min < 1) { R.Error(EntryCtx + TEXT(".count"), TEXT("must be at least 1")); }
					}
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

	/** [x, y, z] of numbers. */
	FVector Vec3(const FReader& R, const FJsonObj& Obj, const TCHAR* Key, const FString& Ctx)
	{
		const FJsonArr* A = R.Array(Obj, Key, Ctx);
		TArray<double> V;
		if (A) { for (const TSharedPtr<FJsonValue>& E : *A) { double D = 0.0; if (E.IsValid() && E->TryGetNumber(D)) { V.Add(D); } } }
		if (V.Num() != 3) { if (A) { R.Error(FReader::Join(Ctx, Key), TEXT("must be [x, y, z]")); } return FVector::ZeroVector; }
		return FVector(V[0], V[1], V[2]);
	}

	TArray<FSVItemCost> Costs(const FReader& R, const FJsonObj& Obj, const TCHAR* Key, const FString& Ctx)
	{
		TArray<FSVItemCost> Out;
		if (const FJsonArr* List = R.Array(Obj, Key, Ctx))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString C = FString::Printf(TEXT("%s[%d]"), *FReader::Join(Ctx, Key), I);
				const FJsonObj E = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVItemCost Cost;
				Cost.Item = FName(*R.String(E, TEXT("item"), C));
				Cost.Count = R.Int(E, TEXT("count"), C);
				if (Cost.Count < 1) { R.Error(C + TEXT(".count"), TEXT("must be at least 1")); }
				Out.Add(Cost);
			}
		}
		return Out;
	}

	void ParseBuilding(const FJsonObj& Root, FSVBuildingData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("building"), Errors);
		Out.ConnectToleranceCm = R.Number(Root, TEXT("connect_tolerance_cm"), FString());
		Out.CornerOverlapCm = R.Number(Root, TEXT("corner_overlap_cm"), FString());
		Out.GroundToleranceCm = R.Number(Root, TEXT("ground_tolerance_cm"), FString());
		Out.GridM = R.Number(Root, TEXT("grid_m"), FString());
		Out.DecayPercentPerHour = R.Number(Root, TEXT("decay_percent_per_hour"), FString());
		Out.AnchorDecayPercentPerDay = R.Number(Root, TEXT("anchor_decay_percent_per_day"), FString());
		Out.DecayIntervalS = R.Number(Root, TEXT("decay_interval_s"), FString());
		Out.AnchorDamageMultiplier = R.Number(Root, TEXT("anchor_damage_multiplier"), FString());
		Out.SalvageFraction = R.Number(Root, TEXT("salvage_fraction"), FString());
		Out.BuildReachM = R.Number(Root, TEXT("build_reach_m"), FString());
		Out.CoreFallApartHours = R.Number(Root, TEXT("core_fall_apart_hours"), FString());
		if (Out.CoreFallApartHours <= 0.0) { R.Error(TEXT("core_fall_apart_hours"), TEXT("must be greater than 0")); }
		Out.RoofCheckM = R.Number(Root, TEXT("roof_check_m"), FString());
		Out.EchoStuckS = R.Number(Root, TEXT("echo_stuck_s"), FString());
		Out.EchoStuckSpeedFraction = R.Number(Root, TEXT("echo_stuck_speed_fraction"), FString());
		if (Out.GridM <= 0.0) { R.Error(TEXT("grid_m"), TEXT("must be greater than 0")); }
		if (Out.SalvageFraction > 1.0) { R.Error(TEXT("salvage_fraction"), TEXT("must be at most 1")); }
		Out.CraftedSalvageMinHealth = R.Number(Root, TEXT("crafted_salvage_min_health"), FString());
		if (Out.CraftedSalvageMinHealth < 0.0 || Out.CraftedSalvageMinHealth > 1.0) { R.Error(TEXT("crafted_salvage_min_health"), TEXT("must be 0-1")); }
		if (Out.AnchorDamageMultiplier > 1.0) { R.Error(TEXT("anchor_damage_multiplier"), TEXT("must be at most 1")); }
		if (Out.DecayIntervalS <= 0.0) { R.Error(TEXT("decay_interval_s"), TEXT("must be greater than 0")); }
		if (const FJsonObj M = R.Object(Root, TEXT("damage_multipliers"), FString()))
		{
			for (const TCHAR* Source : { TEXT("melee"), TEXT("firearm"), TEXT("explosive"), TEXT("echo") })
			{
				Out.DamageMultipliers.Add(FName(Source), R.Number(M, Source, TEXT("damage_multipliers")));
			}
		}
		if (const FJsonObj C = R.Object(Root, TEXT("collapse"), FString()))
		{
			Out.CollapseWaveS = R.Number(C, TEXT("wave_s"), TEXT("collapse"));
			Out.MaxBreaksPerWave = R.Int(C, TEXT("max_breaks_per_wave"), TEXT("collapse"));
			Out.ClientMaxDebris = R.Int(C, TEXT("client_max_debris"), TEXT("collapse"));
			Out.DebrisSeconds = R.Number(C, TEXT("debris_seconds"), TEXT("collapse"));
			Out.DebrisChunksPerCell = R.Int(C, TEXT("debris_chunks_per_cell"), TEXT("collapse"));
			Out.CollapseNoiseRadiusM = R.Number(C, TEXT("noise_radius_m"), TEXT("collapse"));
			if (Out.CollapseWaveS <= 0.0 || Out.MaxBreaksPerWave < 1) { R.Error(TEXT("collapse"), TEXT("wave_s and max_breaks_per_wave must be greater than 0")); }
		}
		if (const FJsonObj P = R.Object(Root, TEXT("plots"), FString()))
		{
			Out.PlotSizeM = R.Number(P, TEXT("size_m"), TEXT("plots"));
			Out.PlotGapM = R.Number(P, TEXT("gap_m"), TEXT("plots"));
			Out.PlotMarginM = R.Number(P, TEXT("margin_m"), TEXT("plots"));
			if (Out.PlotSizeM <= 0.0) { R.Error(TEXT("plots.size_m"), TEXT("must be greater than 0")); }
		}
		Out.ClaimCost = Costs(R, Root, TEXT("claim_cost"), FString());
		if (const FJsonArr* List = R.Array(Root, TEXT("materials"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("materials"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVMaterialDef M;
				M.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				M.Item = FName(*R.String(Obj, TEXT("item"), Ctx));
				M.Health = R.Number(Obj, TEXT("health"), Ctx);
				M.Weight = R.Number(Obj, TEXT("weight"), Ctx);
				M.Capacity = R.Number(Obj, TEXT("capacity"), Ctx);
				M.Span = R.Int(Obj, TEXT("span"), Ctx);
				if (M.Health <= 0.0 || M.Weight <= 0.0 || M.Capacity <= 0.0) { R.Error(Ctx, TEXT("health, weight and capacity must be greater than 0")); }
				if (Out.FindMaterial(M.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate material")); }
				Out.Materials.Add(M);
			}
		}
		if (const FJsonObj G = R.Object(Root, TEXT("generated_cell"), FString()))
		{
			Out.CellHealthMultiplier = R.Number(G, TEXT("health_multiplier"), TEXT("generated_cell"));
			Out.CellWeightMultiplier = R.Number(G, TEXT("weight_multiplier"), TEXT("generated_cell"));
			Out.CellCapacityMultiplier = R.Number(G, TEXT("capacity_multiplier"), TEXT("generated_cell"));
		}
		static const TMap<FString, ESVPieceKind> Kinds = { { TEXT("foundation"), ESVPieceKind::Foundation }, { TEXT("wall"), ESVPieceKind::Wall },
			{ TEXT("door"), ESVPieceKind::Door }, { TEXT("floor"), ESVPieceKind::Floor }, { TEXT("roof"), ESVPieceKind::Roof }, { TEXT("stairs"), ESVPieceKind::Stairs },
			{ TEXT("chest"), ESVPieceKind::Chest }, { TEXT("bank"), ESVPieceKind::Bank }, { TEXT("claim_marker"), ESVPieceKind::ClaimMarker }, { TEXT("core"), ESVPieceKind::Core },
			{ TEXT("workbench"), ESVPieceKind::Workbench }, { TEXT("workshop"), ESVPieceKind::Workshop } };
		if (const FJsonArr* List = R.Array(Root, TEXT("pieces"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("pieces"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVPieceDef P;
				P.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				P.Name = R.String(Obj, TEXT("name"), Ctx);
				const FString Kind = R.String(Obj, TEXT("kind"), Ctx);
				if (const ESVPieceKind* K = Kinds.Find(Kind)) { P.Kind = *K; }
				else if (!Kind.IsEmpty()) { R.Error(Ctx + TEXT(".kind"), FString::Printf(TEXT("unknown kind '%s'"), *Kind)); }
				P.Material = FName(*R.String(Obj, TEXT("material"), Ctx));
				if (!Out.FindMaterial(P.Material)) { R.Error(Ctx + TEXT(".material"), FString::Printf(TEXT("missing reference: no material '%s'"), *P.Material.ToString())); }
				if (Obj.IsValid() && Obj->HasField(TEXT("item")))
				{
					// M6.4 (owner ruling): a special piece is placed with its crafted item.
					P.Item = FName(*R.String(Obj, TEXT("item"), Ctx));
					P.Cost = { { P.Item, 1 } };
					P.RepairCost = Costs(R, Obj, TEXT("repair_cost"), Ctx);
					if (Obj->HasField(TEXT("cost"))) { R.Error(Ctx, TEXT("a piece placed with an item has no cost")); }
				}
				else
				{
					P.Cost = Costs(R, Obj, TEXT("cost"), Ctx);
				}
				P.HealthMultiplier = R.Number(Obj, TEXT("health_multiplier"), Ctx);
				P.WeightMultiplier = R.Number(Obj, TEXT("weight_multiplier"), Ctx);
				if (P.HealthMultiplier <= 0.0 || P.WeightMultiplier <= 0.0) { R.Error(Ctx, TEXT("health_multiplier and weight_multiplier must be greater than 0")); }
				P.bFree = FReader::OptionalBool(Obj, TEXT("free"), false);
				P.Slots = static_cast<int32>(R.OptionalNumber(Obj, TEXT("slots"), Ctx, 0.0));
				if (P.Kind == ESVPieceKind::Chest && P.Slots < 1) { R.Error(Ctx + TEXT(".slots"), TEXT("a chest needs at least 1 slot")); }
				if (const FJsonArr* Shapes = R.Array(Obj, TEXT("shapes"), Ctx))
				{
					for (int32 S = 0; S < Shapes->Num(); ++S)
					{
						const FString SC = FString::Printf(TEXT("%s.shapes[%d]"), *Ctx, S);
						const FJsonObj SO = (*Shapes)[S].IsValid() ? (*Shapes)[S]->AsObject() : nullptr;
						FSVPieceShape Shape;
						Shape.OffsetM = Vec3(R, SO, TEXT("offset_m"), SC);
						Shape.SizeM = Vec3(R, SO, TEXT("size_m"), SC);
						Shape.PitchDeg = R.OptionalNumber(SO, TEXT("pitch_deg"), SC, 0.0);
						if (Shape.SizeM.GetMin() <= 0.0) { R.Error(SC + TEXT(".size_m"), TEXT("sizes must be greater than 0")); }
						P.Shapes.Add(Shape);
					}
					if (Shapes->IsEmpty()) { R.Error(Ctx + TEXT(".shapes"), TEXT("needs at least one shape")); }
				}
				if (Out.FindPiece(P.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate piece")); }
				Out.Pieces.Add(P);
			}
		}
		for (ESVPieceKind Needed : { ESVPieceKind::Bank, ESVPieceKind::Chest, ESVPieceKind::ClaimMarker, ESVPieceKind::Core, ESVPieceKind::Workbench, ESVPieceKind::Workshop })
		{
			if (!Out.FirstOfKind(Needed)) { R.Error(TEXT("pieces"), TEXT("needs a bank, a chest, a claim_marker, a core, a workbench and a workshop piece")); break; }
		}
		for (const FSVPieceDef& P : Out.Pieces)
		{
			if (P.IsStation() && !P.IsCrafted()) { R.Error(FString::Printf(TEXT("pieces.%s"), *P.Id.ToString()), TEXT("a crafting station is placed with a crafted item (item)")); }
		}
	}

	void ParseRecipes(const FJsonObj& Root, FSVRecipeData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("recipes"), Errors);
		Out.StationReachM = R.Number(Root, TEXT("station_reach_m"), FString());
		Out.CancelMoveM = R.Number(Root, TEXT("cancel_move_m"), FString());
		Out.RepairMaxLoss = R.Number(Root, TEXT("repair_max_loss"), FString());
		Out.RepairTimeS = R.Number(Root, TEXT("repair_time_s"), FString());
		Out.UpgradeTimeS = R.Number(Root, TEXT("upgrade_time_s"), FString());
		if (Out.StationReachM <= 0.0) { R.Error(TEXT("station_reach_m"), TEXT("must be above 0")); }
		if (Out.CancelMoveM <= 0.0) { R.Error(TEXT("cancel_move_m"), TEXT("must be above 0")); }
		if (Out.RepairMaxLoss <= 0.0 || Out.RepairMaxLoss >= 1.0) { R.Error(TEXT("repair_max_loss"), TEXT("must be above 0 and below 1")); }
		static const TMap<FString, ESVStation> Stations = { { TEXT("hand"), ESVStation::Hand }, { TEXT("workbench"), ESVStation::Workbench }, { TEXT("workshop"), ESVStation::Workshop } };
		if (const FJsonArr* List = R.Array(Root, TEXT("recipes"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("recipes"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVRecipeDef D;
				D.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				D.Output = FName(*R.String(Obj, TEXT("output"), Ctx));
				D.Count = R.Int(Obj, TEXT("count"), Ctx);
				D.TimeS = R.Number(Obj, TEXT("time_s"), Ctx);
				const FString Station = R.String(Obj, TEXT("station"), Ctx);
				if (const ESVStation* S = Stations.Find(Station)) { D.Station = *S; }
				else { R.Error(Ctx + TEXT(".station"), FString::Printf(TEXT("unknown station '%s' (hand, workbench or workshop)"), *Station)); }
				D.Inputs = Costs(R, Obj, TEXT("inputs"), Ctx);
				if (D.Count < 1) { R.Error(Ctx + TEXT(".count"), TEXT("must be at least 1")); }
				if (D.TimeS <= 0.0) { R.Error(Ctx + TEXT(".time_s"), TEXT("must be above 0")); }
				if (D.Inputs.IsEmpty()) { R.Error(Ctx + TEXT(".inputs"), TEXT("needs at least one input")); }
				if (Out.Find(D.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate recipe")); }
				Out.Recipes.Add(D);
			}
		}
		if (const FJsonObj Repairs = R.Object(Root, TEXT("repairs"), FString()))
		{
			for (const auto& Pair : Repairs->Values)
			{
				const FString Item = KeyToString(Pair.Key);
				TSharedPtr<FJsonObject> Wrap = MakeShared<FJsonObject>();
				Wrap->SetField(TEXT("cost"), Pair.Value);
				TArray<FSVItemCost> Cost = Costs(R, Wrap, TEXT("cost"), FString::Printf(TEXT("repairs.%s"), *Item));
				if (Cost.IsEmpty()) { R.Error(FString::Printf(TEXT("repairs.%s"), *Item), TEXT("needs at least one item")); }
				Out.Repairs.Add(FName(*Item), MoveTemp(Cost));
			}
		}
	}

	void ParseSurvivors(const FJsonObj& Root, FSVSurvivorData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("survivors"), Errors);
		auto Positive = [&R](const FJsonObj& Obj, const TCHAR* Key, const FString& Ctx)
		{
			const double V = R.Number(Obj, Key, Ctx);
			if (V <= 0.0) { R.Error(Ctx.IsEmpty() ? FString(Key) : Ctx + TEXT(".") + Key, TEXT("must be above 0")); }
			return V;
		};
		if (const FJsonArr* List = R.Array(Root, TEXT("name_syllables"), FString()))
		{
			for (const TSharedPtr<FJsonValue>& V : *List)
			{
				FString S;
				if (V.IsValid() && V->TryGetString(S) && !S.IsEmpty()) { Out.NameSyllables.Add(S); }
			}
			if (Out.NameSyllables.Num() < 4) { R.Error(TEXT("name_syllables"), TEXT("needs at least 4 syllables")); }
		}
		Out.PocketsTable = FName(*R.String(Root, TEXT("pockets_table"), FString()));
		Out.PackSlots = R.Int(Root, TEXT("pack_slots"), FString());
		Out.PackKg = Positive(Root, TEXT("pack_kg"), FString());
		if (Out.PackSlots < 1) { R.Error(TEXT("pack_slots"), TEXT("must be at least 1")); }
		if (const FJsonObj G = R.Object(Root, TEXT("gather"), FString()))
		{
			Out.GatherSearchRadiusM = Positive(G, TEXT("search_radius_m"), TEXT("gather"));
			Out.TakeReachM = Positive(G, TEXT("take_reach_m"), TEXT("gather"));
			Out.GatherRestS = R.Number(G, TEXT("rest_s"), TEXT("gather"));
			Out.FullStacks = R.Int(G, TEXT("full_stacks"), TEXT("gather"));
		}
		if (const FJsonObj F = R.Object(Root, TEXT("fight"), FString()))
		{
			Out.SenseM = Positive(F, TEXT("sense_m"), TEXT("fight"));
			Out.MaxStage = R.Int(F, TEXT("max_stage"), TEXT("fight"));
			Out.RecruitMaxStage = R.Int(F, TEXT("recruit_max_stage"), TEXT("fight"));
			Out.MeleeReachM = Positive(F, TEXT("melee_reach_m"), TEXT("fight"));
			Out.RangedKeepM = Positive(F, TEXT("ranged_keep_m"), TEXT("fight"));
			Out.UnarmedDamage = R.Number(F, TEXT("unarmed_damage"), TEXT("fight"));
		}
		if (const FJsonObj B = R.Object(Root, TEXT("barter"), FString()))
		{
			Out.Margin = R.Number(B, TEXT("margin"), TEXT("barter"));
			Out.NeedMultiplier = Positive(B, TEXT("need_multiplier"), TEXT("barter"));
			Out.TalkReachM = Positive(B, TEXT("talk_reach_m"), TEXT("barter"));
			if (Out.Margin < 1.0) { R.Error(TEXT("barter.margin"), TEXT("must be at least 1")); }
		}
		if (const FJsonObj J = R.Object(Root, TEXT("join"), FString()))
		{
			if (const FJsonArr* Points = R.Array(J, TEXT("chance_by_alignment"), TEXT("join")))
			{
				for (const TSharedPtr<FJsonValue>& V : *Points)
				{
					const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
					double A = 0.0, C = 0.0;
					if (!V.IsValid() || !V->TryGetArray(P) || P->Num() != 2 || !(*P)[0]->TryGetNumber(A) || !(*P)[1]->TryGetNumber(C) || C < 0.0 || C > 1.0)
					{
						R.Error(TEXT("join.chance_by_alignment"), TEXT("must be a list of [alignment, chance 0-1]"));
						continue;
					}
					if (!Out.JoinChance.IsEmpty() && A <= Out.JoinChance.Last().X) { R.Error(TEXT("join.chance_by_alignment"), TEXT("alignments must rise")); }
					Out.JoinChance.Add(FVector2D(A, C));
				}
				if (Out.JoinChance.IsEmpty()) { R.Error(TEXT("join.chance_by_alignment"), TEXT("needs at least one point")); }
			}
			Out.AskAgainS = R.Number(J, TEXT("ask_again_s"), TEXT("join"));
		}
		if (const FJsonObj Rec = R.Object(Root, TEXT("recruit"), FString()))
		{
			Out.FollowDistanceM = Positive(Rec, TEXT("follow_distance_m"), TEXT("recruit"));
			Out.HomeRadiusM = Positive(Rec, TEXT("home_radius_m"), TEXT("recruit"));
		}
		if (const FJsonArr* List = R.Array(Root, TEXT("training"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const TSharedPtr<FJsonObject>* Obj = nullptr;
				const FString Ctx = FString::Printf(TEXT("training[%d]"), I);
				if (!(*List)[I].IsValid() || !(*List)[I]->TryGetObject(Obj) || !Obj) { R.Error(Ctx, TEXT("must be an object")); continue; }
				FSVTrainingDef T;
				T.Stat = FName(*R.String(*Obj, TEXT("stat"), Ctx));
				T.Name = R.String(*Obj, TEXT("name"), Ctx);
				T.Catalyst = R.Int(*Obj, TEXT("catalyst"), Ctx);
				T.Step = Positive(*Obj, TEXT("step"), Ctx);
				T.MaxPoints = R.Int(*Obj, TEXT("max_points"), Ctx);
				if (T.Stat != TEXT("health") && T.Stat != TEXT("damage")) { R.Error(Ctx + TEXT(".stat"), TEXT("must be health or damage")); }
				if (T.Catalyst < 1 || T.MaxPoints < 1) { R.Error(Ctx, TEXT("catalyst and max_points must be at least 1")); }
				Out.Training.Add(T);
			}
		}
		if (const FJsonObj V = R.Object(Root, TEXT("values"), FString()))
		{
			for (const auto& Pair : V->Values)
			{
				double N = -1.0;
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetNumber(N) || N < 0.0) { R.Error(TEXT("values.") + KeyToString(Pair.Key), TEXT("must be a number 0 or more")); continue; }
				Out.Values.Add(FName(*KeyToString(Pair.Key)), FMath::RoundToInt32(N));
			}
		}
	}

	void ParseVehicles(const FJsonObj& Root, FSVVehicleData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("vehicles"), Errors);
		auto Positive = [&R](const FJsonObj& Obj, const TCHAR* Key, const FString& Ctx)
		{
			const double V = R.Number(Obj, Key, Ctx);
			if (V <= 0.0) { R.Error(Ctx.IsEmpty() ? FString(Key) : Ctx + TEXT(".") + Key, TEXT("must be above 0")); }
			return V;
		};
		auto Numbers = [&R](const TSharedPtr<FJsonValue>& Value, int32 Count, const FString& Ctx, TArray<double>& Out) -> bool
		{
			const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
			Out.Reset();
			if (!Value.IsValid() || !Value->TryGetArray(List) || (Count > 0 && List->Num() != Count))
			{
				R.Error(Ctx, Count > 0 ? FString::Printf(TEXT("must be a list of %d numbers"), Count) : FString(TEXT("must be a list of numbers")));
				return false;
			}
			for (const TSharedPtr<FJsonValue>& V : *List)
			{
				double N = 0.0;
				if (!V.IsValid() || !V->TryGetNumber(N)) { R.Error(Ctx, TEXT("must hold only numbers")); return false; }
				Out.Add(N);
			}
			return true;
		};
		Out.EnterReachM = Positive(Root, TEXT("enter_reach_m"), FString());
		Out.ActionReachM = Positive(Root, TEXT("action_reach_m"), FString());
		Out.ExitMaxSpeedMps = Positive(Root, TEXT("exit_max_speed_mps"), FString());
		Out.SendHz = Positive(Root, TEXT("send_hz"), FString());
		Out.SpeedTolerance = Positive(Root, TEXT("speed_tolerance"), FString());
		Out.NoiseIntervalS = Positive(Root, TEXT("noise_interval_s"), FString());
		Out.CrashSpeedMps = Positive(Root, TEXT("crash_speed_mps"), FString());
		Out.CrashDamagePerMps = R.Number(Root, TEXT("crash_damage_per_mps"), FString());
		Out.RamSpeedMps = Positive(Root, TEXT("ram_speed_mps"), FString());
		Out.RamDamagePerMps = R.Number(Root, TEXT("ram_damage_per_mps"), FString());
		Out.RamSelfFraction = R.Number(Root, TEXT("ram_self_fraction"), FString());
		Out.RamRepeatS = Positive(Root, TEXT("ram_repeat_s"), FString());
		Out.DestroyedEjectDamage = R.Number(Root, TEXT("destroyed_eject_damage"), FString());
		Out.MaxArmour = R.Number(Root, TEXT("max_armour"), FString());
		if (Out.SpeedTolerance < 1.0) { R.Error(TEXT("speed_tolerance"), TEXT("must be at least 1")); }
		if (Out.MaxArmour < 0.0 || Out.MaxArmour >= 1.0) { R.Error(TEXT("max_armour"), TEXT("must be 0 or more and below 1")); }
		if (const FJsonObj M = R.Object(Root, TEXT("damage_multipliers"), FString()))
		{
			Numbers(M->TryGetField(TEXT("echo_by_stage")), 0, TEXT("damage_multipliers.echo_by_stage"), Out.EchoDamageByStage);
			Out.FirearmDamage = R.Number(M, TEXT("firearm"), TEXT("damage_multipliers"));
			Out.MeleeDamage = R.Number(M, TEXT("melee"), TEXT("damage_multipliers"));
			Out.ExplosiveDamage = R.Number(M, TEXT("explosive"), TEXT("damage_multipliers"));
			Out.OtherDamage = R.Number(M, TEXT("other"), TEXT("damage_multipliers"));
		}
		if (const FJsonObj P = R.Object(Root, TEXT("plate"), FString()))
		{
			Out.PlateItem = FName(*R.String(P, TEXT("item"), TEXT("plate")));
			Out.PlateArmour = Positive(P, TEXT("armour"), TEXT("plate"));
			Out.PlateSpeedLoss = R.Number(P, TEXT("speed_loss"), TEXT("plate"));
			Out.PlateFitS = Positive(P, TEXT("fit_time_s"), TEXT("plate"));
			Out.PlateRemoveS = Positive(P, TEXT("remove_time_s"), TEXT("plate"));
			if (Out.PlateSpeedLoss < 0.0 || Out.PlateSpeedLoss >= 0.2) { R.Error(TEXT("plate.speed_loss"), TEXT("must be 0 or more and below 0.2")); }
		}
		if (const FJsonObj F = R.Object(Root, TEXT("fuel"), FString()))
		{
			Out.CanItem = FName(*R.String(F, TEXT("can_item"), TEXT("fuel")));
			Out.PumpItem = FName(*R.String(F, TEXT("pump_item"), TEXT("fuel")));
			Out.RefuelS = Positive(F, TEXT("refuel_time_s"), TEXT("fuel"));
			Out.PumpS = Positive(F, TEXT("pump_time_s"), TEXT("fuel"));
			Out.FillCanS = Positive(F, TEXT("fill_can_time_s"), TEXT("fuel"));
			Out.StationFuelL = R.Range(F, TEXT("station_fuel_l"), TEXT("fuel"));
			Out.StationReachM = Positive(F, TEXT("station_reach_m"), TEXT("fuel"));
		}
		if (const FJsonObj Fill = R.Object(Root, TEXT("can_fill"), FString()))
		{
			for (const auto& Pair : Fill->Values)
			{
				const FString Key = KeyToString(Pair.Key);
				const FString Ctx = TEXT("can_fill.") + Key;
				const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
				TArray<FVector2D>& Entries = Out.CanFill.Add(FName(*Key));
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetArray(List) || List->IsEmpty()) { R.Error(Ctx, TEXT("must be a list of [fraction, weight]")); continue; }
				for (const TSharedPtr<FJsonValue>& V : *List)
				{
					TArray<double> N;
					if (Numbers(V, 2, Ctx, N))
					{
						if (N[0] < 0.0 || N[0] > 1.0 || N[1] <= 0.0) { R.Error(Ctx, TEXT("fractions must be 0-1 and weights above 0")); }
						Entries.Add(FVector2D(N[0], N[1]));
					}
				}
			}
			if (!Out.CanFill.Contains(TEXT("default"))) { R.Error(TEXT("can_fill"), TEXT("needs a default")); }
		}
		if (const FJsonObj Rep = R.Object(Root, TEXT("repair"), FString()))
		{
			Out.RepairCost = Costs(R, Rep, TEXT("cost"), TEXT("repair"));
			Out.RepairFraction = Positive(Rep, TEXT("fraction"), TEXT("repair"));
			Out.RepairS = Positive(Rep, TEXT("time_s"), TEXT("repair"));
			if (Out.RepairCost.IsEmpty()) { R.Error(TEXT("repair.cost"), TEXT("needs at least one item")); }
		}
		if (const FJsonObj S = R.Object(Root, TEXT("spawn"), FString()))
		{
			TArray<double> N;
			if (Numbers(S->TryGetField(TEXT("fuel_fraction")), 2, TEXT("spawn.fuel_fraction"), N)) { Out.SpawnFuel = FVector2D(N[0], N[1]); }
			if (Numbers(S->TryGetField(TEXT("health_fraction")), 2, TEXT("spawn.health_fraction"), N)) { Out.SpawnHealth = FVector2D(N[0], N[1]); }
			Out.TrunkCanChance = R.Number(S, TEXT("trunk_can_chance"), TEXT("spawn"));
			if (Out.SpawnFuel.X < 0.0 || Out.SpawnFuel.X > Out.SpawnFuel.Y || Out.SpawnFuel.Y > 1.0) { R.Error(TEXT("spawn.fuel_fraction"), TEXT("must be [min, max] within 0-1")); }
			if (Out.SpawnHealth.X <= 0.0 || Out.SpawnHealth.X > Out.SpawnHealth.Y || Out.SpawnHealth.Y > 1.0) { R.Error(TEXT("spawn.health_fraction"), TEXT("must be [min, max] above 0 and at most 1")); }
		}
		if (const FJsonObj W = R.Object(Root, TEXT("type_weights"), FString()))
		{
			for (const auto& Pair : W->Values)
			{
				const FString Zone = KeyToString(Pair.Key);
				const TSharedPtr<FJsonObject>* Obj = nullptr;
				TArray<TPair<FName, double>>& List = Out.TypeWeights.Add(FName(*Zone));
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetObject(Obj) || !Obj) { R.Error(TEXT("type_weights.") + Zone, TEXT("must be an object of type weights")); continue; }
				for (const auto& T : (*Obj)->Values)
				{
					double Weight = 0.0;
					if (!T.Value.IsValid() || !T.Value->TryGetNumber(Weight) || Weight < 0.0) { R.Error(TEXT("type_weights.") + Zone, TEXT("weights must be numbers 0 or more")); }
					List.Add(TPair<FName, double>(FName(*KeyToString(T.Key)), Weight));
				}
			}
			if (!Out.TypeWeights.Contains(TEXT("default"))) { R.Error(TEXT("type_weights"), TEXT("needs a default")); }
		}
		if (const FJsonArr* List = R.Array(Root, TEXT("types"), FString()))
		{
			for (int32 I = 0; I < List->Num(); ++I)
			{
				const FString Ctx = Idx(TEXT("types"), I);
				const FJsonObj Obj = (*List)[I].IsValid() ? (*List)[I]->AsObject() : nullptr;
				FSVVehicleTypeDef T;
				T.Id = FName(*R.String(Obj, TEXT("id"), Ctx));
				T.Name = R.String(Obj, TEXT("name"), Ctx);
				T.Visual = FName(*R.String(Obj, TEXT("visual"), Ctx));
				TArray<double> N;
				if (Obj.IsValid() && Numbers(Obj->TryGetField(TEXT("size_m")), 3, Ctx + TEXT(".size_m"), N)) { T.SizeM = FVector(N[0], N[1], N[2]); }
				if (T.SizeM.GetMin() <= 0.0) { R.Error(Ctx + TEXT(".size_m"), TEXT("must be [width, length, height], all above 0")); }
				const FJsonArr* Seats = R.Array(Obj, TEXT("seats"), Ctx);
				for (int32 S = 0; Seats && S < Seats->Num(); ++S)
				{
					if (Numbers((*Seats)[S], 3, Ctx + TEXT(".seats"), N)) { T.Seats.Add(FVector(N[0], N[1], N[2])); }
				}
				if (T.Seats.IsEmpty() || T.Seats.Num() > 8) { R.Error(Ctx + TEXT(".seats"), TEXT("needs 1-8 seats")); }
				T.MaxSpeedMps = Positive(Obj, TEXT("max_speed_mps"), Ctx);
				T.ReverseMps = Positive(Obj, TEXT("reverse_mps"), Ctx);
				T.AccelMps2 = Positive(Obj, TEXT("accel_mps2"), Ctx);
				T.BrakeMps2 = Positive(Obj, TEXT("brake_mps2"), Ctx);
				T.CoastMps2 = Positive(Obj, TEXT("coast_mps2"), Ctx);
				T.TurnDegS = Positive(Obj, TEXT("turn_deg_s"), Ctx);
				T.Health = Positive(Obj, TEXT("health"), Ctx);
				T.Armour = R.Number(Obj, TEXT("armour"), Ctx);
				T.TankL = Positive(Obj, TEXT("tank_l"), Ctx);
				T.FuelPerKm = Positive(Obj, TEXT("fuel_per_km"), Ctx);
				T.IdleFuelPerMin = R.Number(Obj, TEXT("idle_fuel_per_min"), Ctx);
				T.NoiseM = Positive(Obj, TEXT("noise_m"), Ctx);
				T.MaxPlates = R.Int(Obj, TEXT("max_plates"), Ctx);
				T.bShieldsRiders = FReader::OptionalBool(Obj, TEXT("shields_riders"), false);
				if (T.Armour < 0.0 || T.Armour >= 1.0) { R.Error(Ctx + TEXT(".armour"), TEXT("must be 0 or more and below 1")); }
				if (T.MaxPlates < 0 || T.MaxPlates > 12) { R.Error(Ctx + TEXT(".max_plates"), TEXT("must be 0-12")); }
				if (T.ReverseMps > T.MaxSpeedMps) { R.Error(Ctx + TEXT(".reverse_mps"), TEXT("must not be above max_speed_mps")); }
				if (Out.Find(T.Id)) { R.Error(Ctx + TEXT(".id"), TEXT("duplicate vehicle type")); }
				Out.Types.Add(T);
			}
			if (Out.Types.IsEmpty()) { R.Error(TEXT("types"), TEXT("needs at least one vehicle type")); }
		}
		if (const FJsonObj D = R.Object(Root, TEXT("drone"), FString()))
		{
			FSVDroneData& Dr = Out.Drone;
			Dr.Item = FName(*R.String(D, TEXT("item"), TEXT("drone")));
			Dr.RangeM = Positive(D, TEXT("range_m"), TEXT("drone"));
			Dr.RechargeS = Positive(D, TEXT("recharge_s"), TEXT("drone"));
			Dr.SpeedMps = Positive(D, TEXT("speed_mps"), TEXT("drone"));
			Dr.VerticalMps = Positive(D, TEXT("vertical_mps"), TEXT("drone"));
			Dr.Health = Positive(D, TEXT("health"), TEXT("drone"));
			Dr.NoiseM = Positive(D, TEXT("noise_m"), TEXT("drone"));
			Dr.PickupReachM = Positive(D, TEXT("pickup_reach_m"), TEXT("drone"));
			Dr.LaunchHeightM = Positive(D, TEXT("launch_height_m"), TEXT("drone"));
			Dr.MaxHeightM = Positive(D, TEXT("max_height_m"), TEXT("drone"));
			Dr.SendHz = Positive(D, TEXT("send_hz"), TEXT("drone"));
		}
	}

	void ParseSunDamage(const FJsonObj& Root, FSVSunDamageData& Out, TArray<FString>& Errors)
	{
		const FReader R(TEXT("sun_damage"), Errors);
		Out.BaseHours = R.Number(Root, TEXT("base_hours"), FString());
		Out.TierHours = R.Number(Root, TEXT("tier_hours"), FString());
		Out.DurabilityHours = R.Number(Root, TEXT("durability_hours"), FString());
		Out.FadeAt = R.Number(Root, TEXT("fade_at"), FString());
		Out.CrackAt = R.Number(Root, TEXT("crack_at"), FString());
		Out.CheckIntervalS = R.Number(Root, TEXT("check_interval_s"), FString());
		if (Out.BaseHours <= 0.0) { R.Error(TEXT("base_hours"), TEXT("must be greater than 0")); }
		if (Out.CheckIntervalS <= 0.0) { R.Error(TEXT("check_interval_s"), TEXT("must be greater than 0")); }
		if (!(Out.FadeAt < Out.CrackAt && Out.CrackAt < 1.0)) { R.Error(TEXT("fade_at"), TEXT("thresholds out of order: need fade_at < crack_at < 1")); }
		if (const FJsonObj T = R.Object(Root, TEXT("tiers"), FString()))
		{
			for (const auto& Pair : T->Values)
			{
				const FString Name = KeyToString(Pair.Key);
				const int32 Value = R.Int(T, *Name, TEXT("tiers"));
				Out.Tiers.Add(FName(*Name), Value);
				Out.MaxTier = FMath::Max(Out.MaxTier, Value);
			}
			if (Out.MaxTier < 1) { R.Error(TEXT("tiers"), TEXT("needs tiers above 0")); }
		}
	}

	/** Checks references between files (missing references). */
	void CrossValidate(const FSVGameData& Data, TArray<FString>& Errors)
	{
		// M6.8: cues name real sounds and effects, and every cue gameplay code sends exists (GAME_SPEC 13.1).
		for (const FSVCueDef& Cue : Data.Cues)
		{
			if (!Cue.Sound.IsNone() && !Data.FindSound(Cue.Sound)) { Errors.Add(FString::Printf(TEXT("visuals.json: cue '%s': missing reference: no sound '%s'"), *Cue.Id.ToString(), *Cue.Sound.ToString())); }
			if (!Cue.Effect.IsNone() && !Data.FindEffect(Cue.Effect)) { Errors.Add(FString::Printf(TEXT("visuals.json: cue '%s': missing reference: no effect '%s'"), *Cue.Id.ToString(), *Cue.Effect.ToString())); }
			if (const FSVSoundDef* S = Data.FindSound(Cue.Sound); S && S->bLoop) { Errors.Add(FString::Printf(TEXT("visuals.json: cue '%s': sound '%s' loops (a cue plays once)"), *Cue.Id.ToString(), *Cue.Sound.ToString())); }
		}
		{
			using namespace SolarVoid::Cues;
			TArray<FName> Needed = { FireMelee, FireBow, FireGun, HitEcho, HitBody, HitStructure, Explosion, ZoneCollapse, BuildingBreak, PvpOn };
			for (int32 Stage = 1; Stage <= Data.Echoes.Stages.Num(); ++Stage)
			{
				for (const TCHAR* What : { TEXT("idle"), TEXT("alert"), TEXT("attack") })
				{
					Needed.Add(Echo(Stage, What));
				}
			}
			for (const FName Id : Needed)
			{
				if (!Data.FindCue(Id)) { Errors.Add(FString::Printf(TEXT("visuals.json: missing reference: no cue '%s' (M6.8)"), *Id.ToString())); }
			}
			// GAME_SPEC 13: each Echo stage has its own sound: no two stages share one idle sound.
			TMap<FName, int32> IdleOwner;
			for (int32 Stage = 1; Stage <= Data.Echoes.Stages.Num(); ++Stage)
			{
				const FSVCueDef* Cue = Data.FindCue(Echo(Stage, TEXT("idle")));
				if (!Cue || Cue->Sound.IsNone())
				{
					continue;
				}
				if (const int32* Other = IdleOwner.Find(Cue->Sound)) { Errors.Add(FString::Printf(TEXT("visuals.json: Echo stages %d and %d share the idle sound '%s' (each stage needs its own)"), *Other, Stage, *Cue->Sound.ToString())); }
				IdleOwner.Add(Cue->Sound, Stage);
			}
			const FSVSoundDef* Ambient = Data.FindSound(Data.Audio.AmbientSound);
			if (!Ambient) { Errors.Add(FString::Printf(TEXT("visuals.json: audio.ambient_sound: missing reference: no sound '%s'"), *Data.Audio.AmbientSound.ToString())); }
			else if (!Ambient->bLoop) { Errors.Add(TEXT("visuals.json: audio.ambient_sound: the ambient sound must loop")); }
		}
		// M5: building costs, materials and explosives name real items; every item tier has a sun-damage time.
		auto CheckItem = [&](FName Item, const FString& Where)
		{
			if (!Data.Items.Find(Item)) { Errors.Add(FString::Printf(TEXT("%s: missing reference: no item '%s' in items.json"), *Where, *Item.ToString())); }
		};
		for (const FSVMaterialDef& M : Data.Building.Materials) { CheckItem(M.Item, FString::Printf(TEXT("building.json: material '%s'"), *M.Id.ToString())); }
		for (const FSVPieceDef& P : Data.Building.Pieces)
		{
			for (const FSVItemCost& C : P.Cost) { CheckItem(C.Item, FString::Printf(TEXT("building.json: piece '%s' cost"), *P.Id.ToString())); }
			// Structure pieces look like their material; furniture and stations have a look named like their kind.
			const bool bOwnLook = P.Kind == ESVPieceKind::Chest || P.Kind == ESVPieceKind::Bank || P.Kind == ESVPieceKind::ClaimMarker || P.Kind == ESVPieceKind::Core || P.IsStation();
			static const TMap<ESVPieceKind, FName> OwnLooks = { { ESVPieceKind::Chest, TEXT("chest") }, { ESVPieceKind::Bank, TEXT("bank") }, { ESVPieceKind::ClaimMarker, TEXT("claim_marker") },
				{ ESVPieceKind::Core, TEXT("core") }, { ESVPieceKind::Workbench, TEXT("workbench") }, { ESVPieceKind::Workshop, TEXT("workshop") } };
			const FName Visual = bOwnLook ? OwnLooks.FindRef(P.Kind) : FName(*FString::Printf(TEXT("building_%s"), *P.Material.ToString()));
			if (!Data.FindVisual(Visual)) { Errors.Add(FString::Printf(TEXT("building.json: piece '%s': missing reference: no visual '%s'"), *P.Id.ToString(), *Visual.ToString())); }
		}
		for (const FSVItemCost& C : Data.Building.ClaimCost) { CheckItem(C.Item, TEXT("building.json: claim_cost")); }
		// M6.4: crafted pieces and their items name each other; recipes, repairs and rare drops name real items.
		for (const FSVPieceDef& P : Data.Building.Pieces)
		{
			for (const FSVItemCost& C : P.RepairCost) { CheckItem(C.Item, FString::Printf(TEXT("building.json: piece '%s' repair_cost"), *P.Id.ToString())); }
			if (P.IsCrafted())
			{
				const FSVItemDef* Item = Data.Items.Find(P.Item);
				if (!Item || Item->Kind != ESVItemKind::Placeable || Item->Piece != P.Id)
				{
					Errors.Add(FString::Printf(TEXT("building.json: piece '%s' item '%s': missing reference: no placeable item in items.json that places this piece"), *P.Id.ToString(), *P.Item.ToString()));
				}
			}
		}
		for (const FSVItemDef& Item : Data.Items.Items)
		{
			if (Item.Kind == ESVItemKind::Placeable)
			{
				const FSVPieceDef* P = Data.Building.FindPiece(Item.Piece);
				if (!P || P->Item != Item.Id)
				{
					Errors.Add(FString::Printf(TEXT("items.json: item '%s' piece '%s': missing reference: no building.json piece placed with this item"), *Item.Id.ToString(), *Item.Piece.ToString()));
				}
			}
		}
		for (const FSVRecipeDef& Recipe : Data.Recipes.Recipes)
		{
			const FString Where = FString::Printf(TEXT("recipes.json: recipe '%s'"), *Recipe.Id.ToString());
			CheckItem(Recipe.Output, Where + TEXT(" output"));
			for (const FSVItemCost& C : Recipe.Inputs)
			{
				CheckItem(C.Item, Where + TEXT(" input"));
				if (C.Item == Recipe.Output) { Errors.Add(Where + TEXT(": an input is its own output")); }
				if (C.Item == Data.Items.CatalystItem || C.Item == Data.Items.LifeItem) { Errors.Add(Where + TEXT(": Catalyst and spare lives cannot be crafted with")); }
			}
			if (Recipe.Output == Data.Items.CatalystItem || Recipe.Output == Data.Items.LifeItem) { Errors.Add(Where + TEXT(": Catalyst and spare lives cannot be crafted")); }
			if (const FSVItemDef* Out = Data.Items.Find(Recipe.Output))
			{
				if (Out->Stack == 1 && Recipe.Count != 1) { Errors.Add(Where + TEXT(": an item that stacks 1 is crafted one at a time")); }
			}
		}
		for (const TPair<FName, TArray<FSVItemCost>>& Repair : Data.Recipes.Repairs)
		{
			const FString Where = FString::Printf(TEXT("recipes.json: repairs '%s'"), *Repair.Key.ToString());
			if (Data.MaxUses(Repair.Key) <= 0) { Errors.Add(Where + TEXT(": missing reference: not an item with durability")); }
			for (const FSVItemCost& C : Repair.Value)
			{
				CheckItem(C.Item, Where);
				if (Data.MaxUses(C.Item) > 0) { Errors.Add(Where + TEXT(": a repair cannot cost an item with durability")); }
			}
		}
		for (const FSVItemDef& Item : Data.Items.Items)
		{
			if (Item.Kind == ESVItemKind::Weapon && !Data.Recipes.Repairs.Contains(Item.Id))
			{
				Errors.Add(FString::Printf(TEXT("recipes.json: repairs: missing reference: weapon item '%s' has no repair"), *Item.Id.ToString()));
			}
		}
		{
			int32 DamageUps = 0;
			int32 DurabilityUps = 0;
			for (const FSVItemDef& Item : Data.Items.Items)
			{
				if (Item.Kind == ESVItemKind::Upgrade) { (Item.UpgradeEffect == ESVUpgradeEffect::Damage ? DamageUps : DurabilityUps) += 1; }
			}
			if (DamageUps > 1 || DurabilityUps > 1) { Errors.Add(TEXT("items.json: at most one upgrade item per effect (damage, durability)")); }
		}
		if (Data.Echoes.RareDropChance.Num() != Data.Echoes.Stages.Num())
		{
			Errors.Add(TEXT("echoes.json: rare_drops.chance_by_stage needs one chance per stage"));
		}
		for (const FSVWeightedItem& W : Data.Echoes.RareDrops)
		{
			const FSVItemDef* Item = Data.Items.Find(W.Item);
			if (!Item || Item->Kind != ESVItemKind::Upgrade)
			{
				Errors.Add(FString::Printf(TEXT("echoes.json: rare_drops item '%s': missing reference: not an upgrade item in items.json"), *W.Item.ToString()));
			}
		}
		// M6.5: vehicles.json names tools, items, loot tables, zone types and looks that exist.
		{
			const FSVVehicleData& V = Data.Vehicles;
			auto Tool = [&](FName Item, const TCHAR* Want, const TCHAR* Where)
			{
				const FSVItemDef* Def = Data.Items.Find(Item);
				if (!Def || Def->Kind != ESVItemKind::Tool || Def->Tool != FName(Want))
				{
					Errors.Add(FString::Printf(TEXT("vehicles.json: %s '%s': missing reference: not a %s tool in items.json"), Where, *Item.ToString(), Want));
				}
			};
			Tool(V.PlateItem, TEXT("vehicle_plate"), TEXT("plate.item"));
			Tool(V.CanItem, TEXT("fuel_can"), TEXT("fuel.can_item"));
			Tool(V.PumpItem, TEXT("hand_pump"), TEXT("fuel.pump_item"));
			Tool(V.Drone.Item, TEXT("drone"), TEXT("drone.item"));
			for (const FSVItemCost& C : V.RepairCost)
			{
				if (!Data.Items.Find(C.Item)) { Errors.Add(FString::Printf(TEXT("vehicles.json: repair.cost: missing reference: no item '%s'"), *C.Item.ToString())); }
			}
			for (const auto& Fill : V.CanFill)
			{
				if (Fill.Key != TEXT("default") && !Data.FindLootTable(Fill.Key))
				{
					Errors.Add(FString::Printf(TEXT("vehicles.json: can_fill.%s: missing reference: no loot table of that id"), *Fill.Key.ToString()));
				}
			}
			for (const auto& Weights : V.TypeWeights)
			{
				if (Weights.Key != TEXT("default") && !Data.Zones.FindType(Weights.Key))
				{
					Errors.Add(FString::Printf(TEXT("vehicles.json: type_weights.%s: missing reference: no zone type of that id"), *Weights.Key.ToString()));
				}
				double Sum = 0.0;
				for (const TPair<FName, double>& W : Weights.Value)
				{
					Sum += W.Value;
					if (!V.Find(W.Key)) { Errors.Add(FString::Printf(TEXT("vehicles.json: type_weights.%s: missing reference: no vehicle type '%s'"), *Weights.Key.ToString(), *W.Key.ToString())); }
				}
				if (Sum <= 0.0) { Errors.Add(FString::Printf(TEXT("vehicles.json: type_weights.%s: weights must add up to more than 0"), *Weights.Key.ToString())); }
			}
			for (const FSVVehicleTypeDef& T : V.Types)
			{
				if (!Data.FindVisual(T.Visual)) { Errors.Add(FString::Printf(TEXT("vehicles.json: type '%s': missing reference: no visual '%s'"), *T.Id.ToString(), *T.Visual.ToString())); }
			}
			for (const TCHAR* Look : { TEXT("vehicle_wreck"), TEXT("prop_fuel_pump"), TEXT("drone") })
			{
				if (!Data.FindVisual(FName(Look))) { Errors.Add(FString::Printf(TEXT("visuals.json: missing reference: no visual '%s' (M6.5)"), Look)); }
			}
			for (const FSVVehicleTypeDef& T : V.Types)
			{
				const FSVSoundDef* Engine = Data.FindSound(SolarVoid::Cues::EngineSound(T.Id));
				if (!Engine) { Errors.Add(FString::Printf(TEXT("visuals.json: missing reference: no sound '%s' (the engine of vehicle type '%s', M6.8)"), *SolarVoid::Cues::EngineSound(T.Id).ToString(), *T.Id.ToString())); }
				else if (!Engine->bLoop) { Errors.Add(FString::Printf(TEXT("visuals.json: sound '%s': an engine sound must loop"), *Engine->Id.ToString())); }
			}
			if (V.EchoDamageByStage.Num() != Data.Echoes.Stages.Num())
			{
				Errors.Add(TEXT("vehicles.json: damage_multipliers.echo_by_stage needs one multiplier per Echo stage"));
			}
			if (!Data.FindLootTable(TEXT("fuel_station")))
			{
				Errors.Add(TEXT("loot_tables.json: missing reference: no fuel_station table (the boxes at gas stations, M6.5)"));
			}
		}
		// M6.6: every item has a barter value; the pockets table exists.
		{
			const FSVSurvivorData& S = Data.Survivors;
			for (const FSVItemDef& Item : Data.Items.Items)
			{
				if (!S.Values.Contains(Item.Id)) { Errors.Add(FString::Printf(TEXT("survivors.json: values: missing item '%s' (every item needs a barter value; 0 = never traded)"), *Item.Id.ToString())); }
			}
			for (const TPair<FName, int32>& V : S.Values)
			{
				if (!Data.Items.Find(V.Key)) { Errors.Add(FString::Printf(TEXT("survivors.json: values: missing reference: no item '%s'"), *V.Key.ToString())); }
			}
			if (!Data.FindLootTable(S.PocketsTable)) { Errors.Add(FString::Printf(TEXT("survivors.json: pockets_table: missing reference: no loot table '%s'"), *S.PocketsTable.ToString())); }
			if (S.MaxStage < 1 || S.RecruitMaxStage < S.MaxStage || S.RecruitMaxStage > Data.Echoes.Stages.Num())
			{
				Errors.Add(TEXT("survivors.json: fight: max_stage must be at least 1 and recruit_max_stage between it and the last Echo stage"));
			}
		}
		// M6.3: a skill-reduced cost must never be paid back with more than was paid by salvage.
		if (Data.Progression.Skills.Effect(TEXT("building_cost")) > 1.0 - Data.Building.SalvageFraction + 1e-9)
		{
			Errors.Add(TEXT("progression.json: skills.effects.building_cost must be at most 1 - building.json salvage_fraction"));
		}
		// M6.3: weapons name their ammunition, and every weapon's tier has a durability multiplier.
		for (const FSVWeaponDef& W : Data.Weapons.Weapons)
		{
			if (W.IsRanged())
			{
				const FSVItemDef* Ammo = Data.Items.Find(W.Ammo);
				if (!Ammo || Ammo->Kind != ESVItemKind::Ammo)
				{
					Errors.Add(FString::Printf(TEXT("weapons.json: weapon '%s': missing reference: ammo '%s' is not an ammo item in items.json"), *W.Id.ToString(), *W.Ammo.ToString()));
				}
			}
		}
		for (const FSVItemDef& Item : Data.Items.Items)
		{
			if (Item.Kind == ESVItemKind::Weapon && !Data.Weapons.Find(Item.Weapon))
			{
				Errors.Add(FString::Printf(TEXT("items.json: item '%s': missing reference: no weapon '%s' in weapons.json"), *Item.Id.ToString(), *Item.Weapon.ToString()));
			}
			if (Item.Kind == ESVItemKind::Weapon && !Data.Items.TierDurability.Contains(Item.Tier))
			{
				Errors.Add(FString::Printf(TEXT("items.json: item '%s' tier '%s': missing reference: not in tier_durability"), *Item.Id.ToString(), *Item.Tier.ToString()));
			}
			if (Item.Kind == ESVItemKind::Weapon && Item.Stack != 1)
			{
				Errors.Add(FString::Printf(TEXT("items.json: item '%s': a weapon must stack 1 (it wears and holds its own rounds)"), *Item.Id.ToString()));
			}
			if (Item.Kind == ESVItemKind::Explosive && !Data.Weapons.FindExplosive(Item.Explosive))
			{
				Errors.Add(FString::Printf(TEXT("items.json: item '%s': missing reference: no explosive '%s' in weapons.json"), *Item.Id.ToString(), *Item.Explosive.ToString()));
			}
			if (!Data.SunDamage.Tiers.IsEmpty() && !Data.SunDamage.Tiers.Contains(Item.Tier))
			{
				Errors.Add(FString::Printf(TEXT("items.json: item '%s' tier '%s': missing reference: not in sun_damage.json tiers"), *Item.Id.ToString(), *Item.Tier.ToString()));
			}
		}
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
		if (Data.Alignment.EchoKillByStage.Num() != Data.Echoes.Stages.Num())
		{
			Errors.Add(FString::Printf(TEXT("alignment.json: echo_kill_by_stage has %d entries but echoes.json has %d stages"),
				Data.Alignment.EchoKillByStage.Num(), Data.Echoes.Stages.Num()));
		}
		for (const FSVZoneTypeDef& Type : Data.Zones.Types)
		{
			const FName Ground(*FString::Printf(TEXT("ground_%s"), *Type.Id.ToString()));
			if (!Data.FindVisual(Ground))
			{
				Errors.Add(FString::Printf(TEXT("zones.json: type '%s': missing reference: no visual '%s' in visuals.json"), *Type.Id.ToString(), *Ground.ToString()));
			}
			for (const FName& Material : Type.Gen.Materials)
			{
				const FName Visual(*FString::Printf(TEXT("building_%s"), *Material.ToString()));
				if (!Data.FindVisual(Visual))
				{
					Errors.Add(FString::Printf(TEXT("zones.json: type '%s' material '%s': missing reference: no visual '%s' in visuals.json"), *Type.Id.ToString(), *Material.ToString(), *Visual.ToString()));
				}
			}
		}
		bool bHasAnchor = false;
		for (const TPair<FZoneCoord, FName>& Pair : Data.Region.Types)
		{
			const FSVZoneTypeDef* Type = Data.Zones.FindType(Pair.Value);
			if (!Type)
			{
				Errors.Add(FString::Printf(TEXT("zone_profiles.json: zone %s type '%s': missing reference: not in zones.json"), *Pair.Key.ToString(), *Pair.Value.ToString()));
			}
			else if (Type->bDeadZone)
			{
				Errors.Add(FString::Printf(TEXT("zone_profiles.json: zone %s: '%s' is a dead zone; profiles must use a living type"), *Pair.Key.ToString(), *Pair.Value.ToString()));
			}
			bHasAnchor |= Type && Type->bPermanent;
		}
		if (!Data.Region.Types.IsEmpty() && !bHasAnchor)
		{
			Errors.Add(TEXT("zone_profiles.json: the region needs at least one Anchor (permanent) zone"));
		}
		// M7.4: every Region of the cluster is shown to its neighbours, so each must be valid too.
		for (const FSVClusterRegion& Cluster : Data.Cluster.Regions)
		{
			bool bClusterAnchor = false;
			for (const TPair<FZoneCoord, FName>& Pair : Cluster.Types)
			{
				const FSVZoneTypeDef* Type = Data.Zones.FindType(Pair.Value);
				if (!Type || Type->bDeadZone)
				{
					Errors.Add(FString::Printf(TEXT("regions.json: Region '%s' zone %s type '%s': %s"), *Cluster.Name.ToString(), *Pair.Key.ToString(), *Pair.Value.ToString(),
						Type ? TEXT("a dead zone; profiles must use a living type") : TEXT("missing reference: not in zones.json")));
				}
				bClusterAnchor |= Type && Type->bPermanent;
			}
			if (!Cluster.Types.IsEmpty() && !bClusterAnchor)
			{
				Errors.Add(FString::Printf(TEXT("regions.json: Region '%s' needs at least one Anchor (permanent) zone"), *Cluster.Name.ToString()));
			}
		}
		const FSVGenerationSettings& Gen = Data.Zones.Generation;
		if (Gen.CellSizeM > 0.0 && FMath::Frac(Data.Server.ZoneSizeMeters / Gen.CellSizeM) != 0.0)
		{
			Errors.Add(TEXT("zones.json: generation.cell_size_m must divide server.json zone_size_m exactly"));
		}
		for (const TCHAR* Needed : { TEXT("road"), TEXT("water"), TEXT("void"), TEXT("rubble_blocker"), TEXT("prop_vehicle"), TEXT("prop_crate"), TEXT("prop_tree"), TEXT("prop_remains"), TEXT("prop_field"), TEXT("prop_tank"), TEXT("prop_fence") })
		{
			if (!Data.FindVisual(FName(Needed)))
			{
				Errors.Add(FString::Printf(TEXT("visuals.json: missing reference: zones need visual '%s'"), Needed));
			}
		}
		for (const FName Visual : { Data.Echoes.People.PersonVisualId, Data.Echoes.People.AnimalVisualId, FName(TEXT("person_exposed")) })
		{
			if (!Visual.IsNone() && !Data.FindVisual(Visual))
			{
				Errors.Add(FString::Printf(TEXT("visuals.json: missing reference: people need visual '%s'"), *Visual.ToString()));
			}
		}
		if (Data.Echoes.Sim.CoarseCellM > 0.0 && Gen.CellSizeM > 0.0 && FMath::Frac(Data.Echoes.Sim.CoarseCellM / Gen.CellSizeM) != 0.0)
		{
			Errors.Add(TEXT("echoes.json: simulation.coarse_cell_m must be a whole multiple of zones.json generation.cell_size_m"));
		}
		// Items, weapons, loot and abilities (M3).
		const FSVItemDef* Catalyst = Data.Items.Find(Data.Items.CatalystItem);
		if (!Catalyst || Catalyst->Kind != ESVItemKind::Catalyst)
		{
			Errors.Add(FString::Printf(TEXT("items.json: catalyst_item '%s': missing reference: no item of kind catalyst"), *Data.Items.CatalystItem.ToString()));
		}
		const FSVItemDef* Life = Data.Items.Find(Data.Items.LifeItem);
		if (!Life || Life->Kind != ESVItemKind::Life)
		{
			Errors.Add(FString::Printf(TEXT("items.json: life_item '%s': missing reference: no item of kind life"), *Data.Items.LifeItem.ToString()));
		}
		for (const FSVItemDef& Item : Data.Items.Items)
		{
			if (Item.Kind == ESVItemKind::Weapon && !Data.Weapons.Find(Item.Weapon))
			{
				Errors.Add(FString::Printf(TEXT("items.json: item '%s' weapon '%s': missing reference: not in weapons.json"), *Item.Id.ToString(), *Item.Weapon.ToString()));
			}
		}
		for (const FSVWeaponDef& Weapon : Data.Weapons.Weapons)
		{
			if (!Data.Items.Items.ContainsByPredicate([&Weapon](const FSVItemDef& I) { return I.Kind == ESVItemKind::Weapon && I.Weapon == Weapon.Id; }))
			{
				Errors.Add(FString::Printf(TEXT("weapons.json: weapon '%s': missing reference: no item in items.json carries it"), *Weapon.Id.ToString()));
			}
			if (Weapon.Kind == ESVWeaponKind::Firearm)
			{
				const FSVItemDef* Ammo = Data.Items.Find(Weapon.Ammo);
				if (!Ammo || Ammo->Kind != ESVItemKind::Ammo)
				{
					Errors.Add(FString::Printf(TEXT("weapons.json: weapon '%s' ammo '%s': missing reference: no ammo item in items.json"), *Weapon.Id.ToString(), *Weapon.Ammo.ToString()));
				}
			}
		}
		for (const TPair<FName, FSVWorldObjectDef>& Pair : Data.Items.WorldObjects)
		{
			if (!Data.FindVisual(Pair.Value.VisualId))
			{
				Errors.Add(FString::Printf(TEXT("items.json: world_objects.%s visual_id '%s': missing reference: not in visuals.json"), *Pair.Key.ToString(), *Pair.Value.VisualId.ToString()));
			}
		}
		for (const TPair<FName, int32>& Respawn : Data.Player.RespawnItems)
		{
			if (!Data.Items.Find(Respawn.Key))
			{
				Errors.Add(FString::Printf(TEXT("player.json: inventory.respawn_items '%s': missing reference: not in items.json"), *Respawn.Key.ToString()));
			}
		}
		for (const FSVLootTable& Table : Data.LootTables)
		{
			for (const FSVLootEntry& Entry : Table.Entries)
			{
				const FSVItemDef* Item = Data.Items.Find(Entry.Item);
				if (!Item)
				{
					Errors.Add(FString::Printf(TEXT("loot_tables.json: table '%s' item '%s': missing reference: not in items.json"), *Table.Id.ToString(), *Entry.Item.ToString()));
				}
				else if (Item->Kind == ESVItemKind::Catalyst)
				{
					// Owner ruling (M3): only Echoes drop Catalyst.
					Errors.Add(FString::Printf(TEXT("loot_tables.json: table '%s' contains Catalyst '%s': only Echoes may drop Catalyst"), *Table.Id.ToString(), *Entry.Item.ToString()));
				}
				else if (Item->Kind == ESVItemKind::Life)
				{
					// GAME_SPEC 6.3: the only source of a life is an Apex killed outside its home zone.
					Errors.Add(FString::Printf(TEXT("loot_tables.json: table '%s' contains the spare life '%s': only an Apex may drop it"), *Table.Id.ToString(), *Entry.Item.ToString()));
				}
			}
		}
		for (const FSVZoneTypeDef& Type : Data.Zones.Types)
		{
			if (Type.Loot != FName(TEXT("none")) && !Data.FindLootTable(Type.Loot))
			{
				Errors.Add(FString::Printf(TEXT("zones.json: type '%s' loot '%s': missing reference: not in loot_tables.json"), *Type.Id.ToString(), *Type.Loot.ToString()));
			}
		}
		if (Data.Progression.AbilitySlotLevels.Num() > Data.Abilities.Abilities.Num())
		{
			Errors.Add(TEXT("progression.json: ability_slot_levels has more slots than abilities.json has abilities"));
		}
		for (const int32 SlotLevel : Data.Progression.AbilitySlotLevels)
		{
			const int32 MaxLevel = Data.Progression.LevelDivisor > 0 ? Data.Progression.AttributeCap * Data.Progression.Attributes.Num() / Data.Progression.LevelDivisor : 0;
			if (SlotLevel < 1 || SlotLevel > MaxLevel)
			{
				Errors.Add(FString::Printf(TEXT("progression.json: ability_slot_levels: level %d cannot be reached (max %d)"), SlotLevel, MaxLevel));
			}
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

TArray<FZoneCoord> FSVRegionData::Coords() const
{
	TArray<FZoneCoord> Result;
	for (int32 Y = OriginY; Y < OriginY + Height; ++Y)
	{
		for (int32 X = OriginX; X < OriginX + Width; ++X)
		{
			if (Types.Contains(FZoneCoord(X, Y)))
			{
				Result.Add(FZoneCoord(X, Y));
			}
		}
	}
	return Result;
}

const TArray<FString>& FSVGameData::RequiredFiles()
{
	static const TArray<FString> Files = {
		TEXT("server"), TEXT("zones"), TEXT("zone_profiles"), TEXT("echoes"), TEXT("biomass"), TEXT("progression"), TEXT("sun"), TEXT("player"), TEXT("visuals"),
		TEXT("weapons"), TEXT("items"), TEXT("abilities"), TEXT("loot_tables"), TEXT("alignment"), TEXT("building"), TEXT("sun_damage"), TEXT("recipes"), TEXT("vehicles"), TEXT("survivors")
	};
	return Files;
}

const TArray<FString>& FSVGameData::OptionalFiles()
{
	// M7.4: regions.json only where region servers run side by side.
	static const TArray<FString> Files = { TEXT("regions") };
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
	FName ProfilesName;
	if (const FJsonObj J = Root(TEXT("zone_profiles"))) { ParseRegion(J, Region, ProfilesName, OutErrors); }
	if (FileContents.Contains(TEXT("regions")))
	{
		// M7.4: optional; after zone_profiles (an entry without rows is that Region).
		if (const FJsonObj J = Root(TEXT("regions")))
		{
			// Border mode only when asked for by name (-SVRegion=): a server started without it stays a lone Region.
			FString RunAs;
			const bool bNamed = FParse::Value(FCommandLine::Get(), TEXT("SVRegion="), RunAs) && !RunAs.IsEmpty();
			ParseCluster(J, Region, ProfilesName, bNamed ? FName(*RunAs) : NAME_None, Cluster, OutErrors);
			ApplyCluster(Cluster, Region);
		}
	}
	if (const FJsonObj J = Root(TEXT("visuals"))) { ParseVisuals(J, Visuals, OutErrors); ParseLighting(J, Lighting, OutErrors); ParseAudio(J, *this, OutErrors); }
	if (const FJsonObj J = Root(TEXT("echoes"))) { ParseEchoes(J, Echoes, OutErrors); }
	if (const FJsonObj J = Root(TEXT("biomass"))) { ParseBiomass(J, Biomass, OutErrors); }
	if (const FJsonObj J = Root(TEXT("progression"))) { ParseProgression(J, Progression, OutErrors); ParseProgressionM3(J, Progression, OutErrors); }
	if (const FJsonObj J = Root(TEXT("sun"))) { ParseSun(J, Sun, OutErrors); }
	if (const FJsonObj J = Root(TEXT("player"))) { ParsePlayer(J, Player, OutErrors); }
	if (const FJsonObj J = Root(TEXT("loot_tables"))) { ParseLootTables(J, LootTables, OutErrors); }
	if (const FJsonObj J = Root(TEXT("weapons"))) { ParseWeapons(J, Weapons, OutErrors); }
	if (const FJsonObj J = Root(TEXT("items"))) { ParseItems(J, Items, OutErrors); }
	if (const FJsonObj J = Root(TEXT("abilities"))) { ParseAbilities(J, Abilities, OutErrors); }
	if (const FJsonObj J = Root(TEXT("alignment"))) { ParseAlignment(J, Alignment, OutErrors); }
	if (const FJsonObj J = Root(TEXT("building"))) { ParseBuilding(J, Building, OutErrors); }
	if (const FJsonObj J = Root(TEXT("sun_damage"))) { ParseSunDamage(J, SunDamage, OutErrors); }
	if (const FJsonObj J = Root(TEXT("recipes"))) { ParseRecipes(J, Recipes, OutErrors); }
	if (const FJsonObj J = Root(TEXT("vehicles"))) { ParseVehicles(J, Vehicles, OutErrors); }
	if (const FJsonObj J = Root(TEXT("survivors"))) { ParseSurvivors(J, Survivors, OutErrors); }

	CrossValidate(*this, OutErrors);
	return OutErrors.Num() == ErrorsBefore;
}

FBox FSVPieceDef::LocalBoundsM() const
{
	FBox Box(ForceInit);
	for (const FSVPieceShape& S : Shapes)
	{
		const FTransform T(FRotator(S.PitchDeg, 0.0, 0.0), S.OffsetM);
		Box += FBox(-S.SizeM * 0.5, S.SizeM * 0.5).TransformBy(T);
	}
	return Box;
}

const FSVLootTable* FSVGameData::FindLootTable(FName Id) const
{
	return LootTables.FindByPredicate([Id](const FSVLootTable& T) { return T.Id == Id; });
}

const FSVWorldObjectDef& FSVItemData::WorldObject(FName Id) const
{
	static const FSVWorldObjectDef Fallback{ FVector(50.0), NAME_None };
	const FSVWorldObjectDef* Found = WorldObjects.Find(Id);
	return Found ? *Found : Fallback;
}

int32 FSVGameData::MaxUses(FName Item) const
{
	const FSVItemDef* Def = Items.Find(Item);
	if (!Def || Def->Kind != ESVItemKind::Weapon)
	{
		return 0;
	}
	const FSVWeaponDef* Weapon = Weapons.Find(Def->Weapon);
	const double* Tier = Items.TierDurability.Find(Def->Tier);
	return Weapon ? FMath::Max(1, FMath::RoundToInt32(Weapon->Durability * (Tier ? *Tier : 1.0))) : 0;
}

int32 FSVGameData::MaxUses(const FSVItemStack& Stack) const
{
	const int32 Base = MaxUses(Stack.Item);
	if (Base <= 0)
	{
		return 0;
	}
	// M6.4: each repair takes repair_max_loss of the base away for good; durability upgrades add their step each.
	double Fraction = 1.0 - Recipes.RepairMaxLoss * Stack.Repairs;
	for (const FSVItemDef& Up : Items.Items)
	{
		if (Up.Kind == ESVItemKind::Upgrade && Up.UpgradeEffect == ESVUpgradeEffect::Durability)
		{
			Fraction += Up.UpgradeStep * Stack.Reinforced;
			break;
		}
	}
	return FMath::Max(0, FMath::RoundToInt32(Base * Fraction));
}

double FSVGameData::DamageMultiplier(const FSVItemStack& Stack) const
{
	if (Stack.Honed <= 0)
	{
		return 1.0;
	}
	for (const FSVItemDef& Up : Items.Items)
	{
		if (Up.Kind == ESVItemKind::Upgrade && Up.UpgradeEffect == ESVUpgradeEffect::Damage)
		{
			return 1.0 + Up.UpgradeStep * Stack.Honed;
		}
	}
	return 1.0;
}

bool FSVGameData::IsBroken(const FSVItemStack& Stack) const
{
	if (MaxUses(Stack.Item) <= 0)
	{
		return false;
	}
	return Stack.Wear >= MaxUses(Stack);
}

FName FSVEchoData::RareDropFor(int32 Stage, double Roll, double Pick) const
{
	if (!RareDropChance.IsValidIndex(Stage - 1) || RareDrops.IsEmpty() || Roll >= RareDropChance[Stage - 1])
	{
		return NAME_None;
	}
	double Total = 0.0;
	for (const FSVWeightedItem& W : RareDrops)
	{
		Total += W.Weight;
	}
	double At = Pick * Total;
	for (const FSVWeightedItem& W : RareDrops)
	{
		if (At < W.Weight)
		{
			return W.Item;
		}
		At -= W.Weight;
	}
	return RareDrops.Last().Item;
}

const FSVVisualDef* FSVGameData::FindVisual(FName Id) const
{
	return Visuals.FindByPredicate([Id](const FSVVisualDef& Def) { return Def.Id == Id; });
}

const FSVSoundDef* FSVGameData::FindSound(FName Id) const
{
	return Id.IsNone() ? nullptr : Sounds.FindByPredicate([Id](const FSVSoundDef& Def) { return Def.Id == Id; });
}

const FSVEffectDef* FSVGameData::FindEffect(FName Id) const
{
	return Id.IsNone() ? nullptr : Effects.FindByPredicate([Id](const FSVEffectDef& Def) { return Def.Id == Id; });
}

const FSVCueDef* FSVGameData::FindCue(FName Id) const
{
	return Id.IsNone() ? nullptr : Cues.FindByPredicate([Id](const FSVCueDef& Def) { return Def.Id == Id; });
}

namespace SolarVoid::Cues
{
	const FName FireMelee(TEXT("fire_melee"));
	const FName FireBow(TEXT("fire_bow"));
	const FName FireGun(TEXT("fire_gun"));
	const FName HitEcho(TEXT("hit_echo"));
	const FName HitBody(TEXT("hit_body"));
	const FName HitStructure(TEXT("hit_structure"));
	const FName Explosion(TEXT("explosion"));
	const FName ZoneCollapse(TEXT("zone_collapse"));
	const FName BuildingBreak(TEXT("building_break"));
	const FName PvpOn(TEXT("pvp_on"));

	FName Echo(int32 Stage, const TCHAR* What)
	{
		return FName(*FString::Printf(TEXT("echo_%d_%s"), Stage, What));
	}

	FName EngineSound(FName VehicleType)
	{
		return FName(*(TEXT("engine_") + VehicleType.ToString()));
	}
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
