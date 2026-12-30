#pragma once

#include "CoreMinimal.h"

/**
 * Server-side checks for client requests (GAME_SPEC 10): distance, rate, cost and ownership.
 * Every server RPC that changes game state must pass these before acting. Lives in Core so every gameplay module can use it.
 */
namespace SolarVoid::Validation
{
	/** True if Target is within MaxDistanceCm of From (inclusive). */
	SOLARVOIDCORE_API bool IsWithinReach(const FVector& From, const FVector& Target, double MaxDistanceCm);

	/** True if the requester can afford the cost. */
	SOLARVOIDCORE_API bool CanAfford(int64 Available, int64 Cost);

	/** True if the requester owns the object. Invalid ids never match. */
	SOLARVOIDCORE_API bool IsOwner(const FGuid& Requester, const FGuid& Owner);
}

/**
 * A weapon's fire rate on the server. Each attack books the next one Interval later; an attack may arrive up to Jitter
 * seconds early (network bunching), but early attacks push the schedule on, so the long-run rate never exceeds 1 / Interval.
 */
struct SOLARVOIDCORE_API FSVAttackClock
{
	double NextAt = -1.0e9;

	bool TryAttack(double NowSeconds, double IntervalSeconds, double JitterSeconds)
	{
		if (NowSeconds < NextAt - JitterSeconds)
		{
			return false;
		}
		NextAt = FMath::Max(NextAt, NowSeconds) + IntervalSeconds;
		return true;
	}
};

/** Token-bucket rate limit for one kind of request from one client. */
class SOLARVOIDCORE_API FSVRateLimiter
{
public:
	/** Allows bursts of up to Burst requests, refilling at RatePerSecond. */
	FSVRateLimiter(double InRatePerSecond, double InBurst);

	/** Spends one token if available. NowSeconds must not go backwards. */
	bool TryConsume(double NowSeconds);

private:
	double RatePerSecond;
	double Burst;
	double Tokens;
	double LastSeconds = -1.0;
};
