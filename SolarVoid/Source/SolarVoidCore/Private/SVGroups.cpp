#include "SVGroups.h"

#include "Dom/JsonObject.h"
#include "SVGameData.h"

const TCHAR* FSVGroupState::ResultText(ESVGroupResult Result)
{
	switch (Result)
	{
	case ESVGroupResult::Ok: return TEXT("ok");
	case ESVGroupResult::NotFound: return TEXT("no such player online");
	case ESVGroupResult::Self: return TEXT("that is you");
	case ESVGroupResult::AlreadyGrouped: return TEXT("already in a group");
	case ESVGroupResult::Full: return TEXT("the group is full");
	case ESVGroupResult::NotLeader: return TEXT("only the group leader can do that");
	case ESVGroupResult::NoInvite: return TEXT("no invite from that player");
	}
	return TEXT("?");
}

FSVGroup* FSVGroupState::GroupOfMutable(const FString& Key)
{
	return Groups.FindByPredicate([&](const FSVGroup& G) { return G.Members.Contains(Key); });
}

const FSVGroup* FSVGroupState::GroupOf(const FString& Key) const
{
	return Groups.FindByPredicate([&](const FSVGroup& G) { return G.Members.Contains(Key); });
}

bool FSVGroupState::SameGroup(const FString& A, const FString& B) const
{
	const FSVGroup* G = GroupOf(A);
	return G && G->Members.Contains(B);
}

ESVGroupResult FSVGroupState::Invite(const FSVGameData& Data, const FString& From, const FString& To)
{
	if (From == To)
	{
		return ESVGroupResult::Self;
	}
	if (GroupOf(To))
	{
		return ESVGroupResult::AlreadyGrouped;
	}
	if (const FSVGroup* G = GroupOf(From))
	{
		if (G->Leader() != From)
		{
			return ESVGroupResult::NotLeader;
		}
		if (G->Members.Num() >= Data.Server.GroupMaxPlayers)
		{
			return ESVGroupResult::Full;
		}
	}
	Invites.RemoveAll([&](const FSVGroupInvite& I) { return I.From == From && I.To == To; });
	FSVGroupInvite& I = Invites.AddDefaulted_GetRef();
	I.From = From;
	I.To = To;
	I.SecondsLeft = Data.Server.GroupInviteSeconds;
	return ESVGroupResult::Ok;
}

ESVGroupResult FSVGroupState::Accept(const FSVGameData& Data, const FString& To, const FString& From)
{
	const int32 Index = Invites.IndexOfByPredicate([&](const FSVGroupInvite& I) { return I.From == From && I.To == To; });
	if (Index == INDEX_NONE)
	{
		return ESVGroupResult::NoInvite;
	}
	if (GroupOf(To))
	{
		return ESVGroupResult::AlreadyGrouped;
	}
	FSVGroup* G = GroupOfMutable(From);
	if (G && G->Members.Num() >= Data.Server.GroupMaxPlayers)
	{
		return ESVGroupResult::Full;
	}
	if (G && G->Leader() != From)
	{
		// The inviter lost the lead since: the invite no longer stands.
		Invites.RemoveAt(Index);
		return ESVGroupResult::NoInvite;
	}
	if (!G)
	{
		G = &Groups.AddDefaulted_GetRef();
		G->Id = NextId++;
		G->Members.Add(From);
	}
	G->Members.Add(To);
	// Joining a group cancels every other invite to this player.
	Invites.RemoveAll([&](const FSVGroupInvite& I) { return I.To == To; });
	return ESVGroupResult::Ok;
}

ESVGroupResult FSVGroupState::Leave(const FString& Key)
{
	FSVGroup* G = GroupOfMutable(Key);
	if (!G)
	{
		return ESVGroupResult::NotFound;
	}
	G->Members.Remove(Key);
	RemoveMarker(Key);
	if (G->Members.Num() <= 1)
	{
		const int32 Id = G->Id;
		Groups.RemoveAll([Id](const FSVGroup& Other) { return Other.Id == Id; });
	}
	return ESVGroupResult::Ok;
}

