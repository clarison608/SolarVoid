// M6.6: survivors and townspeople as the players meet them: talk, barter, joining, recruits' orders and training, and the
// world side of their gathering (loot boxes) and deaths (their items on the ground). Owner rulings in docs/DECISIONS.md.
#include "Engine/World.h"
#include "EngineUtils.h"
#include "SVBuildSubsystem.h"
#include "SVCharacter.h"
#include "SVGameData.h"
#include "SVGameMode.h"
#include "SVLifeCharacter.h"
#include "SVLifeSubsystem.h"
#include "SVLootContainer.h"
#include "SVLootSubsystem.h"
#include "SVSurvivorRules.h"
#include "SolarVoidNetLog.h"

namespace
{
	bool Gatherable(const ASVLootContainer& Box)
	{
		// Survivors take from loot boxes and from items lying about; never from chests, banks or bodies.
		return !Box.IsEmpty() && (Box.GetObjectKind() == TEXT("loot_box") || Box.GetObjectKind() == TEXT("loose_items"));
	}

	ASVLootContainer* NearestBox(UWorld* World, const FVector& At, double RadiusCm)
	{
		ASVLootContainer* Best = nullptr;
		double BestD = RadiusCm;
		for (TActorIterator<ASVLootContainer> It(World); It; ++It)
		{
			const double D = FVector::Dist2D(It->GetActorLocation(), At);
			if (D <= BestD && Gatherable(**It) && FMath::Abs(It->GetActorLocation().Z - At.Z) < 400.0)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}

	TArray<FSVItemStack> ToStacks(const TArray<FSVNetItem>& Items)
	{
		TArray<FSVItemStack> Out;
		for (const FSVNetItem& I : Items)
		{
			FSVItemStack S;
			S.Item = I.Item;
			S.Count = I.Count;
			Out.Add(S);
		}
		return Out;
	}

	FString ItemList(const TArray<FSVItemStack>& Items)
	{
		FString Out;
		for (const FSVItemStack& S : Items)
		{
			Out += FString::Printf(TEXT("%s%d %s"), Out.IsEmpty() ? TEXT("") : TEXT(", "), S.Count, *S.Item.ToString());
		}
		return Out.IsEmpty() ? FString(TEXT("nothing")) : Out;
	}
}

void ASVGameMode::BindSurvivors()
{
	UWorld* World = GetWorld();
	USVLifeSubsystem* Life = World ? World->GetSubsystem<USVLifeSubsystem>() : nullptr;
	TWeakObjectPtr<ASVGameMode> WeakThis(this);
	if (Life)
	{
		TWeakObjectPtr<UWorld> WeakWorld(World);
		Life->FindLootBox = [WeakWorld](const FVector& At, double RadiusCm, FVector& OutBox)
		{
			const ASVLootContainer* Box = WeakWorld.IsValid() ? NearestBox(WeakWorld.Get(), At, RadiusCm) : nullptr;
			if (Box)
			{
				OutBox = Box->GetActorLocation();
			}
			return Box != nullptr;
		};
		Life->TakeLootBox = [WeakWorld](const FVector& At, double ReachCm, FSVInventory& Into, int32 Slots, double Kg)
		{
			ASVLootContainer* Box = WeakWorld.IsValid() ? NearestBox(WeakWorld.Get(), At, ReachCm) : nullptr;
			if (!Box)
			{
				return 0;
			}
			const int32 Moved = FSVInventory::MoveAll(FSVGameData::Get(), Box->GetContents(), Into, Slots, Kg);
			Box->ServerContentsChanged();
			return Moved;
		};
		Life->PlayerKeyOf = [](const APawn& Pawn)
		{
			const ASVCharacter* Body = Cast<ASVCharacter>(&Pawn);
			return Body ? Body->GetPlayerKey() : FString();
		};
		Life->DropItemsAt = [WeakWorld](const FVector& Feet, const TArray<FSVItemStack>& Items)
		{
			if (USVLootSubsystem* Loot = WeakWorld.IsValid() ? WeakWorld->GetSubsystem<USVLootSubsystem>() : nullptr)
			{
				Loot->DropLooseItems(Feet, Items);
			}
		};
	}
	if (Services)
	{
		Services->Talk = [WeakThis](ASVCharacter& Body, AActor& Person, const FSVTalkRequest& Request, FSVTalkView& Out)
		{
			if (ASVGameMode* Self = WeakThis.Get())
			{
				Self->HandleTalk(Body, Person, Request, Out);
			}
		};
	}
}

void ASVGameMode::HandleTalk(ASVCharacter& Body, AActor& Person, const FSVTalkRequest& Request, FSVTalkView& Out)
{
	const FSVGameData& Data = FSVGameData::Get();
	const FSVSurvivorData& S = Data.Survivors;
	USVLifeSubsystem* Life = GetWorld()->GetSubsystem<USVLifeSubsystem>();
	const ASVLifeCharacter* Actor = Cast<ASVLifeCharacter>(&Person);
	FSVLifeRecord* R = Life && Actor ? Life->FindPerson(Actor->GetRecordId()) : nullptr;
	Out = FSVTalkView();
	if (!R)
	{
		return; // gone: the panel closes
	}
	if (!R->bResists && R->Exposure >= Data.Echoes.People.NearTurningAt)
	{
		Out.bOpen = false;
		Body.ClientNotice(FString::Printf(TEXT("%s stares through you and says nothing"), *R->Name));
		return;
	}
	const FString& Key = Body.GetPlayerKey();
	const bool bMine = R->IsRecruit() && R->Owner == Key;
	const double Now = Life->Now();
	R->TalkUntil = Now + 15.0; // they stand still while being talked to
	FString Message;
	bool bTraded = false;
	auto Log = [&](const FString& What)
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVSurvivors: %s (%s) and %s (%llu): %s"), *Body.GetCharacterName(), *Key, *R->Name, R->Id, *What);
	};

