#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.h"

struct FSVItemStack;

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
	/** Real seconds: PvP stays on after the flag ends until neither has damaged the other for this long (GAME_SPEC 10.1). */
	double PvpGraceSeconds = 0.0;
	/** Who shot first between two players is remembered this long after their last hit (scaled; alignment). */
	double PvpFirstShotMemorySeconds = 0.0;
	int32 GroupMaxPlayers = 0;
	double GroupInviteSeconds = 0.0;
	double MarkerSeconds = 0.0;
	double SaveIntervalSeconds = 0.0;
	double PlotExpiryDays = 0.0;
	int32 MaxPlayers = 0;
	int32 Port = 0;
	/** M7.3 world service (server.json world_service). */
	int32 WorldServicePort = 7790;
	double WorldLockSeconds = 60.0;
	double WorldRenewSeconds = 15.0;
	double WorldRetrySeconds = 2.0;
	double WorldRequestTimeoutSeconds = 5.0;
	double WorldStartupWaitSeconds = 60.0;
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
	/** M6.2 type character (GAME_SPEC 3.2 notes), from the optional "features" block. Share of props that are vehicles. */
	double VehicleShare = 0.4;
	/** Rural farms: flat crop fields players walk over. */
	FSVIntRange Fields;
	/** Industrial fuel: storage tanks. */
	FSVIntRange Tanks;
	/** Military: a fence round the base, open at roads and gates. */
	bool bPerimeterFence = false;
	/** M6.5: gas stations beside a road (pumps and their loot boxes). */
	FSVIntRange FuelStations;
	/** M6.7: countryside round the settlement in zones larger than the settlement square (per km2 of countryside). */
	double FarmhousesPerKm2 = 0.0;
	double OutskirtTreesPerKm2 = 0.0;
	double OutskirtFieldsPerKm2 = 0.0;
	double OutskirtLootPerKm2 = 0.0;
	double OutskirtPropsPerKm2 = 0.0;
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
	/** M6.2 features: field side lengths; tank diameter and height; the perimeter fence. */
	FSVIntRange FieldSizeM;
	double TankDiameterM = 0.0;
	double TankHeightM = 0.0;
	double FenceHeightM = 0.0;
	double FenceThicknessM = 0.0;
	double FenceInsetM = 0.0;
	double FenceGateM = 0.0;
	double FenceGateEveryM = 0.0;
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

	/** M6.7 large zones: the per-type counts are for zones of this size. */
	double ReferenceZoneM = 256.0;
	/** Side of the central square the settlement fills; a zone larger than this gets countryside round it. */
	double SettlementMaxM = 480.0;
	/** Share of a large zone's people placed inside the settlement square. */
	double SettlementPopulationShare = 0.7;
	/** Ground is built in square tiles of this many cells, one tile per build step. */
	int32 GroundTileCells = 64;

	/** M6.7 streaming: zones within this distance of a player have their shapes and collision built. */
	double StreamRadiusM = 600.0;
	/** A built zone is dropped once every player is farther than radius + this, for drop_delay_s. */
	double StreamDropExtraM = 200.0;
	double StreamDropDelayS = 10.0;
	/** How long a requested area (a spawn point, a body left behind) stays built. */
	double StreamRequestS = 30.0;
	/**
	 * Colliding shapes of one look are split into components of at most this many, so removing one (a step) does not make
	 * the physics scene tear down thousands of bodies in its next tick (M6.7: 2,080 cost the server 45 ms).
	 */
	int32 MaxBodiesPerComponent = 400;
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

/** M7.4: one Region of a cluster of region servers (regions.json). */
struct SOLARVOIDCORE_API FSVClusterRegion
{
	FName Name;
	int32 OriginX = 0;
	int32 OriginY = 0;
	int32 Width = 0;
	int32 Height = 0;
	TMap<FZoneCoord, FName> Types;
	/** Where its players connect ("host:port"), for the border handoff. */
	FString GameAddress;
	/** Its server-to-server border link (HTTP on localhost). */
	int32 LinkPort = 0;

	bool Contains(const FZoneCoord& Coord) const { return Types.Contains(Coord); }
};

/** M7.4: region servers side by side with shared border zones (docs/DECISIONS.md M7.4). Off without regions.json. */
struct SOLARVOIDCORE_API FSVClusterData
{
	TArray<FSVClusterRegion> Regions;
	/** This server's Region in Regions (chosen by -SVRegion=), or INDEX_NONE: a lone Region, no borders. */
	int32 Self = INDEX_NONE;
	/** Border snapshots sent to each neighbour per second. */
	double SnapshotHz = 10.0;
	/** How many zones deep a border is shown to the other side (1: the zones touching the line). */
	int32 DepthZones = 1;
	/** A player this far inside a zone another Region owns is handed over to it. */
	double HandoffMarginM = 2.0;
	/** A request between region servers that gets no answer in this time is dropped (it is retried by the next snapshot). */
	double LinkTimeoutSeconds = 2.0;
	/** Ghosts vanish when their Region has sent no snapshot for this long. */
	double GhostTimeoutSeconds = 3.0;

