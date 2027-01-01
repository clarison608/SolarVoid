#pragma once

#include "CoreMinimal.h"
#include "Containers/SparseArray.h"
#include "SVZoneCoord.h"
#include "SVZoneTypes.h"
#include "SVInventory.h"

class FSVGameData;
class FSVRegionNav;
struct FSVZoneLayout;
class FJsonObject;

enum class ESVLifeKind : uint8
{
	Person,
	Animal,
	Echo,
};

/** What a person, animal or Echo is doing (GAME_SPEC 5.4 states, plus Follow for packs). */
enum class ESVMind : uint8
{
	Idle,
	Wander,
	Investigate,
	Hunt,
	Attack,
	Feed,
	Flee,
	Migrate,
	Follow,
	/** M6.6: a person fighting an Echo (TargetId) with the weapon they carry. */
	Fight,
	/** M6.6: a person walking to a loot box (LootAt) to take what is in it. */
	Gather,
};

/** M6.6: what a recruit does (owner ruling: go to the base, or follow). */
enum class ESVRecruitMode : uint8
{
	None,
	/** Stays near the owner's plot (HomeBase) and guards it. */
	Home,
	/** Follows the owner. */
	Follow,
};

/**
 * One persistent individual (GAME_SPEC 5.5: no abstract population). People and animals become Echoes only by turning;
 * nothing else ever creates an Echo. The record is the single source of truth at every simulation level: a nearby
 * actor reads and writes it, so changing level cannot change who the Echo is.
 */
struct SOLARVOIDCREATURES_API FSVLifeRecord
{
	uint64 Id = 0;
	ESVLifeKind Kind = ESVLifeKind::Person;
	/** World position on the ground, cm. */
	FVector Position = FVector::ZeroVector;
	FVector Heading = FVector::ForwardVector;
	/** Zone and generation it was born in (people) or turned in (Echoes, GAME_SPEC 5.3). */
	FZoneCoord Home;
	int32 HomeGeneration = 0;
	/** People and animals stay near where they were placed. */
	FVector HomeSpot = FVector::ZeroVector;

	// People and animals.
	float Exposure = 0.0f;
	float RateScale = 1.0f;
	bool bResists = false;

	// Echoes (GAME_SPEC 11.2 FEchoRecord).
	uint64 OriginId = 0;
	ESVLifeKind OriginKind = ESVLifeKind::Person;
	bool bEscapedHome = false;
	uint8 Stage = 1;
	float Biomass = 0.0f;
	float Health = 0.0f;
	float Hunger = 0.0f;
	bool bLeavingFade = false;

	// Behaviour.
	ESVMind Mind = ESVMind::Idle;
	FVector Goal = FVector::ZeroVector;
	uint64 TargetId = 0;
	/** A body being eaten (player bodies, GAME_SPEC 5.2). */
	uint64 TargetCarcass = 0;
	/** A player being hunted (actor level only). */
	int32 TargetPlayer = INDEX_NONE;
	double BusyUntil = 0.0;
	double NextAttack = 0.0;
	/** M5: heading for a base Core in an Anchor (not saved: chosen again at every think). */
	bool bCoreTarget = false;
	/** M5: the goal is walled in (no route); the Echo goes straight at it and breaks what is in the way (not saved). */
	bool bWalledIn = false;
	/** M6: an Apex heading for a building to break (not saved: chosen again at every think). */
	bool bRazeTarget = false;
	/** M6: following a commanding Echo's hunt (not saved). */
	bool bCommanded = false;
	/** A hurt person keeps running from the attacker until then (not saved). */
	double ScaredUntil = 0.0;
	TArray<FVector> Route;
	int32 RouteIndex = 0;
	int64 RouteVersion = -1;
	FVector RouteGoal = FVector::ZeroVector;

	/** Server world time the needs (Exposure, Hunger) were last advanced, and of the last travel-logic update. */
	double NeedsTime = 0.0;
	double LastTravel = 0.0;
	double NextTravel = 0.0;
	/** True while an actor stands for this record (Full or Reduced level). */
	bool bHasActor = false;

