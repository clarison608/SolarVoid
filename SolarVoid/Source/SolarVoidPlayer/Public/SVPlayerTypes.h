#pragma once

#include "CoreMinimal.h"
#include "SVGameData.h"
#include "SVInventory.h"
#include "SVPlayerTypes.generated.h"

class AActor;
class ASVCharacter;
struct FSVItemDef;

/** One inventory stack as the owning client sees it (the server owns the real FSVInventory). */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVNetItem
{
	GENERATED_BODY()

	UPROPERTY() FName Item;
	UPROPERTY() int32 Count = 0;
	UPROPERTY() int32 Loaded = 0;
	/** Uses had and uses it has in all (0 = no durability), GAME_SPEC 8. */
	UPROPERTY() int32 Wear = 0;
	UPROPERTY() int32 MaxUses = 0;
	/** M6.4: times repaired, durability and damage upgrade levels. */
	UPROPERTY() uint8 Repairs = 0;
	UPROPERTY() uint8 Reinforced = 0;
	UPROPERTY() uint8 Honed = 0;

	bool operator==(const FSVNetItem& O) const
	{
		return Item == O.Item && Count == O.Count && Loaded == O.Loaded && Wear == O.Wear && MaxUses == O.MaxUses && Repairs == O.Repairs && Reinforced == O.Reinforced && Honed == O.Honed;
	}
	static TArray<FSVNetItem> From(const FSVInventory& Inventory);
};

/** M6.4: the crafting job the owner sees (progress bar). */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVNetCraft
{
	GENERATED_BODY()

	/** 0 none, 1 craft, 2 repair, 3 upgrade. */
	UPROPERTY() uint8 Kind = 0;
	UPROPERTY() FString What;
	/** Server time it finishes, and how long it takes in all. */
	UPROPERTY() float Until = 0.0f;
	UPROPERTY() float Seconds = 0.0f;
};

/** Survival stats for the owner's HUD, rounded so they do not replicate every frame. */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVNetVitals
{
	GENERATED_BODY()

	UPROPERTY() float Health = 0.0f;
	UPROPERTY() float MaxHealth = 0.0f;
	UPROPERTY() float Stamina = 0.0f;
	UPROPERTY() float MaxStamina = 0.0f;
	UPROPERTY() float Stability = 0.0f;
	UPROPERTY() float Hunger = 0.0f;
	UPROPERTY() float Thirst = 0.0f;
	UPROPERTY() float CarriedKg = 0.0f;
	UPROPERTY() float CarryKg = 0.0f;

	bool operator==(const FSVNetVitals& O) const
	{
		return Health == O.Health && MaxHealth == O.MaxHealth && Stamina == O.Stamina && MaxStamina == O.MaxStamina && Stability == O.Stability
			&& Hunger == O.Hunger && Thirst == O.Thirst && CarriedKg == O.CarriedKg && CarryKg == O.CarryKg;
	}
};

/** An ability slot as the owner sees it. Times are server world seconds. */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVNetAbility
{
	GENERATED_BODY()

	UPROPERTY() FName Id;
	UPROPERTY() int32 Rank = 1;
	UPROPERTY() float ReadyAt = 0.0f;
	UPROPERTY() float ActiveUntil = 0.0f;

	bool operator==(const FSVNetAbility& O) const { return Id == O.Id && Rank == O.Rank && ReadyAt == O.ReadyAt && ActiveUntil == O.ActiveUntil; }
};

/** What the player sees after dying (GAME_SPEC 15: every death explainable). */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVDeathReport
{
	GENERATED_BODY()

	UPROPERTY() bool bValid = false;
	UPROPERTY() FString Cause;
	UPROPERTY() FString Place;
	UPROPERTY() int32 LivesBefore = 0;
	UPROPERTY() int32 LivesAfter = 0;
	/** Collapse death: carried items destroyed. Otherwise they lie at the body. */
	UPROPERTY() bool bCollapse = false;
	/** Died with 0 remaining: the character is gone and only its memorial remains. */
	UPROPERTY() bool bFinal = false;
	UPROPERTY() int32 FinalLevel = 0;
	UPROPERTY() float SecondsSurvived = 0.0f;
	UPROPERTY() TArray<int32> KillsByStage;
};

/** One PvP flag as one of its two players sees it (GAME_SPEC 13: active flags with time left, in Anchors). */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVNetPvpFlag
{
	GENERATED_BODY()

	UPROPERTY() FString Other;
	/** True: I attacked them (they may start a fight). False: they attacked me (I may). */
	UPROPERTY() bool bOutgoing = false;
	UPROPERTY() bool bCombat = false;
	UPROPERTY() float SecondsLeft = 0.0f;

	bool operator==(const FSVNetPvpFlag& O) const { return Other == O.Other && bOutgoing == O.bOutgoing && bCombat == O.bCombat && FMath::RoundToInt(SecondsLeft) == FMath::RoundToInt(O.SecondsLeft); }
};

