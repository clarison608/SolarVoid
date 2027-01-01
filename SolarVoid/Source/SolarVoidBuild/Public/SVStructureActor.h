#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Net/Serialization/FastArraySerializer.h"
#include "SVCombat.h"
#include "SVZoneCoord.h"
#include "SVStructureActor.generated.h"

class ASVStructureActor;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;

DECLARE_LOG_CATEGORY_EXTERN(LogSolarVoidBuild, Log, All);

/** One player-built piece as every machine sees it (GAME_SPEC 9.1). */
USTRUCT()
struct SOLARVOIDBUILD_API FSVPieceRep : public FFastArraySerializerItem
{
	GENERATED_BODY()

	UPROPERTY() int32 Id = 0;
	UPROPERTY() FName Piece;
	UPROPERTY() FVector_NetQuantize10 Location;
	/** Yaw in quarter turns (0..3). */
	UPROPERTY() uint8 Yaw = 0;
	/** Health 0..255 of full. */
	UPROPERTY() uint8 Health = 255;

	/**
	 * Location rounded to 0.1 cm the way FVector_NetQuantize10 sends it, so the server's own shapes sit exactly where every
	 * client's do (without this, a piece within 0.05 cm of a half centimetre hashed differently on the server now and then).
	 */
	FTransform Transform() const
	{
		// Half away from zero, as the engine's WriteQuantizedVector does.
		auto Q = [](double V) { return double(int64(V * 10.0 + FMath::Sign(V) * 0.5)) / 10.0; };
		const FVector Sent(Q(Location.X), Q(Location.Y), Q(Location.Z));
		return FTransform(FRotator(0.0, Yaw * 90.0, 0.0), Sent);
	}

	void PostReplicatedAdd(const struct FSVPieceList& List);
	void PostReplicatedChange(const struct FSVPieceList& List);
	void PreReplicatedRemove(const struct FSVPieceList& List);
};

USTRUCT()
struct SOLARVOIDBUILD_API FSVPieceList : public FFastArraySerializer
{
	GENERATED_BODY()

	UPROPERTY() TArray<FSVPieceRep> Items;
	UPROPERTY(NotReplicated) TObjectPtr<ASVStructureActor> Owner;

	bool NetDeltaSerialize(FNetDeltaSerializeInfo& DeltaParms)
	{
		return FFastArraySerializer::FastArrayDeltaSerialize<FSVPieceRep, FSVPieceList>(Items, DeltaParms, *this);
	}
};

template <>
struct TStructOpsTypeTraits<FSVPieceList> : public TStructOpsTypeTraitsBase2<FSVPieceList>
{
	enum { WithNetDeltaSerializer = true };
};

/** An Anchor plot as clients see it (GAME_SPEC 9.3): who owns it and, while empty, when it expires. */
USTRUCT()
struct SOLARVOIDBUILD_API FSVPlotRep
{
	GENERATED_BODY()

	UPROPERTY() int32 Index = 0;
	UPROPERTY() FString OwnerName;
	/** Server world time when the empty plot is lost; 0 while something stands on it. */
	UPROPERTY() double ExpiresAt = 0.0;
};

/**
 * The pieces players built in one zone, and (in Anchors) its plots. The server owns the rules (USVBuildSubsystem); this
 * actor replicates the result so every machine has the same blocking shapes, and takes hits on them.
 */
UCLASS()
class SOLARVOIDBUILD_API ASVStructureActor : public AActor, public ISVHittable
{
	GENERATED_BODY()

public:
	ASVStructureActor();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void Tick(float DeltaSeconds) override;

	// Server
	void ServerSetCoord(const FZoneCoord& InCoord) { Coord = InCoord; }
	void ServerSetPiece(int32 Id, FName Piece, const FTransform& Transform, double Health01);
	void ServerSetHealth(int32 Id, double Health01);
	void ServerRemovePiece(int32 Id);
	void ServerSetPlots(const TArray<FSVPlotRep>& InPlots);

	FZoneCoord GetCoord() const { return Coord; }
	const TArray<FSVPieceRep>& GetPieces() const { return Pieces.Items; }
	const TArray<FSVPlotRep>& GetPlots() const { return Plots; }
	/** The piece shown by this component instance, or INDEX_NONE. */
	int32 PieceAt(const UPrimitiveComponent* Component, int32 Item) const;
	/** Hash of this actor's blocking shapes (cm-rounded world transforms). */
	uint64 BlockingHash(int32* OutShapes = nullptr) const;

	/** Server: who handles hits on pieces (USVBuildSubsystem). */
	static TFunction<void(ASVStructureActor&, int32, const FSVHit&)> OnPieceHit;

	// ISVHittable
	virtual void SVApplyHit(const FSVHit& Hit) override;
	virtual bool SVIsHittablePart(const UPrimitiveComponent* Component, int32 Item) const override { return PieceAt(Component, Item) != INDEX_NONE; }

	/** Fast array callbacks. */
	void MarkShapesDirty() { bShapesDirty = true; }
	void OnPieceRemoved(const FSVPieceRep& Piece);

private:
	void RebuildShapes();
	UMaterialInstanceDynamic* MaterialFor(FName Visual);

	UPROPERTY(Replicated)
	FZoneCoord Coord;

	UPROPERTY(Replicated)
	FSVPieceList Pieces;

	UPROPERTY(Replicated)
	TArray<FSVPlotRep> Plots;

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> Shapes;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UMaterialInstanceDynamic>> Materials;

	TMap<TPair<const UPrimitiveComponent*, int32>, int32> ShapePieces;
	bool bShapesDirty = false;
};
