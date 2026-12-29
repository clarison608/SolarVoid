#include "SVHUD.h"

#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "SVGameData.h"
#include "SVHudText.h"
#include "SVZoneGrid.h"

void ASVHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas || !GEngine)
	{
		return;
	}

	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("SOLAR VOID  |  %s"), *SolarVoid::HudText::NetRole(GetNetMode())));

	if (const AGameStateBase* GameState = GetWorld()->GetGameState())
	{
		Lines.Add(FString::Printf(TEXT("Players: %d"), GameState->PlayerArray.Num()));
	}
	const APawn* Pawn = PlayerOwner ? PlayerOwner->GetPawn() : nullptr;
	if (Pawn && FSVGameData::IsGlobalValid())
	{
		const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(FSVGameData::Get().Server);
		Lines.Add(SolarVoid::HudText::Zone(Grid.WorldToZone(Pawn->GetActorLocation())));
	}
	if (!FSVGameData::IsGlobalValid())
	{
		Lines.Add(TEXT("GAME DATA INVALID - see log"));
	}

	float Y = 20.0f;
	for (const FString& Line : Lines)
	{
		DrawText(Line, FLinearColor(1.0f, 0.85f, 0.6f), 20.0f, Y, GEngine->GetMediumFont());
		Y += 22.0f;
	}

	// Centre dot, so first-person aim is readable.
	DrawRect(FLinearColor::White, Canvas->ClipX * 0.5f - 2.0f, Canvas->ClipY * 0.5f - 2.0f, 4.0f, 4.0f);
}