	bool IsEnabled() const { return Regions.IsValidIndex(Self); }
	const FSVClusterRegion* SelfRegion() const { return IsEnabled() ? &Regions[Self] : nullptr; }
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
	/** M6: structures take this stage's damage times this (Brutes and up break walls, an Apex razes buildings). */
	double StructureMultiplier = 1.0;
	/** M6 (Brute and up): goes straight at a goal in sight through walls instead of a long way round. */
	bool bBreaksWalls = false;
	/** M6 (Warden and up): lower stages near it take up its hunt. */
	bool bCommands = false;
	/** M6 (Apex): with nothing else to do, goes for the nearest building in sight and breaks it. */
	bool bRazes = false;
	/** M6: chance that killing it outside its home zone drops a spare life (GAME_SPEC 6.3: 1% from an Apex). */
	double LifeDropChance = 0.0;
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
	/** Citizens can be killed from M4 (alignment). Animals still cannot be hurt. */
	double PersonHealth = 0.0;
	/** A hurt person runs from the attacker this many seconds (real). */
	double PersonFleeWhenHurtS = 0.0;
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
	/** M6.7: actors removed per level pass (a teleport leaves dozens behind at once). */
	int32 MaxDemotionsPerFrame = 0;
	double FullThinkS = 0.0;
	double ReducedTickS = 0.0;
	double TravelIntervalS = 0.0;
	double TravelSpeedFactor = 0.0;
	int32 TravelUpdatesPerFrame = 0;
	/** M6.7: and no more than this much game-thread time a frame on them (a 1,000 m Region holds thousands of records). */
	double TravelBudgetMs = 0.0;
	/** M6.7: people, animals and Echoes with an actor at once (Full and Reduced), nearest first. */
	int32 MaxActors = 0;
	/** M7: update rates of life actors sent to clients, at full and reduced level, and the floor while unchanged. */
	double SendHzFull = 10.0;
	double SendHzReduced = 3.0;
	double SendHzMin = 1.0;
	double NoiseMemoryS = 0.0;
	double CoarseCellM = 0.0;
	int32 PathMaxNodes = 0;
	double SpeedTolerance = 0.0;
	// Noise.
	TMap<FName, double> NoiseRadiiM;
	double NoiseReportIntervalS = 0.0;
};

/** An item picked by weight (M6.4 rare Echo drops). */
struct SOLARVOIDCORE_API FSVWeightedItem
{
	FName Item;
	double Weight = 0.0;
};

struct SOLARVOIDCORE_API FSVEchoData
{
	/** M6.4 (owner ruling): the chance a kill of each stage (index stage - 1) drops one rare item, picked by weight. */
	TArray<double> RareDropChance;
	TArray<FSVWeightedItem> RareDrops;
	/** The rare item a kill of this stage drops for a roll in [0, 1) and a pick in [0, 1), or NAME_None. */
	FName RareDropFor(int32 Stage, double Roll, double Pick) const;
	double WeakPointMultiplier = 1.0;
	/** The top fraction of an Echo's capsule that counts as its weak point (placeholder art has no head). */
	double WeakPointTopFraction = 0.0;
	/** Ordered by stage, ascending Biomass. */
	TArray<FSVEchoStageDef> Stages;
	TMap<FName, int32> HomeStageLimits;
	int32 MaxWardensPerZone = 0;
	int32 MaxApexPerZone = 0;
	/** M6 stage behaviour: how far a commanding Echo's hunt reaches lower stages; how much longer than the straight line
	 *  a route may be before a wall-breaker goes straight; how far an Apex looks for a building to raze. */
	double CommandRadiusM = 0.0;
	double DetourFactor = 0.0;
	double RazeSearchM = 0.0;
	/** Stages above this do not exist yet (M2 builds stages 1-3); Biomass still accumulates. */
	int32 MaxStageEnabled = 0;
	FSVEchoSimData Sim;
	FSVPeopleData People;

	const FSVEchoStageDef& StageDef(int32 Stage) const { return Stages[FMath::Clamp(Stage, 1, Stages.Num()) - 1]; }
	/** GAME_SPEC 5.3: how many home-bound Echoes of this stage a zone may have of its own (Warden = stage 5, Apex = stage 6); -1 = no limit. */
	int32 HomeLimitForStage(int32 Stage) const { return Stage == 5 ? MaxWardensPerZone : Stage == 6 ? MaxApexPerZone : -1; }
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

	/** What each attribute point above AttributeStart does (GAME_SPEC 7.2). */
	struct FEffects
	{
		double StrengthMeleeDamage = 0.0;
		double StrengthCarryKg = 0.0;
		double EnduranceHealth = 0.0;
		double EnduranceStamina = 0.0;
		double AgilityMoveSpeed = 0.0;
		double AgilityNoise = 0.0;
		double PerceptionDetection = 0.0;
		double PerceptionAim = 0.0;
		double ResolveStabilityDrain = 0.0;
		double ResolveAbilityPower = 0.0;
	} Effects;

