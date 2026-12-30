#pragma once

#include "CoreMinimal.h"

class FSVGameData;
class FJsonObject;

/** A group of players (GAME_SPEC 10: up to group_max_players). Members are player keys; the first is the leader. */
struct SOLARVOIDCORE_API FSVGroup
{
	int32 Id = 0;
	TArray<FString> Members;

	const FString& Leader() const { return Members[0]; }
};

struct SOLARVOIDCORE_API FSVGroupInvite
{
	FString From;
	FString To;
	double SecondsLeft = 0.0;
};

/** A shared map marker: one per player, seen by their group (GAME_SPEC 10). Not saved: it lasts marker_seconds. */
struct SOLARVOIDCORE_API FSVGroupMarker
{
	FString Owner;
	FVector Location = FVector::ZeroVector;
	double SecondsLeft = 0.0;
};

enum class ESVGroupResult : uint8
{
	Ok,
	NotFound,
	Self,
	AlreadyGrouped,
	Full,
	NotLeader,
	NoInvite,
};

/** Groups, invites and markers on one server. Pure rules: the game mode drives it and saves the groups. */
class SOLARVOIDCORE_API FSVGroupState
{
public:
	static constexpr int32 SaveVersion = 1;

	/** From invites To. From need not be in a group yet (accepting makes one). To must not be in a group. */
	ESVGroupResult Invite(const FSVGameData& Data, const FString& From, const FString& To);
	/** To accepts the newest live invite from From. */
	ESVGroupResult Accept(const FSVGameData& Data, const FString& To, const FString& From);
	/** Leave the group. The next member leads if the leader leaves; a group of one is disbanded. */
	ESVGroupResult Leave(const FString& Key);
	/** Only the leader may remove a member. */
	ESVGroupResult Kick(const FString& Leader, const FString& Member);

	/** Invites and markers expire. */
	void Tick(double DeltaSeconds);
	/** Place (or move) this player's marker. */
	void PlaceMarker(const FSVGameData& Data, const FString& Owner, const FVector& Location);

	const FSVGroup* GroupOf(const FString& Key) const;
	bool SameGroup(const FString& A, const FString& B) const;
	/** Live invites to this player, newest last. */
	TArray<FSVGroupInvite> InvitesTo(const FString& Key) const;
	/** Markers this player sees: their own and their group's. */
	TArray<FSVGroupMarker> MarkersFor(const FString& Key) const;
	const TArray<FSVGroup>& GetGroups() const { return Groups; }

	TSharedRef<FJsonObject> ToJson() const;
	bool FromJson(const FJsonObject& Json, FString& OutError);

	static const TCHAR* ResultText(ESVGroupResult Result);

private:
	FSVGroup* GroupOfMutable(const FString& Key);
	void RemoveMarker(const FString& Owner);

	TArray<FSVGroup> Groups;
	TArray<FSVGroupInvite> Invites;
	TArray<FSVGroupMarker> Markers;
	int32 NextId = 1;
};
