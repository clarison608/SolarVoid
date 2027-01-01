#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVZoneCoord.h"
#include "SVBorderSubsystem.generated.h"

class ASVLifeCharacter;
class IHttpRouter;
struct FSVHit;

/**
 * M7.4 region borders (docs/DECISIONS.md M7.4, owner ruling "our own ghosts"). On a region server started with
 * -SVRegion=<a regions.json entry>:
 * - a border link (HTTP on localhost, regions.json link_port) receives the neighbours' snapshots and requests;
 * - border_hz times a second it sends each neighbour a snapshot of its own zones along their border: zone states and the
 *   bodies in them (Echoes, people, animals, players);
 * - it shows the neighbours' snapshots as ghosts: ghost zones (USVZoneManagerSubsystem) and ghost bodies
 *   (ASVLifeCharacter in ghost mode), moved smoothly towards each new snapshot and removed when they leave it or the
 *   neighbour goes quiet;
 * - a hit on a ghost Echo, person or animal is sent to the owner, which applies it to the real one.
 * Nothing here runs on a lone Region (no -SVRegion=, or no regions.json).
 */
UCLASS()
class SOLARVOIDNET_API USVBorderSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(USVBorderSubsystem, STATGROUP_Tickables); }

	bool IsRunning() const { return bRunning; }
	int32 NumGhostBodies() const { return Bodies.Num(); }
	/** Snapshots received from each neighbour (by Region name), for tests and logs. */
	const TMap<FName, int32>& GetSnapshotsReceived() const { return Received; }

private:
	struct FGhostBody
	{
		TWeakObjectPtr<ASVLifeCharacter> Actor;
		FName Region;
		FVector Target = FVector::ZeroVector;
		FRotator TargetRotation = FRotator::ZeroRotator;
		FVector Velocity = FVector::ZeroVector;
		double SeenAt = 0.0;
	};
	struct FNeighbour
	{
		int32 Index = INDEX_NONE;
		FName Name;
		FString LinkUrl;
		TArray<FZoneCoord> Sent;
		bool bInFlight = false;
		double LastHeardAt = -1.0e9;
		bool bWarnedQuiet = false;
		/** Its world-service server id and game address (from its snapshots; handoffs go there). */
		FString ServerId;
		FString GameAddress;
	};
	void CheckHandoffs();
	double NextHandoffCheckAt = 0.0;

	void StartLink();
	void SendSnapshots();
	FString BuildSnapshot(const FNeighbour& To) const;
	void ApplySnapshot(const FString& Text);
	void MoveGhosts(float DeltaTime);
	void DropQuietNeighbours(double Now);
	void RemoveGhostsOf(FName Region, const TSet<FString>* Keep);
	void SendGhostHit(ASVLifeCharacter& Ghost, const FSVHit& Hit);
	void ApplyRemoteHit(const FString& Text);
	double WallNow() const;

	bool bRunning = false;
	int32 SelfIndex = INDEX_NONE;
	FName SelfName;
	double ZoneSizeM = 256.0;
	double Interval = 0.1;
	double NextSendAt = 0.0;
	int32 Sequence = 0;
	TArray<FNeighbour> Neighbours;
	/** Ghost bodies by key ("<region>/l<record>" or "<region>/p<character key>"). */
	TMap<FString, FGhostBody> Bodies;
	TMap<FName, int32> Received;
	TSharedPtr<IHttpRouter> Router;
	TArray<TSharedPtr<const struct FHttpRouteHandleInternal>> RouteHandles;
	double NextStatsAt = 0.0;
	int32 HitsSent = 0;
	int32 HitsApplied = 0;
};
