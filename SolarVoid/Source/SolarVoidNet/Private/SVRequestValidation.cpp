#include "SVRequestValidation.h"

namespace SolarVoid::Validation
{
	bool IsWithinReach(const FVector& From, const FVector& Target, double MaxDistanceCm)
	{
		return MaxDistanceCm >= 0.0 && FVector::DistSquared(From, Target) <= MaxDistanceCm * MaxDistanceCm;
	}

	bool CanAfford(int64 Available, int64 Cost)
	{
		return Cost >= 0 && Available >= Cost;
	}

	bool IsOwner(const FGuid& Requester, const FGuid& Owner)
	{
		return Requester.IsValid() && Requester == Owner;
	}
}

FSVRateLimiter::FSVRateLimiter(double InRatePerSecond, double InBurst)
	: RatePerSecond(FMath::Max(InRatePerSecond, 0.0))
	, Burst(FMath::Max(InBurst, 1.0))
	, Tokens(FMath::Max(InBurst, 1.0))
{
}

bool FSVRateLimiter::TryConsume(double NowSeconds)
{
	if (LastSeconds >= 0.0 && NowSeconds > LastSeconds)
	{
		Tokens = FMath::Min(Burst, Tokens + (NowSeconds - LastSeconds) * RatePerSecond);
	}
	LastSeconds = FMath::Max(LastSeconds, NowSeconds);

	if (Tokens >= 1.0)
	{
		Tokens -= 1.0;
		return true;
	}
	return false;
}