	// M6.6 people: every unturned person carries items and may fight, gather, trade and join a player.
	FString Name;
	TArray<FSVItemStack> Pack;
	/** Player key and character name of the player this person joined (empty: a stranger). */
	FString Owner;
	FString OwnerName;
	ESVRecruitMode RecruitMode = ESVRecruitMode::None;
	/** Where a Home recruit stays (the owner's plot). */
	FVector HomeBase = FVector::ZeroVector;
	/** Catalyst put into health and damage (survivors.json training). */
	int32 HealthPoints = 0;
	int32 DamagePoints = 0;
	/** Not saved: the box being walked to, when gathering may start again, and until when a player is talking to them. */
	FVector LootAt = FVector::ZeroVector;
	bool bHasLoot = false;
	double GatherUntil = 0.0;
	double NextGather = 0.0;
	double TalkUntil = 0.0;

	bool IsRecruit() const { return RecruitMode != ESVRecruitMode::None; }

	bool IsEcho() const { return Kind == ESVLifeKind::Echo; }
};

/** What the simulation needs from the world around it. Tests supply their own. */
struct SOLARVOIDCREATURES_API FSVLifeWorld
{
	TFunction<EZoneState(const FZoneCoord&)> ZoneState;
	TFunction<int32(const FZoneCoord&)> ZoneGeneration;
	TFunction<bool(double ServerTime)> IsDay;
	/** M5: true if At is in an Anchor zone with a standing base Core; OutCore is the nearest one (feet level). */
	TFunction<bool(const FVector& At, FVector& OutCore)> AnchorCore;
	/** M5: an Echo hits the structure part nearest in front of it (feet, way it faces, reach, damage). True if one was hit. */
	TFunction<bool(const FVector& Feet, const FVector& Toward, double ReachCm, double Damage)> AttackStructure;
	/** M6: the nearest standing structure (a generated building or a built piece) within RadiusCm of At. */
	TFunction<bool(const FVector& At, double RadiusCm, FVector& OutPoint)> NearestStructure;
	/** M6.6: the nearest loot box with something in it within RadiusCm of At (feet level). */
	TFunction<bool(const FVector& At, double RadiusCm, FVector& OutBox)> FindLoot;
	/** M6.6: moves what fits (Slots, Kg) from the loot box within ReachCm of At into Into. Returns the number of items moved. */
	TFunction<int32(const FVector& At, double ReachCm, FSVInventory& Into, int32 Slots, double Kg)> TakeLoot;
};

/** A player as the simulation sees one: position and whether this Echo can see them (actor level only). */
struct SOLARVOIDCREATURES_API FSVLifePlayer
{
	FVector Position = FVector::ZeroVector;
	FString Name;
	/** M6.6: the player key (recruits follow their owner by it). */
	FString Key;
};

/** Running totals for logs, audits and tests. */
struct SOLARVOIDCREATURES_API FSVLifeStats
{
	int32 PeopleCreated = 0;
	int32 Turned = 0;
	int32 Eaten = 0;
	int32 EchoesEaten = 0;
	int32 LostToCollapse = 0;
	int32 TravelUpdates = 0;
	int32 SpeedViolations = 0;
	int32 WaterViolations = 0;
	int32 PlayerHits = 0;
	int32 EchoesKilled = 0;
	/** Citizens killed by players (M4). */
	int32 PeopleKilled = 0;
	int32 CarcassesEaten = 0;
	/** M5: Echo decisions to go for a base Core, and structure hits by Echoes without an actor (travel logic). */
	int32 CoreTargets = 0;
	int32 SimStructureHits = 0;
	/** M6: stage rises held back by the per-zone Warden and Apex limits; Echoes that took up a commanding Echo's hunt;
	 *  Apex decisions to go for a building. */
	int32 BossCapsHeld = 0;
	int32 Commanded = 0;
	int32 RazeTargets = 0;
	/** M6.6: items people took from loot boxes, their hits and kills on Echoes, fights settled by travel logic, and armed
	 *  people who stood their ground against an Echo instead of being eaten on the spot. */
	int32 ItemsGathered = 0;
	int32 SurvivorHits = 0;
	int32 SurvivorKills = 0;
	int32 SettledFights = 0;
	int32 FoughtBack = 0;
	double LongestTickMs = 0.0;
	double MaxSpeedRatio = 0.0;
};

