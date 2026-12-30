#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"

/**
 * Balance data loaded at runtime from the JSON files in <Project>/Data (GAME_SPEC 12).
 * Numbers live in those files, never in code. The server reads its own copy from disk,
 * so settings change without a client update. Override the folder with -SVDataDir=<path>.
 */

struct SOLARVOIDCORE_API FSVServerSettings
{
	uint64 WorldSeed = 0;
	double TimeScale = 0.0;
	double ZoneSizeMeters = 0.0;
	double VoidMinutes = 0.0;
	double FadeMinutes = 0.0;
	double FadeMinRealSeconds = 0.0;
	TMap<FName, double> ZoneLifetimeHours;
	double DayCycleMinutes = 0.0;
	double DayMinutes = 0.0;
	double LogoutBodySeconds = 0.0;
	double PvpFlagSeconds = 0.0;
	double PlotExpiryDays = 0.0;
	int32 MaxPlayers = 0;
	int32 Port = 0;
};

/** Inclusive integer range from data, e.g. "buildings": [4, 9]. */
struct SOLARVOIDCORE_API FSVIntRange
{
	int32 Min = 0;
	int32 Max = 0;
};

/** Per-type generation values (zones.json types[].generation). */
struct SOLARVOIDCORE_API FSVZoneGenParams
{
	double TerrainBroadM = 0.0;
	double TerrainDetailM = 0.0;
	double WaterChance = 0.0;
	FSVIntRange Buildings;
	FSVIntRange Floors;
	FSVIntRange FootprintCells;
	double CutBuildingChance = 0.0;
	TArray<FName> Materials;
	FSVIntRange Streets;
	FSVIntRange LootContainers;
	FSVIntRange Props;
	FSVIntRange Trees;
	double AnimalShare = 0.0;
};

struct SOLARVOIDCORE_API FSVZoneTypeDef
{
	FName Id;
	FName Loot;
	int32 PopulationAt1000m = 0;
	bool bPrototype = false;
	bool bPermanent = false;
	bool bDeadZone = false;
	double StabilityDrainMultiplier = 1.0;
	bool bEchoesCanEnter = true;
	/** Dead zones use the minimal generator and have no generation block. */
	bool bHasGeneration = false;
	FSVZoneGenParams Gen;
};

/** Global generation values (zones.json generation). */
struct SOLARVOIDCORE_API FSVGenerationSettings
{
	double CellSizeM = 0.0;
	double SupportCellM = 0.0;
	double FloorHeightM = 0.0;
	double RegionBaseHeightM = 0.0;
	double BorderBaseVariationM = 0.0;
	double BorderCliffMaxM = 0.0;
	double BorderBandM = 0.0;
	double CrossingHeightToleranceM = 0.0;
	double CrossingWidthM = 0.0;
	int32 CrossingsMin = 0;
	int32 CrossingsMax = 0;
	double CrossingDepthM = 0.0;
	double CrossingRampM = 0.0;
	double CrossingKeepoutM = 0.0;
	double CornerMarginM = 0.0;
	double NoiseBroadWavelengthM = 0.0;
	double NoiseDetailWavelengthM = 0.0;
	double DeadZoneNoiseM = 0.0;
	double WaterDepthFraction = 0.0;
	double WaterCrossingClearanceM = 0.0;
	double RoadWidthM = 0.0;
	double RoadBendM = 0.0;
	double HubJitterFraction = 0.0;
	double BuildingGapM = 0.0;
	double BuildingEdgeMarginM = 0.0;
	int32 PlacementTries = 0;
	double TreeRadiusM = 0.0;
	FSVIntRange TreeHeightM;
	double TreeSpacingM = 0.0;
	FVector VehicleSizeM = FVector::ZeroVector;
	double CrateSizeM = 0.0;
	FSVIntRange DeadZoneShapeSizeM;
	double RubbleChunkMin = 0.0;
	double RubbleChunkMax = 0.0;
	double RubbleTiltDeg = 0.0;
	double GravityMps2 = 0.0;
	double MaxWalkSlopeDeg = 0.0;
	double MaxBuildingSlopeM = 0.0;
	double LootReachableFraction = 0.0;
	int32 FoundationBreakCells = 0;
	int32 MaxCantileverCells = 0;
	int32 RubbleChunksPerCell = 0;
	double RubbleScatterM = 0.0;
	double CollapseStaggerS = 0.0;
	/** Game-thread time per frame that building and clearing zones may use, shared by all zones (GAME_SPEC 11.5 hitch budget). */
	double SwapFrameBudgetMs = 0.0;
	/** Shapes added per build step; one step must fit in the frame budget. */
	int32 SwapStepInstances = 0;
	double CollapseViewDistanceM = 0.0;
	double CollapseNoiseRadiusM = 0.0;
	int32 MaxAttempts = 0;
	double TimeBudgetS = 0.0;
	double MemoryBudgetMB = 0.0;
	int32 DeadZoneShapes = 0;
};