	/** Levels that unlock an ability slot, ascending (GAME_SPEC 7.3). */
	TArray<int32> AbilitySlotLevels;
	int32 AbilityChoices = 0;
	/** Catalyst to reach rank 2, 3, 4, 5. */
	TArray<int32> AbilityRankCosts;
	/** Multiplier at rank 1..5. */
	TArray<double> AbilityRankMultipliers;
	double AbilityLevelBonus = 0.0;
	double MaxDamageReduction = 0.0;

	/** Skills (GAME_SPEC 7.4, M6.3): progression.json "skills". */
	struct FSkills
	{
		TArray<FName> Ids;
		double Max = 100.0;
		double LevelBonus = 0.0;
		double RepeatWindowS = 0.0;
		double RepeatFactor = 1.0;
		double RepeatFloor = 0.0;
		TMap<FName, double> Gains;
		TMap<FName, double> Effects;

		int32 Index(FName Id) const { return Ids.IndexOfByKey(Id); }
		double Gain(FName Action) const { return Gains.FindRef(Action); }
		double Effect(FName Name) const { return Effects.FindRef(Name); }
	} Skills;

	int32 MaxAbilityRank() const { return AbilityRankMultipliers.Num(); }
	/** Index of an attribute in Attributes, or INDEX_NONE. */
	int32 AttributeIndex(FName Name) const { return Attributes.IndexOfByKey(Name); }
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
	double CrouchSpeedMps = 0.0;
	FName VisualId;

	/** Survival stats (GAME_SPEC 6.1, 6.2). *Scaled durations are divided by the time scale. */
	struct FSurvival
	{
		double HealthBase = 0.0;
		double StaminaBase = 0.0;
		double StabilityMax = 0.0;
		double HungerMax = 0.0;
		double ThirstMax = 0.0;
		double HealthRegenPerS = 0.0;
		double HealthRegenCap = 0.0;
		double StabilityMinutesToEmptyScaled = 0.0;
		double UpkeepPerLevel = 0.0;
		double CatalystRestoresStability = 0.0;
		double TremorBelow = 0.0;
		double HalfHealthBelow = 0.0;
		double ZeroStabilityHealthLossPerS = 0.0;
		/** 0 = no loss. */
		double HungerMinutesToEmptyScaled = 0.0;
		double ThirstMinutesToEmptyScaled = 0.0;
		double LowFoodBelow = 0.0;
		double LowFoodStaminaRegenMultiplier = 1.0;
		double StaminaRegenPerS = 0.0;
		double StaminaRegenDelayS = 0.0;
		double SprintStaminaPerS = 0.0;
		double MinStaminaToSprint = 0.0;
	} Survival;

	double TremorAimSpreadDeg = 0.0;
	double TremorCameraShakeDeg = 0.0;

	double BaseCarryKg = 0.0;
	int32 Slots = 0;
	double InteractReachM = 0.0;
	/** What a player respawns with (GAME_SPEC 6.4: basic clothing only). */
	TArray<TPair<FName, int32>> RespawnItems;

	double RequestRatePerS = 0.0;
	double RequestBurst = 0.0;
	double AimOriginToleranceCm = 0.0;
	/** Clients: how often a still remote body is checked against the server's place, and how far off it may sit. */
	double ProxyCheckS = 0.5;
	double ProxyDriftCm = 50.0;
	/** M7 (player.json net): how often a player's body is sent to others, and the floor while it is still. */
	double SendHz = 30.0;
	double MinSendHz = 5.0;
	/** Inviting the player in front: how far they may stand (M4). */
	double InviteReachM = 0.0;
	/** How far away a marker may be placed (M4). */
	double MarkerRangeM = 0.0;
};

enum class ESVWeaponKind : uint8
{
	Melee,
	Firearm,
	/** M6.3: no magazine; each draw takes one round (arrow) from the inventory. */
	Bow,
};

/** One weapon (GAME_SPEC 8, weapons.json). */
struct SOLARVOIDCORE_API FSVWeaponDef
{
	FName Id;
	ESVWeaponKind Kind = ESVWeaponKind::Melee;
	double Damage = 0.0;
	double RatePerS = 0.0;
	double NoiseM = 0.0;
	double RangeM = 0.0;
	double Stamina = 0.0;
	double BehindMultiplier = 1.0;
	double StaggerS = 0.0;
	int32 Magazine = 0;
	double ReloadS = 0.0;
	FName Ammo;
	double SpreadDeg = 0.0;
	/** Shots per trigger pull, each of Damage (shotgun); 1 for everything else. */
	int32 Pellets = 1;
	/** Uses before it breaks at tier common (M6.3), times items.json tier_durability. */
	int32 Durability = 0;
	/** Number key that equips it (1-3); pressing it again moves to the next weapon carried on the same key. */
	int32 Key = 0;