/**
 * People, animals and Echoes of one Region (GAME_SPEC 3.5, 5). Pure C++: no actors, testable without a world.
 * Travel logic (5.5) runs here for every record without an actor; actors (Full and Reduced levels) call the same
 * Think and Resolve, so behaviour does not depend on the level.
 */
class SOLARVOIDCREATURES_API FSVLifeSim
{
public:
	void Init(const FSVGameData& InData, FSVRegionNav& InNav, FSVLifeWorld InWorld);

	/** A zone rebuilt with people and animals at its spawn points (GAME_SPEC 4.3 step 8: never Echoes). */
	void SpawnPopulation(const FSVZoneLayout& Layout, const FVector& ZoneOriginCm, uint64 PopulationSeed, double Now);
	/** Collapse: every record inside the zone is deleted (GAME_SPEC 5.5). */
	void OnZoneCollapsed(const FZoneCoord& Coord);
	/** Fade: Echoes inside sense it and fade_leave_chance of them try to leave (GAME_SPEC 5.4). */
	void OnZoneFade(const FZoneCoord& Coord);
	void ReportNoise(const FVector& Location, double RadiusCm, double Now);
	void SetPlayers(TArray<FSVLifePlayer> InPlayers) { Players = MoveTemp(InPlayers); }

	/** Travel logic for records without actors, at most travel_updates_per_frame this call. */
	void Tick(double Now);

	// Shared by travel logic and actors.
	/** Advances Exposure (and turning) or Hunger to Now. Returns the record's index afterwards (a turned person is a new Echo). */
	int32 AdvanceNeeds(int32 Index, double Now);
	/** Chooses what to do: Mind, Goal, TargetId. CanSee (actor level) filters players by line of sight; null = no players. */
	void Think(int32 Index, double Now, TFunctionRef<bool(const FVector& From, const FVector& To)> CanSee);
	/**
	 * Attacks, feeds or fights if the target is within ReachCm. Returns true if something was resolved. SettleS > 0 (travel
	 * logic): a fight between a person and an Echo is settled over that many seconds at once (M6.6).
	 */
	bool Resolve(int32 Index, double Now, double ReachCm, double SettleS = 0.0);
	/** Moves a record (actor or travel logic) and audits speed and water against what it could really have done. */
	void MoveTo(int32 Index, const FVector& NewPosition, double AllowedCm);
	/** Plans (or keeps) a route to the record's Goal. False if it has nowhere to go. */
	bool EnsureRoute(int32 Index);
	/** Walking speed (m/s) for the record's current Mind. */
	double SpeedMps(const FSVLifeRecord& R) const;

	// Records.
	int32 IndexOf(uint64 Id) const;
	FSVLifeRecord* Find(uint64 Id);
	const FSVLifeRecord* Find(uint64 Id) const;
	FSVLifeRecord& At(int32 Index) { return Records[Index]; }
	const FSVLifeRecord& At(int32 Index) const { return Records[Index]; }
	bool IsValidIndex(int32 Index) const { return Records.IsValidIndex(Index); }
	int32 Num() const { return Records.Num(); }
	template <typename F> void ForEach(F&& Fn) const { for (auto It = Records.CreateConstIterator(); It; ++It) { Fn(It.GetIndex(), *It); } }
	/** Indices of records within RadiusCm (2D). */
	void Near(const FVector& At, double RadiusCm, TArray<int32>& Out) const;

	/** Every Echo traces back to a person or animal that existed in its home zone and generation (M2 acceptance). */
	bool AuditOrigins(FString& OutProblem) const;
	int32 CountKind(ESVLifeKind Kind) const;
	/** Recompute the Echo's stage from its Biomass (and the per-zone limits); rescales Health on a change. */
	void UpdateStage(FSVLifeRecord& R) const;
	const FSVLifeStats& GetStats() const { Stats.BossCapsHeld = BossCapsHeldCount; return Stats; }
	FSVLifeStats& MutableStats() { return Stats; }