	switch (Request.Op)
	{
	case ESVTalkOp::Open:
	case ESVTalkOp::Close:
		break;
	case ESVTalkOp::Join:
	{
		if (R->IsRecruit())
		{
			Message = bMine ? FString(TEXT("They are already with you")) : FString::Printf(TEXT("They are with %s"), *R->OwnerName);
			break;
		}
		if (!R->bResists)
		{
			// [ASSUMPTION] only survivors (who resist the sun) join: anyone else would turn at the base.
			Message = TEXT("\"I would not last out there. I am staying put.\"");
			break;
		}
		const FString AskKey = FString::Printf(TEXT("%llu|%s"), R->Id, *Key);
		if (const double* Asked = JoinAskedAt.Find(AskKey); Asked && Now < *Asked + S.AskAgainS)
		{
			Message = FString::Printf(TEXT("\"I said no. Ask me again later.\" (%.0f s)"), *Asked + S.AskAgainS - Now);
			break;
		}
		const double Chance = SolarVoid::Survivors::JoinChance(S, Body.GetServerAlignment());
		const double Roll = FMath::FRand();
		if (Roll < Chance)
		{
			R->Owner = Key;
			R->OwnerName = Body.GetCharacterName();
			R->RecruitMode = ESVRecruitMode::Follow;
			R->bHasLoot = false;
			JoinAskedAt.Remove(AskKey);
			Message = TEXT("\"All right. I am with you.\"");
			Life->RefreshLook(R->Id);
		}
		else
		{
			JoinAskedAt.Add(AskKey, Now);
			Message = TEXT("\"No. I do not trust you.\"");
		}
		Log(FString::Printf(TEXT("asked to join at alignment %.0f: chance %.2f roll %.2f -> %s"), Body.GetServerAlignment(), Chance, Roll, Roll < Chance ? TEXT("joined") : TEXT("refused")));
		break;
	}
	case ESVTalkOp::Trade:
	{
		const TArray<FSVItemStack> Given = ToStacks(Request.Give);
		const TArray<FSVItemStack> Taken = ToStacks(Request.Take);
		FSVInventory& Inventory = Body.GetServerInventory();
		for (const FSVItemStack& G : Given)
		{
			if (Inventory.Count(G.Item) < G.Count)
			{
				Message = FString::Printf(TEXT("You do not have %d %s"), G.Count, *G.Item.ToString());
				break;
			}
		}
		if (!Message.IsEmpty())
		{
			break;
		}
		const FSVTradeCheck Check = SolarVoid::Survivors::CheckTrade(Data, R->Pack, Given, Taken, bMine);
		if (!Check.bAccept)
		{
			Message = Check.Why;
			Log(FString::Printf(TEXT("trade refused (give %s, take %s): %s"), *ItemList(Given), *ItemList(Taken), *Check.Why));
			break;
		}
		// Both sides as one step: on copies first, so nothing moves unless everything fits (GAME_SPEC 11.4).
		FSVInventory Player = Inventory;
		FSVInventory Theirs;
		Theirs.Stacks = R->Pack;
		const int32 PlayerSlots = Data.Player.Slots;
		const double PlayerKg = Body.ServerCarryKg();
		bool bFits = true;
		for (const FSVItemStack& G : Given)
		{
			bFits &= FSVInventory::Move(Data, Player, Theirs, G.Item, G.Count, S.PackSlots, S.PackKg) == G.Count;
		}
		if (!bFits)
		{
			Message = TEXT("They cannot carry that much");
			break;
		}
		for (const FSVItemStack& T : Taken)
		{
			bFits &= FSVInventory::Move(Data, Theirs, Player, T.Item, T.Count, PlayerSlots, PlayerKg) == T.Count;
		}
		if (!bFits)
		{
			Message = TEXT("You cannot carry that much");
			break;
		}
		Inventory = Player;
		R->Pack = Theirs.Stacks;
		bTraded = true;
		Message = bMine ? FString(TEXT("Done.")) : FString::Printf(TEXT("\"Deal.\" (%.0f for %.0f)"), Check.Give, Check.Take);
		Log(FString::Printf(TEXT("traded: gave %s, took %s (value %.0f for %.0f)%s"), *ItemList(Given), *ItemList(Taken), Check.Give, Check.Take, bMine ? TEXT(", own recruit") : TEXT("")));
		break;
	}
	case ESVTalkOp::Follow:
	case ESVTalkOp::GoHome:
	case ESVTalkOp::Dismiss:
	case ESVTalkOp::Train:
	{
		if (!bMine)
		{
			Message = TEXT("They do not take orders from you");
			break;
		}
		if (Request.Op == ESVTalkOp::Follow)
		{
			R->RecruitMode = ESVRecruitMode::Follow;
			Message = TEXT("\"Lead the way.\"");
			Log(TEXT("follows"));
		}
		else if (Request.Op == ESVTalkOp::GoHome)
		{
			const USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
			FVector Home;
			if (!Build || !Build->HomeOf(Key, Home))
			{
				Message = TEXT("You have no plot for them to go to");
				break;
			}
			R->RecruitMode = ESVRecruitMode::Home;
			R->HomeBase = Home;
			Message = TEXT("\"I will head to your place and keep watch.\"");
			Log(FString::Printf(TEXT("goes home to %s"), *(Home / 100.0).ToCompactString()));
		}
		else if (Request.Op == ESVTalkOp::Dismiss)
		{
			R->RecruitMode = ESVRecruitMode::None;
			R->Owner.Reset();
			R->OwnerName.Reset();
			R->HomeSpot = R->Position;
			Message = TEXT("\"Good luck out there.\"");
			Log(TEXT("dismissed"));
		}
		else
		{
			int32& Points = Request.Stat == TEXT("health") ? R->HealthPoints : R->DamagePoints;
			int32 Cost = 0;
			FSVInventory& Inventory = Body.GetServerInventory();
			const FString Why = SolarVoid::Survivors::CheckTraining(S, Request.Stat, Points, Inventory.Count(Data.Items.CatalystItem), Cost);
			if (!Why.IsEmpty())
			{
				Message = Why;
				break;
			}
			Inventory.Remove(Data.Items.CatalystItem, Cost);
			const double MaxBefore = SolarVoid::Survivors::MaxHealth(Data, R->HealthPoints);
			Points += 1;
			if (Request.Stat == TEXT("health") && R->Health > 0.0f)
			{
				R->Health = float(R->Health + SolarVoid::Survivors::MaxHealth(Data, R->HealthPoints) - MaxBefore);
			}
			const FSVTrainingDef* Def = S.FindTraining(Request.Stat);
			Message = FString::Printf(TEXT("%s raised to %d (%d Catalyst)"), Def ? *Def->Name : *Request.Stat.ToString(), Points, Cost);
			Log(FString::Printf(TEXT("trained %s to %d for %d Catalyst"), *Request.Stat.ToString(), Points, Cost));
		}
		Life->RefreshLook(R->Id);
		break;
	}
	}