ESVGroupResult FSVGroupState::Kick(const FString& Leader, const FString& Member)
{
	const FSVGroup* G = GroupOf(Leader);
	if (!G || !G->Members.Contains(Member))
	{
		return ESVGroupResult::NotFound;
	}
	if (G->Leader() != Leader)
	{
		return ESVGroupResult::NotLeader;
	}
	if (Leader == Member)
	{
		return ESVGroupResult::Self;
	}
	return Leave(Member);
}

void FSVGroupState::Tick(double DeltaSeconds)
{
	for (int32 I = Invites.Num() - 1; I >= 0; --I)
	{
		Invites[I].SecondsLeft -= DeltaSeconds;
		if (Invites[I].SecondsLeft <= 0.0)
		{
			Invites.RemoveAt(I);
		}
	}
	for (int32 I = Markers.Num() - 1; I >= 0; --I)
	{
		Markers[I].SecondsLeft -= DeltaSeconds;
		if (Markers[I].SecondsLeft <= 0.0)
		{
			Markers.RemoveAt(I);
		}
	}
}

void FSVGroupState::RemoveMarker(const FString& Owner)
{
	Markers.RemoveAll([&](const FSVGroupMarker& M) { return M.Owner == Owner; });
}

void FSVGroupState::PlaceMarker(const FSVGameData& Data, const FString& Owner, const FVector& Location)
{
	RemoveMarker(Owner);
	FSVGroupMarker& M = Markers.AddDefaulted_GetRef();
	M.Owner = Owner;
	M.Location = Location;
	M.SecondsLeft = Data.Server.MarkerSeconds;
}

TArray<FSVGroupInvite> FSVGroupState::InvitesTo(const FString& Key) const
{
	return Invites.FilterByPredicate([&](const FSVGroupInvite& I) { return I.To == Key; });
}

TArray<FSVGroupMarker> FSVGroupState::MarkersFor(const FString& Key) const
{
	const FSVGroup* G = GroupOf(Key);
	return Markers.FilterByPredicate([&](const FSVGroupMarker& M) { return M.Owner == Key || (G && G->Members.Contains(M.Owner)); });
}

TSharedRef<FJsonObject> FSVGroupState::ToJson() const
{
	TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
	O->SetNumberField(TEXT("version"), SaveVersion);
	O->SetNumberField(TEXT("next_id"), NextId);
	TArray<TSharedPtr<FJsonValue>> List;
	for (const FSVGroup& G : Groups)
	{
		TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetNumberField(TEXT("id"), G.Id);
		TArray<TSharedPtr<FJsonValue>> Members;
		for (const FString& M : G.Members)
		{
			Members.Add(MakeShared<FJsonValueString>(M));
		}
		J->SetArrayField(TEXT("members"), Members);
		List.Add(MakeShared<FJsonValueObject>(J));
	}
	O->SetArrayField(TEXT("groups"), List);
	return O;
}

bool FSVGroupState::FromJson(const FJsonObject& Json, FString& OutError)
{
	*this = FSVGroupState();
	double Version = 0.0;
	if (!Json.TryGetNumberField(TEXT("version"), Version) || int32(Version) < 1 || int32(Version) > SaveVersion)
	{
		OutError = FString::Printf(TEXT("unsupported group save version %g"), Version);
		return false;
	}
	NextId = FMath::Max(1, int32(Json.GetNumberField(TEXT("next_id"))));
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (Json.TryGetArrayField(TEXT("groups"), List))
	{
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject>* J = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Members = nullptr;
			if (!V.IsValid() || !V->TryGetObject(J) || !(*J)->TryGetArrayField(TEXT("members"), Members))
			{
				OutError = TEXT("groups: bad entry");
				return false;
			}
			FSVGroup G;
			G.Id = int32((*J)->GetNumberField(TEXT("id")));
			for (const TSharedPtr<FJsonValue>& M : *Members)
			{
				const FString Key = M->AsString();
				if (!Key.IsEmpty() && !GroupOf(Key) && !G.Members.Contains(Key))
				{
					G.Members.Add(Key);
				}
			}
			if (G.Members.Num() >= 2)
			{
				NextId = FMath::Max(NextId, G.Id + 1);
				Groups.Add(G);
			}
		}
	}
	return true;
}