	/**
	 * A player hurt this Echo (Damage already after armour). Staggers it, makes it hunt AttackerPlayer (an index into the
	 * players given to SetPlayers, or INDEX_NONE) and kills it at 0 Health. Returns true if it died; the record is then gone.
	 */
	bool DamageEcho(int32 Index, double Damage, double StaggerS, double Now, int32 AttackerPlayer);
	/**
	 * A player hurts a citizen (M4). Health starts at people.person_health on the first hit. A hurt person runs from
	 * From; at 0 the person dies, leaves a body Echoes can eat, and the record is gone. Animals are not affected.
	 */
	bool DamagePerson(int32 Index, double Damage, double Now, const FVector& From, bool bStand = false);

	/** A body Echoes can eat once (a dead player's, GAME_SPEC 5.2). Not saved: bodies vanish with a restart. */
	uint64 AddCarcass(const FVector& Position, double Biomass);
	void RemoveCarcass(uint64 Id);
	int32 NumCarcasses() const { return Carcasses.Num(); }

	/** Test hook: add an Echo exactly as turning would, from an existing person or animal. */
	uint64 TurnNow(int32 Index, double Now);
	/** M6.6 (tests, admin): a person at Position with Pack; bResists makes a survivor. Returns the record id. */
	uint64 AddPerson(const FVector& Position, bool bResists, const TArray<FSVItemStack>& Pack, double Now, uint64 Seed);
	/** M6.6: the index of the player with this key among those given to SetPlayers, or INDEX_NONE. */
	int32 PlayerIndexOfKey(const FString& Key) const;

	/** M6.6: a person died with items; the world leaves them on the ground (only where a player can see it: actor level). */
	TFunction<void(const FVector& Position, const TArray<FSVItemStack>& Items)> OnDropPack;
	/** M6.6: a person killed an Echo of this stage; a survivor took this many items from a loot box. */
	TFunction<void(uint64 PersonId, int32 Stage)> OnSurvivorKill;
	TFunction<void(uint64 PersonId, int32 Items)> OnGathered;

	/** Called when a record disappears (eaten, collapse) and when a person turns (old id, new Echo id). */
	TFunction<void(uint64 Id)> OnRemoved;
	TFunction<void(uint64 OldId, uint64 NewId)> OnTurned;
	/** An Echo's attack landed on a player (index into SetPlayers). The world applies the damage. */
	TFunction<void(int32 PlayerIndex, uint64 EchoId, int32 Stage, double Damage)> OnPlayerHit;
	/** An Echo finished eating a body. */
	TFunction<void(uint64 CarcassId)> OnCarcassEaten;

	TSharedRef<FJsonObject> Save(const FDateTime& NowUtc, double NowServer, const TMap<FZoneCoord, int32>* ZoneGenerations = nullptr) const;
	/** M6.7: each zone's generation as Save reads it, gathered on the game thread so a copy of the sim can be saved on another. */
	TMap<FZoneCoord, int32> GatherZoneGenerations() const;
	/** Restores records; those inside zones whose generation changed, or that are closed, are dropped. */
	void Load(const FJsonObject& Json, const FDateTime& NowUtc, double NowServer);

private:
	struct FOrigin
	{
		ESVLifeKind Kind = ESVLifeKind::Person;
		FZoneCoord Zone;
		int32 Generation = 0;
	};
	struct FCarcass
	{
		uint64 Id = 0;
		FVector Position = FVector::ZeroVector;
		double Biomass = 0.0;
	};
	struct FNoise
	{
		FVector Location;
		double RadiusCm = 0.0;
		double Time = 0.0;
	};