struct SOLARVOIDCORE_API FSVZoneData
{
	/** Fractions of zone lifetime where each state begins (GAME_SPEC 3.3). */
	double SettledAt = 0.0;
	double OverrunAt = 0.0;
	double CriticalAt = 0.0;
	FSVGenerationSettings Generation;
	TArray<FSVZoneTypeDef> Types;

	const FSVZoneTypeDef* FindType(FName Id) const;
};

/** One Region of zones with permanent profiles (zone_profiles.json). */
struct SOLARVOIDCORE_API FSVRegionData
{
	FName Name;
	/** Map the zone world runs in, e.g. /Game/Maps/L_World. */
	FString MapPath;
	int32 OriginX = 0;
	int32 OriginY = 0;
	int32 Width = 0;
	int32 Height = 0;
	/** Zone type per coordinate (X, Y). */
	TMap<FZoneCoord, FName> Types;

	bool Contains(const FZoneCoord& Coord) const { return Types.Contains(Coord); }
	FName TypeAt(const FZoneCoord& Coord) const { const FName* T = Types.Find(Coord); return T ? *T : NAME_None; }
	/** All coordinates, row by row from (OriginX, OriginY). */
	TArray<FZoneCoord> Coords() const;
};

struct SOLARVOIDCORE_API FSVEchoStageDef
{
	int32 Stage = 0;
	FString Name;
	double Biomass = 0.0;
	double HP = 0.0;
	double Armour = 0.0;
	double Damage = 0.0;
	double SpeedMps = 0.0;
	int32 Catalyst = 0;
	FName VisualId;
	double CapsuleRadiusCm = 0.0;
	double CapsuleHalfHeightCm = 0.0;
};

/** People and animals before they turn (GAME_SPEC 3.5, 5.6). */
struct SOLARVOIDCORE_API FSVPeopleData
{
	double ResistShare = 0.0;
	double UneasyAt = 0.0;
	double NearTurningAt = 0.0;
	double PersonSpeedMps = 0.0;
	double PersonFleeSpeedMps = 0.0;
	double AnimalSpeedMps = 0.0;
	double AnimalFleeSpeedMps = 0.0;
	double WanderRadiusM = 0.0;
	double FleeRangeM = 0.0;
	double AvoidPeopleM = 0.0;
	FName PersonVisualId;
	FName AnimalVisualId;
	double PersonCapsuleRadiusCm = 0.0;
	double PersonCapsuleHalfHeightCm = 0.0;
	double AnimalCapsuleRadiusCm = 0.0;
	double AnimalCapsuleHalfHeightCm = 0.0;
};

/** How Echoes and people are simulated (GAME_SPEC 5.4, 5.5). Durations named *Scaled are divided by the time scale. */
struct SOLARVOIDCORE_API FSVEchoSimData
{
	// Hunger (owner ruling: drains like Stability; starving makes Echoes aggressive, never kills them).
	double HungerMax = 0.0;
	double HungerMinutesToEmptyScaled = 0.0;
	double HungerStartFraction = 0.0;
	double HungerPerBiomass = 0.0;
	double HuntBelowFraction = 0.0;
	double StarvingSenseMultiplier = 1.0;
	// Senses.
	double SightRangeM = 0.0;
	double SightConeDeg = 0.0;
	double HearingMultiplier = 1.0;
	double SmellRangeM = 0.0;
	double FoodSearchRadiusM = 0.0;
	// Combat and feeding.
	double AttackRangeM = 0.0;
	double AttackIntervalS = 0.0;
	double FeedSecondsScaled = 0.0;
	double EncounterRadiusM = 0.0;
	// Packs: smaller Echoes keep away from larger ones but trail them.
	double KeepAwayM = 0.0;
	double FollowDistanceM = 0.0;
	double FollowChance = 0.0;
	// Movement.
	double WanderRadiusM = 0.0;
	double MaxWaterDepthM = 0.0;
	double FadeLeaveChance = 0.0;
	double MaxStepM = 0.0;
	// Simulation levels and travel logic.
	double FullRangeM = 0.0;
	double ReducedRangeM = 0.0;
	int32 MaxFull = 0;
	/** Records that may become actors in one frame (spawning many characters at once is a hitch); nearest first. */
	int32 MaxPromotionsPerFrame = 0;
	double FullThinkS = 0.0;
	double ReducedTickS = 0.0;
	double TravelIntervalS = 0.0;
	double TravelSpeedFactor = 0.0;
	int32 TravelUpdatesPerFrame = 0;
	double NoiseMemoryS = 0.0;
	double CoarseCellM = 0.0;
	int32 PathMaxNodes = 0;
	double SpeedTolerance = 0.0;
	// Noise.
	TMap<FName, double> NoiseRadiiM;
	double NoiseReportIntervalS = 0.0;
};

struct SOLARVOIDCORE_API FSVEchoData
{
	double WeakPointMultiplier = 1.0;
	/** Ordered by stage, ascending Biomass. */
	TArray<FSVEchoStageDef> Stages;
	TMap<FName, int32> HomeStageLimits;
	int32 MaxWardensPerZone = 0;
	int32 MaxApexPerZone = 0;
	/** Stages above this do not exist yet (M2 builds stages 1-3); Biomass still accumulates. */
	int32 MaxStageEnabled = 0;
	FSVEchoSimData Sim;
	FSVPeopleData People;

