#include "SVHUD.h"

#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "SVGameData.h"
#include "SVHudText.h"
#include "SVRegionInfo.h"
#include "SVZoneActor.h"
#include "SVZoneGrid.h"
#include "SVZoneManagerSubsystem.h"

void ASVHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas || !GEngine)
	{
		return;
	}

	TArray<FString> Lines;
	FString Alert;
	Lines.Add(FString::Printf(TEXT("SOLAR VOID  |  %s"), *SolarVoid::HudText::NetRole(GetNetMode())));

	const AGameStateBase* GameState = GetWorld()->GetGameState();
	if (GameState)
	{
		Lines.Add(FString::Printf(TEXT("Players: %d"), GameState->PlayerArray.Num()));
	}
	if (const ASVRegionInfo* Region = ASVRegionInfo::Find(GetWorld()))
	{
		Lines.Add(Region->IsDay() ? TEXT("Day") : TEXT("Night"));
	}

	double Saturation = 1.0;
	const APawn* Pawn = PlayerOwner ? PlayerOwner->GetPawn() : nullptr;
	const bool bZoneWorld = USVZoneManagerSubsystem::IsZoneWorld(GetWorld());
	if (Pawn && FSVGameData::IsGlobalValid())
	{
		const FSVGameData& Data = FSVGameData::Get();
		const FSVZoneGrid Grid = FSVZoneGrid::FromSettings(Data.Server);
		const FZoneCoord Here = Grid.WorldToZone(Pawn->GetActorLocation());
		const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
		const ASVZoneActor* Zone = (bZoneWorld && Zones) ? Zones->FindZoneActor(Here) : nullptr;
		if (Zone)
		{
			const FSVZonePublicState& State = Zone->GetPublicState();
			Lines.Add(SolarVoid::HudText::ZoneStatus(Here, State.ProfileType, State.State, State.DeadZone));
		}
		else
		{
			Lines.Add(SolarVoid::HudText::Zone(Here));
		}

		// Fade: a countdown inside the zone; the colour drains here and, less, next door (GAME_SPEC 3.3).
		if (Zones && GameState && bZoneWorld)
		{
			const double FadeSeconds = Data.Server.FadeMinutes * 60.0 / FMath::Max(Data.Server.TimeScale, 1e-6);
			const FZoneCoord Around[5] = { Here, FZoneCoord(Here.X + 1, Here.Y), FZoneCoord(Here.X - 1, Here.Y), FZoneCoord(Here.X, Here.Y + 1), FZoneCoord(Here.X, Here.Y - 1) };
			for (int32 K = 0; K < 5; ++K)
			{
				const ASVZoneActor* Near = Zones->FindZoneActor(Around[K]);
				if (!Near || Near->GetPublicState().State != EZoneState::Fade)
				{
					continue;
				}
				const double Left = Near->GetPublicState().CollapseAtServerTime - GameState->GetServerWorldTimeSeconds();
				const double Progress = FMath::Clamp(1.0 - Left / FMath::Max(FadeSeconds, 1e-6), 0.0, 1.0);
				const double Drain = Progress * (1.0 - Data.Lighting.FadeMinSaturation) * (K == 0 ? 1.0 : Data.Lighting.FadeNeighbourDrain);
				Saturation = FMath::Min(Saturation, 1.0 - Drain);
				if (K == 0)
				{
					Alert = SolarVoid::HudText::FadeCountdown(Left);
				}
			}
		}
	}
	else if (bZoneWorld)
	{
		Alert = TEXT("Waiting for a safe zone...");
	}
	if (!FSVGameData::IsGlobalValid())
	{
		Lines.Add(TEXT("GAME DATA INVALID - see log"));
	}
	ApplySaturation(Saturation);

	float Y = 20.0f;
	for (const FString& Line : Lines)
	{
		DrawText(Line, FLinearColor(1.0f, 0.85f, 0.6f), 20.0f, Y, GEngine->GetMediumFont());
		Y += 22.0f;
	}
	if (!Alert.IsEmpty())
	{
		float W = 0.0f;
		float H = 0.0f;
		GetTextSize(Alert, W, H, GEngine->GetLargeFont());
		DrawText(Alert, FLinearColor(1.0f, 0.3f, 0.2f), (Canvas->ClipX - W) * 0.5f, Canvas->ClipY * 0.2f, GEngine->GetLargeFont());
	}

	// Centre dot, so first-person aim is readable.
	DrawRect(FLinearColor::White, Canvas->ClipX * 0.5f - 2.0f, Canvas->ClipY * 0.5f - 2.0f, 4.0f, 4.0f);
}

void ASVHUD::ApplySaturation(double Saturation)
{
	if (!ColourDrain)
	{
		if (Saturation >= 1.0)
		{
			return;
		}
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		ColourDrain = GetWorld()->SpawnActor<APostProcessVolume>(Params);
		ColourDrain->bUnbound = true;
		ColourDrain->Priority = 100.0f;
		ColourDrain->Settings.bOverride_ColorSaturation = true;
	}
	const float S = float(Saturation);
	ColourDrain->Settings.ColorSaturation = FVector4(S, S, S, 1.0f);
	ColourDrain->BlendWeight = Saturation < 1.0 ? 1.0f : 0.0f;
}