	Out.bOpen = true;
	Out.RecordId = int64(R->Id);
	Out.Name = R->Name;
	Out.bSurvivor = R->bResists;
	Out.Relation = !R->IsRecruit() ? 0 : R->Owner == Key ? 1 : 2; // after this request (a join or a dismissal changes it)
	Out.OwnerName = R->OwnerName;
	Out.Mode = uint8(R->RecruitMode);
	Out.Home = R->HomeBase;
	Out.MaxHealth = float(SolarVoid::Survivors::MaxHealth(Data, R->HealthPoints));
	Out.Health = R->Health > 0.0f ? R->Health : Out.MaxHealth;
	Out.HealthPoints = R->HealthPoints;
	Out.DamagePoints = R->DamagePoints;
	Out.JoinChance = R->bResists && !R->IsRecruit() ? float(SolarVoid::Survivors::JoinChance(S, Body.GetServerAlignment())) : -1.0f;
	for (const FSVItemStack& Stack : R->Pack)
	{
		FSVNetItem Item;
		Item.Item = Stack.Item;
		Item.Count = Stack.Count;
		Item.Loaded = Stack.Loaded;
		Out.Pack.Add(Item);
	}
	Out.Message = Message;
	Out.bTraded = bTraded;
}

FString ASVGameMode::AdminMakeSurvivor(const FString& Target, double ForwardM, bool bSurvivor, const FString& Items, double StillS)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVLifeSubsystem* Life = GetWorld()->GetSubsystem<USVLifeSubsystem>();
	if (!Body || !Life)
	{
		return Body ? FString(TEXT("No life subsystem")) : Error;
	}
	// Items: item[:count],item[:count] (a weapon comes loaded).
	const FSVGameData& Data = FSVGameData::Get();
	TArray<FSVItemStack> Pack;
	TArray<FString> Parts;
	Items.ParseIntoArray(Parts, TEXT(","));
	for (const FString& Part : Parts)
	{
		FString Id = Part, Count = TEXT("1");
		Part.Split(TEXT(":"), &Id, &Count);
		const FSVItemDef* Def = Data.Items.Find(FName(*Id));
		if (!Def || Id.Equals(TEXT("none"), ESearchCase::IgnoreCase))
		{
			continue;
		}
		FSVInventory Temp;
		Temp.Stacks = Pack;
		const FSVWeaponDef* Weapon = Def->Kind == ESVItemKind::Weapon ? Data.Weapons.Find(Def->Weapon) : nullptr;
		Temp.Add(Data, Def->Id, FMath::Max(1, FCString::Atoi(*Count)), -1, -1.0, Weapon ? Weapon->Magazine : 0);
		Pack = Temp.Stacks;
	}
	const double Half = Data.Player.CapsuleHalfHeightCm;
	const FVector Feet = Body->GetActorLocation() - FVector(0.0, 0.0, Half) + FRotator(0.0, Body->GetActorRotation().Yaw, 0.0).Vector() * ForwardM * 100.0;
	uint64 Id = 0;
	const FString Made = Life->DebugMakeSurvivor(Feet, Pack, bSurvivor, Id);
	if (FSVLifeRecord* R = Life->FindPerson(Id))
	{
		R->TalkUntil = Life->Now() + StillS;
	}
	return FString::Printf(TEXT("SVSurvivors: %s id=%llu"), *Made, Id);
}

