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
		Item.MaxUses = FSVGameData::IsGlobalValid() ? FSVGameData::Get().MaxUses(Stack) : 0;
		Item.Repairs = uint8(FMath::Clamp(Stack.Repairs, 0, 255));
		Item.Reinforced = uint8(FMath::Clamp(Stack.Reinforced, 0, 255));
		Item.Honed = uint8(FMath::Clamp(Stack.Honed, 0, 255));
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
