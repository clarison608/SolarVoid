#pragma once

#include "CoreMinimal.h"
#include "SVGameMode.h"
#include "SolarVoidGameMode.generated.h"

/** The game mode used by every map (set in DefaultEngine.ini). Adds the HUD to the Net module's rules. */
UCLASS()
class SOLARVOID_API ASolarVoidGameMode : public ASVGameMode
{
	GENERATED_BODY()

public:
	ASolarVoidGameMode();
};