FString ASVGameMode::AdminSurvivorInfo(const FString& Target)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	const USVLifeSubsystem* Life = GetWorld()->GetSubsystem<USVLifeSubsystem>();
	if (!Body || !Life)
	{
		return Body ? FString(TEXT("No life subsystem")) : Error;
	}
	// The player's recruits, then people within 30 m.
	const FVector Feet = Body->GetActorLocation() - FVector(0.0, 0.0, FSVGameData::Get().Player.CapsuleHalfHeightCm);
	TArray<uint64> Ids;
	Life->GetSim().ForEach([&](int32, const FSVLifeRecord& R)
	{
		if (R.Kind == ESVLifeKind::Person && (R.Owner == Body->GetPlayerKey() || FVector::Dist2D(R.Position, Feet) < 3000.0))
		{
			Ids.Add(R.Id);
		}
	});
	const FSVLifeStats& LifeStats = Life->GetSim().GetStats();
	FString Out = FString::Printf(TEXT("SVSurvivors info: gathered=%d hits=%d kills=%d settled=%d fought_back=%d people=%d"), LifeStats.ItemsGathered, LifeStats.SurvivorHits,
		LifeStats.SurvivorKills, LifeStats.SettledFights, LifeStats.FoughtBack, Ids.Num());
	for (const uint64 Id : Ids)
	{
		Out += TEXT("\n  ") + Life->DebugPersonInfo(Id, Feet);
	}
	return Out;
}
