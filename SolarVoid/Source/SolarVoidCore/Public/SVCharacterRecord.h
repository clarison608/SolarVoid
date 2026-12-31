#pragma once

#include "CoreMinimal.h"
#include "SVInventory.h"
#include "SVPlayerRules.h"
#include "SVZoneCoord.h"

class FSVGameData;
class FJsonObject;

struct SOLARVOIDCORE_API FSVAbilitySlot
{
	FName Id;
	int32 Rank = 1;
};

/** One living character (GAME_SPEC 6, 7, 11.4). Everything the server saves for it. */
struct SOLARVOIDCORE_API FSVCharacterRecord
{
	FGuid Id;
	FString Name;
	/** The Region it plays in (GAME_SPEC 6.4: a new character chooses one first). */
	FName Region;
	FDateTime CreatedUtc;

	/** 0-99; always shown as lives remaining (GAME_SPEC 6.3). */
	int32 LivesRemaining = 0;
	FSVAttributeSet Attributes;
	FSVVitals Vitals;
	FSVInventory Inventory;
	FSVInventory Bank;
	/** Item id of the weapon in hand (NAME_None = bare hands). */
	FName Equipped;
	TArray<FSVAbilitySlot> Abilities;
	/** Abilities offered for the next free slot, waiting for the player's choice. */
	TArray<FName> AbilityChoices;
	/** M6.3 (GAME_SPEC 7.4). Kept through deaths like attributes; gone at final death. */
	FSVSkillSet Skills;

	/** True while its body is in the world or it logged out alive: the next login wakes it where it was (GAME_SPEC 3.4). */
	bool bPlaced = false;
	FVector Position = FVector::ZeroVector;
	double Yaw = 0.0;
	FZoneCoord Zone;
	int32 ZoneGeneration = 0;
	bool bInAnchor = false;

	/** Played time, real seconds (memorial). */
	double SecondsSurvived = 0.0;
	/** Echo kills by stage, index 0 = stage 1. */
	TArray<int32> KillsByStage;
	int32 Deaths = 0;
	FString LastDeathCause;
	/** alignment.json min..max (owner ruling, M4). Gone with the character at final death. */
	double Alignment = 0.0;
	int32 CitizensKilled = 0;
	int32 PlayersKilled = 0;
	/** Bank and transfer request ids already applied, so a repeated request never moves anything twice (GAME_SPEC 11.4). */
	TArray<FString> AppliedTransfers;

	int32 Level(const FSVGameData& Data) const { return Attributes.Level(Data); }
	TArray<FName> AbilityIds() const;
};

/** What is left of a character after final death (GAME_SPEC 6.5). No gameplay benefit. */
struct SOLARVOIDCORE_API FSVMemorial
{
	FGuid CharacterId;
	FString Name;
	int32 FinalLevel = 0;
	double SecondsSurvived = 0.0;
	TArray<int32> KillsByStage;
	FString Cause;
	FString Place;
	FDateTime DiedUtc;
};

/** One player account: character slots, living characters and memorials (GAME_SPEC 6.6). */
struct SOLARVOIDCORE_API FSVAccount
{
	/** 2 (M4): characters gained alignment, citizens_killed and players_killed. 3 (M6.3): skills and item wear.
	 *  Older saves load with the defaults (no skills, unworn items). */
	static constexpr int32 SaveVersion = 3;

	FString Name;
	/** Buying the game includes one; admins grant more (GAME_SPEC 6.6, M3). */
	int32 CharacterSlots = 1;
	TArray<FSVCharacterRecord> Characters;
	/** A dead character's slot becomes its memorial: slots in use = characters + memorials. */
	TArray<FSVMemorial> Memorials;
	FDateTime CreatedUtc;

	int32 FreeSlots() const { return CharacterSlots - Characters.Num() - Memorials.Num(); }
	int32 IndexOf(const FGuid& Id) const { return Characters.IndexOfByPredicate([&Id](const FSVCharacterRecord& C) { return C.Id == Id; }); }

	TSharedRef<FJsonObject> ToJson() const;
	/** False (with a reason) if the JSON is not a valid account save. */
	bool FromJson(const FJsonObject& Json, const FSVGameData& Data, FString& OutError);
};

enum class ESVDeathKind : uint8
{
	/** Lose one life; carried items drop at the body. */
	Normal,
	/** Lose one life; carried items are destroyed (GAME_SPEC 6.3), also when logging into a reset zone (3.4). */
	Collapse,
};

enum class ESVLoginResult : uint8
{
	/** Not placed in the world: spawn in a Fresh zone. */
	Spawn,
	/** Wakes exactly where it logged out. */
	Wake,
	/** Its zone collapsed or reset since: a collapse death (GAME_SPEC 3.4). */
	CollapseDeath,
};

struct SOLARVOIDCORE_API FSVDeathOutcome
{
	bool bFinal = false;
	int32 LivesBefore = 0;
	int32 LivesAfter = 0;
	/** Normal death: what the body holds. */
	TArray<FSVItemStack> Dropped;
	/** Set on final death. */
	FSVMemorial Memorial;
};

namespace SolarVoid::Characters
{
	/** A new character: 99 lives remaining, starting attributes, full vitals, respawn items (GAME_SPEC 6.3, 6.6). Uses a free slot; false if none. */
	SOLARVOIDCORE_API bool Create(const FSVGameData& Data, FSVAccount& Account, const FString& Name, FName Region, const FGuid& Id, const FDateTime& NowUtc, FSVCharacterRecord*& OutCharacter);

	/**
	 * A death (GAME_SPEC 6.3, 6.5). Lowers lives remaining; dying at 0 remaining is final: the character's attributes, abilities,
	 * inventory and bank are deleted with it and only a memorial stays in its slot. Index becomes invalid after a final death.
	 */
	SOLARVOIDCORE_API FSVDeathOutcome RecordDeath(const FSVGameData& Data, FSVAccount& Account, int32 Index, ESVDeathKind Kind,
		const FString& Cause, const FString& Place, const FDateTime& NowUtc);

	/** What happens at login (GAME_SPEC 3.4). ZoneGeneration/ZoneAlive describe the saved zone now. */
	SOLARVOIDCORE_API ESVLoginResult ResolveLogin(const FSVCharacterRecord& Character, int32 CurrentZoneGeneration, bool bZoneAlive);

	/** After a death: full vitals, basic clothing only, not placed (GAME_SPEC 6.4). Attributes and abilities stay. */
	SOLARVOIDCORE_API void PrepareRespawn(const FSVGameData& Data, FSVCharacterRecord& Character);
}
