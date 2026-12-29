#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "SVHUD.generated.h"

/** Development HUD: connection, zone state, Fade countdown and colour drain, player count. Final HUD elements arrive with their milestones (GAME_SPEC 13). */
UCLASS()
class SOLARVOIDUI_API ASVHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	/** Fade colour drain on this client only (1 = full colour). */
	void ApplySaturation(double Saturation);

	UPROPERTY(Transient)
	TObjectPtr<class APostProcessVolume> ColourDrain;
};