	bool IsRanged() const { return Kind != ESVWeaponKind::Melee; }
};

/** A placed explosive (GAME_SPEC 8, weapons.json explosives). Damage falls off to half at the edge of the radius. */
struct SOLARVOIDCORE_API FSVExplosiveDef
{
	FName Id;
	double Damage = 0.0;
	double RadiusM = 0.0;
	double FuseS = 0.0;
	double NoiseM = 0.0;
	double PlaceReachM = 0.0;
};

struct SOLARVOIDCORE_API FSVWeaponData
{
	double MovingShotSpeedMps = 0.0;
	double BehindAngleDeg = 0.0;
	double RateTolerance = 0.0;
	/** How early an attack may arrive (network bunching) without being refused; the average rate still holds. */
	double RateJitterS = 0.0;
	TArray<FSVWeaponDef> Weapons;
	TArray<FSVExplosiveDef> Explosives;

	const FSVWeaponDef* Find(FName Id) const { return Weapons.FindByPredicate([Id](const FSVWeaponDef& W) { return W.Id == Id; }); }
	const FSVExplosiveDef* FindExplosive(FName Id) const { return Explosives.FindByPredicate([Id](const FSVExplosiveDef& E) { return E.Id == Id; }); }
};

enum class ESVItemKind : uint8
{
	Catalyst,
	Weapon,
	Ammo,
	Food,
	Drink,
	Clothing,
	/** Pays for building pieces (M5). */
	Material,
	/** Placed and set off (M5). */
	Explosive,
	/** M6: a spare life (GAME_SPEC 6.3). Used the moment it is taken; never carried, banked or traded. */
	Life,
	/** M6.4: a crafted special piece (Chest, Bank, Core, Workbench, Workshop); placing the piece uses it up. */
	Placeable,
	/** M6.4: a rare Echo drop used on a weapon at a Workbench. */
	Upgrade,
	/** M6.5: fuel can, hand pump, vehicle plate, drone (FSVItemDef::Tool). */
	Tool,
};

/** M6.4: what an upgrade item does to a weapon. */
enum class ESVUpgradeEffect : uint8
{
	/** + step x the weapon's damage per level. */
	Damage,
	/** + step x the weapon's base uses per level. */
	Durability,
};

struct SOLARVOIDCORE_API FSVItemDef
{
	FName Id;
	FString Name;
	ESVItemKind Kind = ESVItemKind::Clothing;
	FName Tier;
	double WeightKg = 0.0;
	int32 Stack = 1;
	FName Weapon;
	double Restores = 0.0;
	/** weapons.json explosives id, for Kind == Explosive. */
	FName Explosive;
	/** M6.4, Kind == Placeable: the building.json piece it places. */
	FName Piece;
	/** M6.4, Kind == Upgrade. */
	ESVUpgradeEffect UpgradeEffect = ESVUpgradeEffect::Damage;
	double UpgradeStep = 0.0;
	int32 UpgradeMax = 0;
	/** M6.5, Kind == Tool: fuel_can, hand_pump, vehicle_plate or drone. */
	FName Tool;
	/** M6.5: a fuel can's litres, a drone's battery seconds (kept in the stack's Loaded). */
	int32 Capacity = 0;
};

/** A placeholder object in the world: its gameplay size and look. */
struct SOLARVOIDCORE_API FSVWorldObjectDef
{
	FVector SizeCm = FVector::ZeroVector;
	FName VisualId;
};

struct SOLARVOIDCORE_API FSVItemData
{
	FName CatalystItem;
	/** M6: the spare life an Apex may drop (kind life). */
	FName LifeItem;
	TArray<FSVItemDef> Items;
	TMap<FName, FSVWorldObjectDef> WorldObjects;
	/** M6.3: multiplies a weapon's durability by its item's tier. */
	TMap<FName, double> TierDurability;
	/** M6.3: range of the fraction of its uses a looted item has already had. */
	FVector2D LootWear = FVector2D::ZeroVector;

	const FSVItemDef* Find(FName Id) const { return Items.FindByPredicate([Id](const FSVItemDef& I) { return I.Id == Id; }); }
	const FSVWorldObjectDef& WorldObject(FName Id) const;
};

enum class ESVAbilityScales : uint8
{
	Strength,
	Duration,
};

struct SOLARVOIDCORE_API FSVAbilityDef
{
	FName Id;
	FString Name;
	double Stability = 0.0;
	double CooldownS = 0.0;
	double DurationS = 0.0;
	double Amount = 0.0;
	ESVAbilityScales Scales = ESVAbilityScales::Strength;
	/** Shove: reach and cone (M6.3). */
	double RangeM = 0.0;
	double ConeDeg = 0.0;
	/** Farsight: how fast the view moves. */
	double SpeedMps = 0.0;
};

struct SOLARVOIDCORE_API FSVAbilityData
{
	TArray<FSVAbilityDef> Abilities;