/** A group member for the group panel. */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVNetGroupMember
{
	GENERATED_BODY()

	UPROPERTY() FString Name;
	UPROPERTY() bool bLeader = false;
	UPROPERTY() bool bOnline = false;
	UPROPERTY() float HealthFraction = 0.0f;
	UPROPERTY() FVector_NetQuantize Location = FVector::ZeroVector;

	bool operator==(const FSVNetGroupMember& O) const
	{
		return Name == O.Name && bLeader == O.bLeader && bOnline == O.bOnline && HealthFraction == O.HealthFraction && FVector(Location).Equals(O.Location, 100.0);
	}
};

/** A shared marker the owner can see (their own or a group member's). */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVNetMarker
{
	GENERATED_BODY()

	UPROPERTY() FString Owner;
	UPROPERTY() FVector_NetQuantize Location = FVector::ZeroVector;
	UPROPERTY() float SecondsLeft = 0.0f;

	bool operator==(const FSVNetMarker& O) const { return Owner == O.Owner && FVector(Location).Equals(O.Location, 1.0) && FMath::RoundToInt(SecondsLeft / 10.0f) == FMath::RoundToInt(O.SecondsLeft / 10.0f); }
};

/** Group requests (GAME_SPEC 10). Arg is a character name; Invite with an empty Arg uses the player in front. */
UENUM()
enum class ESVGroupOp : uint8
{
	Invite,
	Accept,
	Leave,
	Kick,
};

/**
 * What a player body needs from the rest of the game. The Player module depends only on Core (GAME_SPEC 11.1), so the
 * game mode (SolarVoidNet) fills these in when it spawns a character. All are called on the server.
 */
/** Requests on a built piece in front of the player (GAME_SPEC 9.1). */
UENUM()
enum class ESVStructureOp : uint8
{
	Salvage,
	Repair,
	/** Owner ruling (M5): start moving your Core (the one in view). */
	MoveCore,
};

/** M6.6: what a player asks a person (E opens the talk panel). */
UENUM()
enum class ESVTalkOp : uint8
{
	Open,
	Close,
	/** Ask a stranger to join (a chance by alignment). */
	Join,
	/** Give and take items (barter by value; the player's own recruit hands over anything). */
	Trade,
	/** Own recruit: follow me / go to my plot / leave me. */
	Follow,
	GoHome,
	Dismiss,
	/** Own recruit: spend Catalyst on a stat (Stat: health or damage). */
	Train,
};

USTRUCT()
struct SOLARVOIDPLAYER_API FSVTalkRequest
{
	GENERATED_BODY()

	UPROPERTY() ESVTalkOp Op = ESVTalkOp::Open;
	UPROPERTY() FName Stat;
	/** Items the player gives and items they take (Item and Count only). */
	UPROPERTY() TArray<FSVNetItem> Give;
	UPROPERTY() TArray<FSVNetItem> Take;
};

/** M6.6: the talk panel as the server sends it. */
USTRUCT()
struct SOLARVOIDPLAYER_API FSVTalkView
{
	GENERATED_BODY()

	UPROPERTY() bool bOpen = false;
	UPROPERTY() int64 RecordId = 0;
	UPROPERTY() FString Name;
	UPROPERTY() bool bSurvivor = false;
	/** 0 a stranger, 1 the player's own recruit, 2 someone else's recruit. */
	UPROPERTY() uint8 Relation = 0;
	UPROPERTY() FString OwnerName;
	/** ESVRecruitMode: 0 none, 1 home, 2 follow. */
	UPROPERTY() uint8 Mode = 0;
	/** Where a Home recruit stays (the player's plot). */
	UPROPERTY() FVector Home = FVector::ZeroVector;
	UPROPERTY() float Health = 0.0f;
	UPROPERTY() float MaxHealth = 0.0f;
	UPROPERTY() int32 HealthPoints = 0;
	UPROPERTY() int32 DamagePoints = 0;
	/** Chance 0-1 they would join this player (strangers who can join; negative: they never join). */
	UPROPERTY() float JoinChance = -1.0f;
	UPROPERTY() TArray<FSVNetItem> Pack;
	/** The reply to the last request. */
	UPROPERTY() FString Message;
	/** The last request was a trade that went through (the client clears its offer). */
	UPROPERTY() bool bTraded = false;
};

/** M6.6: one line of the talk panel's trade list: an item they carry (bTheirs) or one the player carries. */
struct SOLARVOIDPLAYER_API FSVTalkRow
{
	bool bTheirs = false;
	FName Item;
	int32 Have = 0;
	int32 Value = 0;
	/** How many are in the offer. */
	int32 Offered = 0;
};

