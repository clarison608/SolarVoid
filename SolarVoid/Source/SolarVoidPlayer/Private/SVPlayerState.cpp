#include "SVPlayerState.h"

#include "Net/UnrealNetwork.h"
#include "SVGameData.h"

TArray<FSVNetItem> FSVNetItem::From(const FSVInventory& Inventory)
{
	TArray<FSVNetItem> Out;
	Out.Reserve(Inventory.Stacks.Num());
	for (const FSVItemStack& Stack : Inventory.Stacks)
	{
		FSVNetItem& Item = Out.AddDefaulted_GetRef();
		Item.Item = Stack.Item;
		Item.Count = Stack.Count;
		Item.Loaded = Stack.Loaded;
		Item.Wear = Stack.Wear;
		Item.MaxUses = FSVGameData::IsGlobalValid() ? FSVGameData::Get().MaxUses(Stack.Item) : 0;
	}
	return Out;
}

void ASVPlayerState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ASVPlayerState, LivesRemaining);
	DOREPLIFETIME(ASVPlayerState, Level);
	DOREPLIFETIME(ASVPlayerState, CharacterName);
	DOREPLIFETIME(ASVPlayerState, AccountName);
	DOREPLIFETIME(ASVPlayerState, bNoCharacter);
	DOREPLIFETIME_CONDITION(ASVPlayerState, RespawnWaitSeconds, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVPlayerState, LastDeath, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ASVPlayerState, LastDeathAt, COND_OwnerOnly);
}