	const FSVAbilityDef* Find(FName Id) const { return Abilities.FindByPredicate([Id](const FSVAbilityDef& A) { return A.Id == Id; }); }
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

/** M6.8: how a placeholder sound is generated when no asset is named (owner ruling: runtime tones, one per ID). */
enum class ESVWave : uint8
{
	Sine,
	Square,
	Saw,
	Noise,
};

/** M6.8 visuals.json sounds: an asset path, or a generated placeholder. Gameplay code only ever names the id. */
struct SOLARVOIDCORE_API FSVSoundDef
{
	FName Id;
	/** A USoundBase object path; empty = generate from the fields below. */
	FString Asset;
	ESVWave Wave = ESVWave::Sine;
	/** Start and end pitch (a glide); for noise, the low-pass cutoff. */
	double PitchHz = 440.0;
	double PitchEndHz = 440.0;
	double DurationS = 0.2;
	double Volume = 0.5;
	double AttackS = 0.01;
	double ReleaseS = 0.05;
	/** Volume wobble (0 = none): the rate in Hz and its depth 0-1. */
	double TremoloHz = 0.0;
	double TremoloDepth = 0.0;
	/** Repeats this many times inside DurationS (a growl of pulses, a burst of shots). */
	int32 Pulses = 1;
	/** Heard up to this far (metres); it fades to nothing there. */
	double RadiusM = 50.0;
	bool bLoop = false;
};

/** M6.8 visuals.json effects: a placeholder burst of simple shapes (muzzle flash, dust). */
struct SOLARVOIDCORE_API FSVEffectDef
{
	FName Id;
	FString Mesh;
	FString Material;
	FLinearColor Color = FLinearColor::White;
	int32 Count = 1;
	/** Each shape's size at the start and end (metres), and how far apart they start. */
	double SizeM = 0.2;
	double EndSizeM = 0.2;
	double SpreadM = 0.0;
	double RiseMps = 0.0;
	double DurationS = 0.1;
};

/** M6.8 visuals.json cues: one gameplay event = a sound, an effect and a subtitle. Code sends and plays cue ids only. */
struct SOLARVOIDCORE_API FSVCueDef
{
	FName Id;
	FName Sound;
	FName Effect;
	/** Shown when subtitles are on (GAME_SPEC 13 accessibility); empty = none. */
	FString Subtitle;
	/** The same cue is not played again sooner than this on one machine (a collapse throws many pieces at once). */
	double MinGapS = 0.0;
};

/** M6.8 visuals.json audio: ambient bed, the Fade's dulling, subtitles and Echo and engine sound timing. */
struct SOLARVOIDCORE_API FSVAudioData
{
	int32 SampleRate = 22050;
	FName AmbientSound;
	double AmbientVolume = 0.0;
	/** At the Fade's deepest (GAME_SPEC 13: ambient sound dulls): the ambient volume left and its low-pass cutoff. */
	double FadeAmbientVolume = 0.0;
	double FadeLowPassHz = 0.0;
	double SubtitleSeconds = 0.0;
	int32 MaxSubtitles = 0;
	/** An idle Echo calls every EchoIdleMinS-EchoIdleMaxS seconds, so it can be heard before it is seen. */
	double EchoIdleMinS = 0.0;
	double EchoIdleMaxS = 0.0;
	/** Engine loops: pitch multiplier from idle to EngineSpeedForMaxMps. */
	double EnginePitchMin = 0.0;
	double EnginePitchMax = 0.0;
	double EngineSpeedForMaxMps = 0.0;
};

/** M6.8: the cue ids gameplay code sends. Validation requires every one of them in visuals.json. */
namespace SolarVoid::Cues
{
	SOLARVOIDCORE_API extern const FName FireMelee;
	SOLARVOIDCORE_API extern const FName FireBow;
	SOLARVOIDCORE_API extern const FName FireGun;
	SOLARVOIDCORE_API extern const FName HitEcho;
	SOLARVOIDCORE_API extern const FName HitBody;
	SOLARVOIDCORE_API extern const FName HitStructure;
	SOLARVOIDCORE_API extern const FName Explosion;
	SOLARVOIDCORE_API extern const FName ZoneCollapse;
	SOLARVOIDCORE_API extern const FName BuildingBreak;
	SOLARVOIDCORE_API extern const FName PvpOn;
	/** echo_<stage>_idle, _alert, _attack. */
	SOLARVOIDCORE_API FName Echo(int32 Stage, const TCHAR* What);
	/** The engine loop sound of a vehicle type: engine_<type>. */
	SOLARVOIDCORE_API FName EngineSound(FName VehicleType);
}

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

/** Building pieces (GAME_SPEC 9.1, building.json). */
enum class ESVPieceKind : uint8
{
	Foundation,
	Wall,
	Door,
	Floor,
	Roof,
	Stairs,
	Chest,
	Bank,
	ClaimMarker,
	/** Owner ruling (M5): the heart of a plot base; if it breaks the base falls apart. */
	Core,
	/** M6.4 crafting stations (GAME_SPEC 8: by hand, workbench, workshop). */
	Workbench,
	Workshop,
};

struct SOLARVOIDCORE_API FSVMaterialDef
{
	FName Id;
	/** The item that pays for and is salvaged from this material. */
	FName Item;
	double Health = 0.0;
	double Weight = 0.0;
	/** Load (in weight units) a full-health piece can carry. */
	double Capacity = 0.0;
	/** Sideways or hanging steps a piece of this material may reach from vertical support. */
	int32 Span = 0;
};

/** One box of a piece, in the piece frame (metres; x along the piece, z up; pitch tilts it about y). */
struct SOLARVOIDCORE_API FSVPieceShape
{
	FVector OffsetM = FVector::ZeroVector;
	FVector SizeM = FVector::ZeroVector;
	double PitchDeg = 0.0;
};

struct SOLARVOIDCORE_API FSVItemCost
{
	FName Item;
	int32 Count = 0;
};

struct SOLARVOIDCORE_API FSVPieceDef
{
	FName Id;
	FString Name;
	ESVPieceKind Kind = ESVPieceKind::Wall;
	FName Material;
	TArray<FSVItemCost> Cost;
	double HealthMultiplier = 1.0;
	double WeightMultiplier = 1.0;
	/** Furniture: placed freely instead of on the 1 m grid. */
	bool bFree = false;
	/** Chests: how many stacks they hold. */
	int32 Slots = 0;
	TArray<FSVPieceShape> Shapes;
	/** M6.4: a special piece is placed with this crafted item (Cost is then just that item) and repaired with RepairCost. */
	FName Item;
	TArray<FSVItemCost> RepairCost;