	int32 Add(FSVLifeRecord&& Record);
	void Remove(int32 Index);
	void Rebucket(int32 Index, const FVector& From, const FVector& To);
	/** M6.6: survivor choices for a calm person; false leaves the ordinary person logic to run. */
	bool ThinkSurvivor(int32 Index, double Now);
	/** M6.6: a person's attack, gathering or settled fight. */
	bool ResolvePerson(int32 Index, double Now, double ReachCm, double SettleS);
	/** M6.6: a person and an Echo fight for Seconds (travel logic). Returns true if anything happened. */
	bool SettleFight(int32 PersonIndex, int32 EchoIndex, double Now, double Seconds);
	/** M6.6: the person dies with their items dropped (used by every death of a person). */
	void DropPack(const FSVLifeRecord& R) const;
	static FIntPoint BucketOf(const FVector& At);
	void TravelUpdate(int32 Index, double Now);
	/** M5: a walled-in goal (or a Core): walk straight at it as far as the ground is open, then hit the structure in the way. */
	void PushThrough(int32 Index, double Now, double BudgetCm, double ElapsedS);
	/** M5: whether this record goes straight at its goal when no route reaches it (a Core, or prey or a noise within sight; never a player). */
	bool PressesThroughWalls(const FSVLifeRecord& R) const;
	/** A person or animal that will turn before its next travel update is updated at that moment instead. */
	void ScheduleTurn(FSVLifeRecord& R, double Now) const;
	void ThinkPerson(int32 Index, double Now);
	void ThinkEcho(int32 Index, double Now, TFunctionRef<bool(const FVector&, const FVector&)> CanSee);
	void Wander(FSVLifeRecord& R, const FVector& Centre, double RadiusCm);
	bool FollowRoute(int32 Index, double BudgetCm);
	bool HeardNoise(const FSVLifeRecord& R, double Now, double Multiplier, FVector& Out) const;
	int32 Turn(int32 Index, double Now);
	void Eat(int32 EaterIndex, int32 VictimIndex, double Now);
	void EatCarcass(int32 EaterIndex, int32 CarcassIndex, double Now);
	int32 CarcassIndexOf(uint64 Id) const { return Carcasses.IndexOfByPredicate([Id](const FCarcass& C) { return C.Id == Id; }); }
	bool IsNight(double Now) const { return World.IsDay && !World.IsDay(Now); }

	const FSVGameData* Data = nullptr;
	FSVRegionNav* Nav = nullptr;
	FSVLifeWorld World;
	TSparseArray<FSVLifeRecord> Records;
	/** M6: home-bound Echoes at each stage that has a per-zone limit, by home zone and generation (GAME_SPEC 5.3: 3
	 *  Wardens and 1 Apex of its own). Counted afresh every second and raised at once on each promotion. */
	mutable TMap<FIntVector, TArray<int32>> HomeBossCounts;
	mutable double HomeBossCountedAt = -1.0;
	mutable int32 BossCapsHeldCount = 0;
	/** M6: hunting Echoes whose stage commands lower ones, gathered once a second (most of the time there are none, and
	 *  every Echo asks at every think). */
	mutable TArray<int32> Commanders;
	/** The highest Echo stage in each bucket, never too low: raised whenever an Echo enters a bucket or grows, made exact
	 *  again once a second. Lets the "is anything bigger near?" questions skip buckets with nothing bigger (most of them). */
	mutable TMap<FIntPoint, uint8> TopStage;
	void RaiseTop(const FIntPoint& Bucket, const FSVLifeRecord& R) const;
	bool AnyLargerEchoNear(const FVector& At, double RadiusCm, uint8 Stage) const;
	void RecountHomeBosses(double Now) const;
	/** The highest stage the per-zone limits allow this home-bound Echo to grow into (Stage itself if none applies). */
	int32 CapForHome(const FSVLifeRecord& R, int32 Stage) const;
	TMap<uint64, int32> IdToIndex;
	TMap<FIntPoint, TArray<int32>> Buckets;
	/** Every person and animal that has existed and may still be the origin of an Echo. */
	TMap<uint64, FOrigin> Origins;
	TArray<FNoise> Noises;
	TArray<FCarcass> Carcasses;
	uint64 NextCarcassId = 1;
	TArray<FSVLifePlayer> Players;
	uint64 NextId = 1;
	int32 Cursor = 0;
	mutable FSVLifeStats Stats;
};