	const FSVEchoStageDef& StageDef(int32 Stage) const { return Stages[FMath::Clamp(Stage, 1, Stages.Num()) - 1]; }
};

struct SOLARVOIDCORE_API FSVBiomassData
{
	TMap<FName, double> Sources;
	double EchoFraction = 0.0;
	double EchoMinimum = 0.0;
};

struct SOLARVOIDCORE_API FSVProgressionData
{
	int32 LivesStartRemaining = 0;
	int32 LivesMaxRemaining = 0;
	TArray<FName> Attributes;
	int32 AttributeStart = 0;
	int32 AttributeCap = 0;
	int32 LevelDivisor = 0;
	double CostCoefficient = 0.0;
	double CostExponent = 0.0;
	TArray<double> KillProgressByStage;
	/** Stage -> attribute value at or above which kills of that stage give no progress. */
	TMap<int32, int32> StageAttributeCutoff;
	double RunningHitSprintDistanceMeters = 0.0;
	double RunningHitWindowSeconds = 0.0;
	/** Kill method -> attribute -> share of progress (shares sum to 1). */
	TMap<FName, TMap<FName, double>> MethodSplits;
};

struct SOLARVOIDCORE_API FSVSunData
{
	double ExposureMax = 0.0;
	double BaseMinutesToTurn = 0.0;
	TMap<FName, double> ExposureRates;
	double PersonRateVariance = 0.0;
	double NightBiomassMultiplier = 0.0;
	/** Owner ruling (M2): false, buildings give no protection from the sun. */
	bool bBuildingsShelter = false;
};

struct SOLARVOIDCORE_API FSVPlayerData
{
	double CapsuleRadiusCm = 0.0;
	double CapsuleHalfHeightCm = 0.0;
	double EyeHeightCm = 0.0;
	double WalkSpeedMps = 0.0;
	double SprintSpeedMps = 0.0;
	FName VisualId;
};

struct SOLARVOIDCORE_API FSVVisualDef
{
	FName Id;
	FString Mesh;
	FString Material;
	FLinearColor Color = FLinearColor::White;
	bool bFitToCollision = false;
	bool bShowLabel = false;
};

/** visuals.json lighting: day/night sun and Fade colour drain. */
struct SOLARVOIDCORE_API FSVLightingData
{
	double SunLux = 0.0;
	double MoonLux = 0.0;
	double SunPeakElevationDeg = 0.0;
	double NightDepthDeg = 0.0;
	double MoonElevationDeg = 0.0;
	double FadeMinSaturation = 0.0;
	double FadeNeighbourDrain = 0.0;
	double VoidHeightM = 0.0;
	double ZoneLabelHeightM = 0.0;
};

struct SOLARVOIDCORE_API FSVLootEntry
{
	FName Item;
	double Weight = 0.0;
};

struct SOLARVOIDCORE_API FSVLootTable
{
	FName Id;
	TArray<FSVLootEntry> Entries;
};

/** All balance data. Load with LoadFromDirectory / LoadFromStrings; the result is only usable if they return true. */
class SOLARVOIDCORE_API FSVGameData
{
public:
	FSVServerSettings Server;
	FSVZoneData Zones;
	FSVEchoData Echoes;
	FSVBiomassData Biomass;
	FSVProgressionData Progression;
	FSVSunData Sun;
	FSVPlayerData Player;
	FSVRegionData Region;
	TArray<FSVVisualDef> Visuals;
	FSVLightingData Lighting;
	/** Optional file; empty until loot_tables.json exists. */
	TArray<FSVLootTable> LootTables;

	/** Files that must exist (without the .json extension). */
	static const TArray<FString>& RequiredFiles();
	/** Files that are validated when present. */
	static const TArray<FString>& OptionalFiles();

	/** Default data folder: -SVDataDir=<path> if given, else <ProjectDir>/Data. */
	static FString DefaultDataDirectory();

	/** Reads every known file in Directory and validates them. Errors name the file and field. */
	bool LoadFromDirectory(const FString& Directory, TArray<FString>& OutErrors);

	/** Parses and validates file contents keyed by file name without extension (e.g. "server"). */
	bool LoadFromStrings(const TMap<FString, FString>& FileContents, TArray<FString>& OutErrors);

	const FSVVisualDef* FindVisual(FName Id) const;
	const FSVEchoStageDef* FindEchoStage(int32 Stage) const;

	/**
	 * Process-wide data, loaded once from DefaultDataDirectory() on first use.
	 * Check IsGlobalValid() before trusting it; errors are logged and kept in GlobalErrors().
	 */
	static const FSVGameData& Get();
	static bool IsGlobalValid();
	static const TArray<FString>& GlobalErrors();
	/** Reloads the process-wide data from disk (development only). */
	static bool ReloadGlobal();
};

DECLARE_LOG_CATEGORY_EXTERN(LogSolarVoidData, Log, All);