	bool IsCrafted() const { return !Item.IsNone(); }
	bool IsStation() const { return Kind == ESVPieceKind::Workbench || Kind == ESVPieceKind::Workshop; }
	/** What repairing it from nothing costs. */
	const TArray<FSVItemCost>& FullRepairCost() const { return IsCrafted() ? RepairCost : Cost; }

	/** Bounds of all shapes in the piece frame (metres, yaw 0). */
	FBox LocalBoundsM() const;
	bool IsStorage() const { return Kind == ESVPieceKind::Chest; }
};

struct SOLARVOIDCORE_API FSVBuildingData
{
	double ConnectToleranceCm = 0.0;
	/** Player pieces may overlap where the overlap is at most this thin in two directions (wall corners). */
	double CornerOverlapCm = 0.0;
	/** Real hours a base takes to fall apart once its Core breaks (scaled by time_scale). */
	double CoreFallApartHours = 0.0;
	double GroundToleranceCm = 0.0;
	double GridM = 0.0;
	/** % of full health lost per real hour outside Anchors (scaled by time_scale). */
	double DecayPercentPerHour = 0.0;
	/** % of full health lost per real day in Anchors (scaled by time_scale). */
	double AnchorDecayPercentPerDay = 0.0;
	double DecayIntervalS = 0.0;
	double AnchorDamageMultiplier = 1.0;
	double SalvageFraction = 0.0;
	/** M6.4: a crafted piece salvaged with at least this fraction of its health gives its item back; below, nothing. */
	double CraftedSalvageMinHealth = 0.0;
	double BuildReachM = 0.0;
	TMap<FName, double> DamageMultipliers;
	double CollapseWaveS = 0.0;
	int32 MaxBreaksPerWave = 0;
	int32 ClientMaxDebris = 0;
	double DebrisSeconds = 0.0;
	int32 DebrisChunksPerCell = 0;
	double CollapseNoiseRadiusM = 0.0;
	double RoofCheckM = 0.0;
	/** An Echo hunting or investigating that has been pushing against something this long, below this fraction of its speed, attacks the structure in its way. */
	double EchoStuckS = 0.0;
	double EchoStuckSpeedFraction = 0.0;
	double PlotSizeM = 0.0;
	double PlotGapM = 0.0;
	double PlotMarginM = 0.0;
	TArray<FSVItemCost> ClaimCost;
	TArray<FSVMaterialDef> Materials;
	double CellHealthMultiplier = 1.0;
	double CellWeightMultiplier = 1.0;
	double CellCapacityMultiplier = 1.0;
	TArray<FSVPieceDef> Pieces;

