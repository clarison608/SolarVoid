#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "SVHUD.generated.h"

class ASVCharacter;
class ASVPlayerController;
class ASVPlayerState;

/**
 * Development HUD (GAME_SPEC 13): connection, zone state, Fade countdown and colour drain; from M3 the survival stats,
 * lives remaining, level, noise, weapon and ammo, abilities, interaction prompt, bank and character screens, death report,
 * respawn wait and logout warning. Drawn with the canvas; the final HUD replaces it.
 */
UCLASS()
class SOLARVOIDUI_API ASVHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	/** Fade colour drain on this client only (1 = full colour). */
	void ApplySaturation(double Saturation);
	/** M6.5: the body's health last frame, and until when to warn that it is being hurt while the drone flies. */
	float LastBodyHealth = 0.0f;
	double BodyHurtUntil = 0.0;

	void DrawCharacter(const ASVCharacter& Body, const ASVPlayerController* PC, double ServerNow, TArray<FString>& OutAlerts);
	/** M4: PvP banner and flags, group panel, invites and markers. */
	void DrawSocial(const ASVCharacter& Body, double ServerNow);
	void DrawTalk(const ASVCharacter& Body);
	void DrawBar(float X, float Y, float W, const FString& Label, double Value, double Max, const FLinearColor& Colour);
	/** A dark box with lines of text; returns its height. */
	float DrawPanel(const TArray<FString>& Lines, float X, float Y, const FLinearColor& Colour, bool bCentre = false);
	FString ItemName(FName Item) const;

	UPROPERTY(Transient)
	TObjectPtr<class APostProcessVolume> ColourDrain;
};