struct SOLARVOIDPLAYER_API FSVPlayerServices
{
	/** M6.6: the player asks a person something (reach already checked). Fills the panel; Out.bOpen false closes it. */
	TFunction<void(ASVCharacter& Body, AActor& Person, const FSVTalkRequest& Request, FSVTalkView& Out)> Talk;
	/** zones.json stability_drain_multiplier where the body stands (0 in an Anchor). */
	TFunction<double(const FVector& Location)> StabilityMultiplierAt;
	/** Exact time left in the zone at Location (for Timesense). False if it has no timer. */
	TFunction<bool(const FVector& Location, double& OutSecondsLeft, FString& OutZone)> ZoneSecondsLeft;
	/** A noise every Echo may hear (GAME_SPEC 5.4: one noise system). */
	TFunction<void(const FVector& Location, double RadiusCm, AActor* Instigator)> ReportNoise;
	/** The body reached 0 Health. KillerKey: the player whose hit killed it, or empty. */
	TFunction<void(ASVCharacter& Body, const FString& Cause, const FString& KillerKey)> OnDied;
	/**
	 * A direct weapon hit by one player on another (GAME_SPEC 10, 10.1). True: apply the damage. The game mode decides
	 * flags and tells both players.
	 */
	TFunction<bool(ASVCharacter& Attacker, ASVCharacter& Victim, bool bDirectHit)> ResolvePlayerHit;
	/** A validated group request. Target: the player in front, for Invite with no name. */
	TFunction<void(ASVCharacter& Body, ESVGroupOp Op, const FString& Arg, ASVCharacter* Target)> GroupRequest;
	/** A validated marker request. */
	TFunction<void(ASVCharacter& Body, const FVector& Location)> PlaceMarker;
	/** M5: build Piece where the view meets the world (AimCm), turned YawDeg. The game mode pays and places, and tells the player. */
	TFunction<void(ASVCharacter& Body, FName Piece, const FVector& AimCm, double YawDeg)> BuildPiece;
	/** M5: salvage or repair the piece seen from EyeCm along Dir. */
	TFunction<void(ASVCharacter& Body, ESVStructureOp Op, const FVector& EyeCm, const FVector& Dir)> StructureOp;
	/** M5: move the Core this player started moving (StructureOp MoveCore) to AimCm. False (and why) leaves it where it was. */
	TFunction<bool(ASVCharacter& Body, const FVector& AimCm, double YawDeg, FString& OutWhy)> MoveCore;
	/** M5: would this piece (or the Core being moved) fit at AimCm? For the green or red outline. */
	TFunction<bool(ASVCharacter& Body, FName Piece, const FVector& AimCm, double YawDeg, bool bMoveCore, FString& OutWhy)> CheckPlacement;
	/** M5: place an explosive from the inventory where the view meets the world. True if placed (the game mode took the item). */
	TFunction<bool(ASVCharacter& Body, const FSVItemDef& Item, const FVector& EyeCm, const FVector& Dir)> PlaceExplosive;
	/** M5: may this player open this chest (Anchor plots: only the owner)? */
	TFunction<bool(ASVCharacter& Body, AActor& Chest)> CanOpenChest;
	/** M5: a chest's contents changed (for its save). */
	TFunction<void(AActor& Chest)> ChestChanged;
	/** M6: the player took a spare life (GAME_SPEC 6.3). True: a life was added. False (and why): it stays where it was. */
	TFunction<bool(ASVCharacter& Body, FString& OutWhy)> GainLife;
	/** M6.3 Pulse: positions of the Echoes within RadiusCm (every simulation level). */
	TFunction<void(const FVector& At, double RadiusCm, TArray<FVector>& Out)> EchoesNear;
	/** M6.3 Scavenging: one more roll from a fresh loot box's table, added to it. True if anything was added. */
	TFunction<bool(class ASVLootContainer& Box)> ExtraLootRoll;
	/** M6.4: the best crafting station within recipes.json station_reach_m on a plot this player owns. */
	TFunction<ESVStation(const ASVCharacter& Body)> StationNear;
	/** M6.5: litres left at the gas station within vehicles.json station_reach_m of At; negative when there is none. */
	TFunction<double(const FVector& At)> FuelStationLitres;
	/** M6.5: draws up to Litres from that gas station; returns what it gave. */
	TFunction<double(const FVector& At, double Litres)> DrawStationFuel;
	/** M6.5: items left lying on the ground at Feet (a landed drone, a full inventory). */
	TFunction<void(const FVector& Feet, const TArray<FSVItemStack>& Items)> DropItems;
};