	const FSVMaterialDef* FindMaterial(FName Id) const { return Materials.FindByPredicate([Id](const FSVMaterialDef& M) { return M.Id == Id; }); }
	const FSVPieceDef* FindPiece(FName Id) const { return Pieces.FindByPredicate([Id](const FSVPieceDef& P) { return P.Id == Id; }); }
	const FSVPieceDef* FirstOfKind(ESVPieceKind Kind) const { return Pieces.FindByPredicate([Kind](const FSVPieceDef& P) { return P.Kind == Kind; }); }
	double DamageMultiplier(FName Source) const { const double* M = DamageMultipliers.Find(Source); return M ? *M : 1.0; }
};

/** sun_damage.json (GAME_SPEC 9.4). */
/** M6.4 crafting levels (GAME_SPEC 8). A higher station also does the work of the lower ones. */
enum class ESVStation : uint8
{
	Hand,
	Workbench,
	Workshop,
};

struct SOLARVOIDCORE_API FSVRecipeDef
{
	FName Id;
	FName Output;
	int32 Count = 1;
	ESVStation Station = ESVStation::Hand;
	double TimeS = 0.0;
	TArray<FSVItemCost> Inputs;
};

/** recipes.json (M6.4). */
struct SOLARVOIDCORE_API FSVRecipeData
{
	double StationReachM = 0.0;
	double CancelMoveM = 0.0;
	/** Each repair lowers a weapon's maximum uses by this fraction of its base. */
	double RepairMaxLoss = 0.0;
	double RepairTimeS = 0.0;
	double UpgradeTimeS = 0.0;
	TArray<FSVRecipeDef> Recipes;
	/** A full repair of each item with durability. */
	TMap<FName, TArray<FSVItemCost>> Repairs;

	const FSVRecipeDef* Find(FName Id) const { return Recipes.FindByPredicate([Id](const FSVRecipeDef& R) { return R.Id == Id; }); }
};

/** M6.5: one vehicle type (vehicles.json types). */
struct SOLARVOIDCORE_API FSVVehicleTypeDef
{
	FName Id;
	FString Name;
	FName Visual;
	/** Width, length, height in metres. */
	FVector SizeM = FVector::ZeroVector;
	/** Forward, right, up in metres from the centre; seat 0 drives. */
	TArray<FVector> Seats;
	double MaxSpeedMps = 0.0;
	double ReverseMps = 0.0;
	double AccelMps2 = 0.0;
	double BrakeMps2 = 0.0;
	double CoastMps2 = 0.0;
	double TurnDegS = 0.0;
	double Health = 0.0;
	double Armour = 0.0;
	double TankL = 0.0;
	double FuelPerKm = 0.0;
	double IdleFuelPerMin = 0.0;
	double NoiseM = 0.0;
	int32 MaxPlates = 0;
	/** Hits on the riders land on the vehicle while it stands (cars, not motorbikes). */
	bool bShieldsRiders = false;
};

struct SOLARVOIDCORE_API FSVDroneData
{
	FName Item;
	double RangeM = 0.0;
	double RechargeS = 0.0;
	double SpeedMps = 0.0;
	double VerticalMps = 0.0;
	double Health = 0.0;
	double NoiseM = 0.0;
	double PickupReachM = 0.0;
	double LaunchHeightM = 0.0;
	double MaxHeightM = 0.0;
	double SendHz = 0.0;
};

/** M6.5 vehicles and the drone (vehicles.json). */
struct SOLARVOIDCORE_API FSVVehicleData
{
	double EnterReachM = 0.0;
	double ActionReachM = 0.0;
	double ExitMaxSpeedMps = 0.0;
	double SendHz = 0.0;
	double SpeedTolerance = 0.0;
	double NoiseIntervalS = 0.0;
	double CrashSpeedMps = 0.0;
	double CrashDamagePerMps = 0.0;
	double RamSpeedMps = 0.0;
	double RamDamagePerMps = 0.0;
	double RamSelfFraction = 0.0;
	double RamRepeatS = 0.0;
	double DestroyedEjectDamage = 0.0;
	TArray<double> EchoDamageByStage;
	double FirearmDamage = 1.0;
	double MeleeDamage = 1.0;
	double ExplosiveDamage = 1.0;
	double OtherDamage = 1.0;
	double MaxArmour = 0.0;
	FName PlateItem;
	double PlateArmour = 0.0;
	double PlateSpeedLoss = 0.0;
	double PlateFitS = 0.0;
	double PlateRemoveS = 0.0;
	FName CanItem;
	FName PumpItem;
	double RefuelS = 0.0;
	double PumpS = 0.0;
	double FillCanS = 0.0;
	FSVIntRange StationFuelL;
	double StationReachM = 0.0;
	/** By loot table id (or "default"): fraction of a can's capacity and its weight. */
	TMap<FName, TArray<FVector2D>> CanFill;
	TArray<FSVItemCost> RepairCost;
	double RepairFraction = 0.0;
	double RepairS = 0.0;
	FVector2D SpawnFuel = FVector2D::ZeroVector;
	FVector2D SpawnHealth = FVector2D::ZeroVector;
	double TrunkCanChance = 0.0;
	/** By zone type (or "default"): type id and weight. */
	TMap<FName, TArray<TPair<FName, double>>> TypeWeights;
	TArray<FSVVehicleTypeDef> Types;
	FSVDroneData Drone;

