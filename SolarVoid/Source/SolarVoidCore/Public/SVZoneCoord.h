#pragma once

#include "CoreMinimal.h"
#include "SVZoneCoord.generated.h"

/** Integer address of one zone in the world grid (GAME_SPEC 3.1). */
USTRUCT(BlueprintType)
struct SOLARVOIDCORE_API FZoneCoord
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone")
	int32 X = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Zone")
	int32 Y = 0;

	FZoneCoord() = default;
	FZoneCoord(int32 InX, int32 InY) : X(InX), Y(InY) {}

	bool operator==(const FZoneCoord& Other) const { return X == Other.X && Y == Other.Y; }
	bool operator!=(const FZoneCoord& Other) const { return !(*this == Other); }

	friend uint32 GetTypeHash(const FZoneCoord& Coord)
	{
		return HashCombine(::GetTypeHash(Coord.X), ::GetTypeHash(Coord.Y));
	}

	FString ToString() const { return FString::Printf(TEXT("(%d, %d)"), X, Y); }
};
