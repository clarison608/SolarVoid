// M6.6: talking to people (E on a person): trade, ask to join, and orders and training for the player's own recruits.
// The client only asks; the server checks reach and the game mode decides everything (GAME_SPEC 11.4).
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "SVCharacter.h"
#include "SVCombat.h"
#include "SVGameData.h"
#include "SVPlayerRules.h"
#include "SolarVoidPlayerLog.h"

double ASVCharacter::ServerCarryKg() const
{
	return SolarVoid::PlayerRules::CarryKg(FSVGameData::Get(), Attributes);
}

void ASVCharacter::RequestTalk(const FSVTalkRequest& Request, AActor* Person)
{
	if (Person)
	{
		TalkActor = Person;
	}
	if (TalkActor.IsValid())
	{
		ServerTalk(TalkActor.Get(), Request);
	}
}

void ASVCharacter::CloseTalk()
{
	if (TalkView.bOpen && TalkActor.IsValid())
	{
		FSVTalkRequest Close;
		Close.Op = ESVTalkOp::Close;
		ServerTalk(TalkActor.Get(), Close);
	}
	TalkView = FSVTalkView();
	TalkActor.Reset();
}

bool ASVCharacter::InTalkReach(const AActor& Person) const
{
	const FSVGameData& Data = FSVGameData::Get();
	return FVector::Dist2D(Person.GetActorLocation(), GetActorLocation()) <= Data.Survivors.TalkReachM * 100.0 + Data.Player.CapsuleRadiusCm + 60.0
		&& FMath::Abs(Person.GetActorLocation().Z - GetActorLocation().Z) < 250.0;
}

void ASVCharacter::ServerTalk_Implementation(AActor* Person, const FSVTalkRequest& Request)
{
	if (!ConsumeRequest())
	{
		return;
	}
	const ISVHittable* Talker = Cast<ISVHittable>(Person);
	if (!IsValid(Person) || !Talker || Talker->SVTalkName().IsEmpty())
	{
		Refuse(TEXT("tried to talk to something that is not a person"));
		ClientTalk(FSVTalkView());
		return;
	}
	if (Request.Op == ESVTalkOp::Close)
	{
		ServerTalkActor.Reset();
		return;
	}
	if (bDead || SeatVehicle || ActiveDrone)
	{
		ClientTalk(FSVTalkView());
		return;
	}
	if (!InTalkReach(*Person))
	{
		Refuse(FString::Printf(TEXT("tried to talk to %s from too far away"), *Talker->SVTalkName()));
		ServerTalkActor.Reset();
		ClientTalk(FSVTalkView());
		return;
	}
	auto BadItems = [](const TArray<FSVNetItem>& List)
	{
		return List.Num() > 32 || List.ContainsByPredicate([](const FSVNetItem& I) { return I.Count <= 0 || I.Count > 999 || !FSVGameData::Get().Items.Find(I.Item); });
	};
	if (BadItems(Request.Give) || BadItems(Request.Take))
	{
		Refuse(TEXT("sent a trade with bad items"));
		return;
	}
	FSVTalkView View;
	if (Services && Services->Talk)
	{
		Services->Talk(*this, *Person, Request, View);
	}
	ServerTalkActor = View.bOpen ? Person : nullptr;
	PublishInventory();
	ClientTalk(View);
}

TArray<FSVTalkRow> ASVCharacter::GetTalkRows() const
{
	TArray<FSVTalkRow> Rows;
	if (!TalkView.bOpen || !FSVGameData::IsGlobalValid())
	{
		return Rows;
	}
	const FSVSurvivorData& S = FSVGameData::Get().Survivors;
	auto AddRows = [&](const TArray<FSVNetItem>& Items, bool bTheirs, const TMap<FName, int32>& Offer)
	{
		const int32 First = Rows.Num();
		for (const FSVNetItem& I : Items)
		{
			FSVTalkRow* Row = nullptr;
			for (int32 K = First; K < Rows.Num(); ++K)
			{
				Row = Rows[K].Item == I.Item ? &Rows[K] : Row;
			}
			if (!Row)
			{
				Row = &Rows.AddDefaulted_GetRef();
				Row->bTheirs = bTheirs;
				Row->Item = I.Item;
				const int32* Value = S.Values.Find(I.Item);
				Row->Value = Value ? *Value : 0;
			}
			Row->Have += I.Count;
		}
		for (int32 K = First; K < Rows.Num(); ++K)
		{
			const int32* N = Offer.Find(Rows[K].Item);
			Rows[K].Offered = N ? FMath::Min(*N, Rows[K].Have) : 0;
		}
	};
	AddRows(TalkView.Pack, true, OfferTake);
	AddRows(NetInventory, false, OfferGive);
	return Rows;
}

void ASVCharacter::MoveTalkCursor(int32 Step)
{
	const int32 Num = GetTalkRows().Num();
	TalkCursor = Num > 0 ? (TalkCursor - Step + Num * 4) % Num : 0; // wheel up moves up the list
}

void ASVCharacter::AddToOffer()
{
	const TArray<FSVTalkRow> Rows = GetTalkRows();
	if (!Rows.IsValidIndex(TalkCursor))
	{
		return;
	}
	const FSVTalkRow& Row = Rows[TalkCursor];
	int32& N = (Row.bTheirs ? OfferTake : OfferGive).FindOrAdd(Row.Item);
	N = Row.Offered >= Row.Have ? 0 : Row.Offered + 1; // past what is carried, back to none
}

void ASVCharacter::SendOffer()
{
	FSVTalkRequest Request;
	Request.Op = ESVTalkOp::Trade;
	for (const FSVTalkRow& Row : GetTalkRows())
	{
		if (Row.Offered > 0)
		{
			FSVNetItem Item;
			Item.Item = Row.Item;
			Item.Count = Row.Offered;
			(Row.bTheirs ? Request.Take : Request.Give).Add(Item);
		}
	}
	RequestTalk(Request);
}

void ASVCharacter::ClientTalk_Implementation(const FSVTalkView& View)
{
	if (View.bTraded || !View.bOpen || View.RecordId != TalkView.RecordId)
	{
		ClearOffer();
	}
	TalkView = View;
	if (!View.bOpen)
	{
		TalkActor.Reset();
	}
	if (!View.Message.IsEmpty())
	{
		UE_LOG(LogSolarVoidPlayer, Log, TEXT("SVTalk: %s: %s"), *View.Name, *View.Message);
	}
}

void ASVCharacter::CheckTalkReach()
{
	if (!ServerTalkActor.IsValid() && !ServerTalkActor.IsExplicitlyNull())
	{
		ServerTalkActor.Reset();
		ClientTalk(FSVTalkView()); // the person is gone (eaten, turned, zone gone)
		return;
	}
	if (AActor* Person = ServerTalkActor.Get(); Person && (!InTalkReach(*Person) || bDead || SeatVehicle))
	{
		ServerTalkActor.Reset();
		ClientTalk(FSVTalkView());
	}
}