	const FSVVehicleTypeDef* Find(FName Id) const { return Types.FindByPredicate([Id](const FSVVehicleTypeDef& T) { return T.Id == Id; }); }
};

/** M6.6: one stat a recruiter can raise with Catalyst (survivors.json training). */
struct SOLARVOIDCORE_API FSVTrainingDef
{
	/** health (adds Step health per point) or damage (adds Step to the damage multiplier per point). */
	FName Stat;
	FString Name;
	int32 Catalyst = 0;
	double Step = 0.0;
	int32 MaxPoints = 0;
};

/** M6.6: survivors and every unturned person (survivors.json). */
struct SOLARVOIDCORE_API FSVSurvivorData
{
	TArray<FString> NameSyllables;
	FName PocketsTable;
	int32 PackSlots = 0;
	double PackKg = 0.0;
	double GatherSearchRadiusM = 0.0;
	double TakeReachM = 0.0;
	double GatherRestS = 0.0;
	int32 FullStacks = 0;
	double SenseM = 0.0;
	int32 MaxStage = 0;
	int32 RecruitMaxStage = 0;
	double MeleeReachM = 0.0;
	double RangedKeepM = 0.0;
	double UnarmedDamage = 0.0;
	double Margin = 1.0;
	double NeedMultiplier = 1.0;
	double TalkReachM = 0.0;
	/** [alignment, chance] points, alignment rising. */
	TArray<FVector2D> JoinChance;
	double AskAgainS = 0.0;
	double FollowDistanceM = 0.0;
	double HomeRadiusM = 0.0;
	TArray<FSVTrainingDef> Training;
	/** Barter value of each item (0: never traded). */
	TMap<FName, int32> Values;

	const FSVTrainingDef* FindTraining(FName Stat) const { return Training.FindByPredicate([Stat](const FSVTrainingDef& T) { return T.Stat == Stat; }); }
};

struct SOLARVOIDCORE_API FSVSunDamageData
{
	double BaseHours = 0.0;
	double TierHours = 0.0;
	double DurabilityHours = 0.0;
	TMap<FName, int32> Tiers;
	int32 MaxTier = 0;
	double FadeAt = 0.0;
	double CrackAt = 0.0;
	double CheckIntervalS = 0.0;
};

/** alignment.json (owner ruling, M4). */
struct SOLARVOIDCORE_API FSVAlignmentData
{
	double Min = 0.0;
	double Max = 0.0;
	double Start = 0.0;
	/** Index = stage - 1. */
	TArray<double> EchoKillByStage;
	double CitizenKill = 0.0;
	double PlayerKillShotFirst = 0.0;
	double PlayerKillSelfDefence = 0.0;
	double PlayerKillHostile = 0.0;
	double HostileAtOrBelow = 0.0;
	double TrustedAtOrAbove = 0.0;
	FString HostileName;
	FString NeutralName;
	FString TrustedName;

	double EchoKill(int32 Stage) const { return EchoKillByStage.IsValidIndex(Stage - 1) ? EchoKillByStage[Stage - 1] : 0.0; }
	bool IsHostile(double Value) const { return Value <= HostileAtOrBelow; }
	const FString& TierName(double Value) const { return Value <= HostileAtOrBelow ? HostileName : (Value >= TrustedAtOrAbove ? TrustedName : NeutralName); }
	double Clamp(double Value) const { return FMath::Clamp(Value, Min, Max); }
};

struct SOLARVOIDCORE_API FSVLootEntry
{
	FName Item;
	double Weight = 0.0;
	FSVIntRange Count = { 1, 1 };
};

struct SOLARVOIDCORE_API FSVLootTable
{
	FName Id;
	/** How many entries one container rolls. */
	FSVIntRange Rolls = { 1, 1 };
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
	/** M7.4: optional regions.json. */
	FSVClusterData Cluster;
	TArray<FSVVisualDef> Visuals;
	FSVLightingData Lighting;
	TArray<FSVSoundDef> Sounds;
	TArray<FSVEffectDef> Effects;
	TArray<FSVCueDef> Cues;
	FSVAudioData Audio;
	TArray<FSVLootTable> LootTables;
	FSVWeaponData Weapons;
	FSVItemData Items;
	FSVAbilityData Abilities;
	FSVAlignmentData Alignment;
	FSVBuildingData Building;
	FSVRecipeData Recipes;
	FSVSunDamageData SunDamage;
	FSVVehicleData Vehicles;
	FSVSurvivorData Survivors;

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
	const FSVSoundDef* FindSound(FName Id) const;
	const FSVEffectDef* FindEffect(FName Id) const;
	const FSVCueDef* FindCue(FName Id) const;
	/** Uses an item has before it breaks, 0 if it has no durability (M6.3). */
	int32 MaxUses(FName Item) const;
	/** M6.4: this weapon's uses after its repairs (each - repair_max_loss of the base) and durability upgrades. */
	int32 MaxUses(const FSVItemStack& Stack) const;
	/** M6.4: what its damage upgrades multiply a weapon's damage by (1 with none). */
	double DamageMultiplier(const FSVItemStack& Stack) const;
	bool IsBroken(const FSVItemStack& Stack) const;
	const FSVEchoStageDef* FindEchoStage(int32 Stage) const;
	const FSVLootTable* FindLootTable(FName Id) const;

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
