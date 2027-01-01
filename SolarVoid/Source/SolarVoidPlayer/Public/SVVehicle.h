#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SVCombat.h"
#include "SVInventory.h"
#include "SVVehicleRules.h"
#include "SVVehicle.generated.h"

class ASVCharacter;
class UBoxComponent;
class UMaterialInstanceDynamic;
class UStaticMeshComponent;
class UTextRenderComponent;

/** Where the server has the vehicle (replicated; the driver's own client runs ahead of it). */
USTRUCT()
struct FSVVehicleNetMove
{
	GENERATED_BODY()

	UPROPERTY() FVector_NetQuantize10 Location = FVector::ZeroVector;
	UPROPERTY() float Yaw = 0.0f;
	UPROPERTY() float Pitch = 0.0f;
	UPROPERTY() float Roll = 0.0f;
	/** Forward m/s (negative backwards). */
	UPROPERTY() float Speed = 0.0f;
};

/**
 * M6.5: a car or motorbike (GAME_SPEC 8; owner rulings in docs/DECISIONS.md). Our own arcade driving: the driver's client
 * moves the vehicle every frame (ground traces for its wheels, a swept hull for walls and bodies) and sends where it got
 * to; the server checks each move (no faster than the vehicle can go, never through walls, no speed without fuel), uses
 * fuel, makes noise, applies crash and run-over damage, and corrects the driver when a move is refused. Everyone else
 * sees the server's position, smoothed.
 * Seats: 0 drives. Riders are attached to the hull. A vehicle that shields_riders takes the hits meant for them.
 * At 0 health it is a wreck: everyone inside is thrown out, and it cannot be driven again.
 */
UCLASS()
class SOLARVOIDPLAYER_API ASVVehicle : public AActor, public ISVHittable
{
	GENERATED_BODY()

public:
	ASVVehicle();

	/** Set by the game mode: one noise system (GAME_SPEC 5.4). */
	static TFunction<void(const FVector& Location, double RadiusCm, AActor* Instigator)> OnNoise;
	/** Set by the game mode: may Driver's vehicle hurt Victim (PvP rules; vehicles never start a fight, GAME_SPEC 10.1)? */
	static TFunction<bool(ASVCharacter& Driver, ASVCharacter& Victim)> CanRunOver;

	/** Server: what it is and its state (spawned fresh or from a save). */
	void ServerInit(FName InType, double InHealth, double InFuel, int32 InPlates, bool bInWrecked, const TArray<FSVItemStack>& InTrunk);

	FName GetTypeId() const { return TypeId; }
	const FSVVehicleTypeDef* GetType() const;
	double GetHealth() const { return Health; }
	double GetFuel() const { return Fuel; }
	int32 GetPlates() const { return Plates; }
	bool IsWrecked() const { return bWrecked; }
	/** Forward speed in m/s as this machine sees it. */
	double GetSpeed() const { return bLocalDrive ? Local.Speed : NetMove.Speed; }
	int32 GetTrunkCount() const { return TrunkCount; }
	FString GetDisplayName() const;

	int32 NumSeats() const;
	ASVCharacter* GetOccupant(int32 Seat) const { return Occupants.IsValidIndex(Seat) ? Occupants[Seat].Get() : nullptr; }
	int32 SeatOf(const ASVCharacter* Who) const;
	int32 FreeSeat() const;
	ASVCharacter* GetDriver() const { return GetOccupant(0); }
	/** M6.8 (tests): this client runs the engine loop. */
	bool IsEngineSounding() const { return bEngineSounding; }
	/** Half the hull size in cm. */
	FVector GetHalfExtent() const;

	// Server: seats, fuel, plates, repairs, trunk.
	bool ServerSeat(ASVCharacter& Who, int32 Seat);
	/** Takes Who out (beside their seat, or wherever there is room). Damage > 0: thrown out (a wreck). */
	void ServerUnseat(ASVCharacter& Who, double Damage = 0.0, const FString& Cause = FString());
	void ServerAddFuel(double Litres);
	void ServerSetFuel(double Litres);
	void ServerSetPlates(int32 InPlates);
	void ServerSetHealth(double InHealth);
	/** Damage straight to health (crashes, run-overs, admin). */
	void ServerTakeDamage(double Amount, const FString& Cause);
	TArray<FSVItemStack>& GetTrunk() { return Trunk; }
	void TrunkChanged();

	/** Driver's client: what the driver asks for this frame (WASD, Space). */
	void SetLocalInput(const FSVDriveInput& Input) { LocalInput = Input; }

	// ISVHittable
	virtual void SVApplyHit(const FSVHit& Hit) override;
	virtual bool SVIsAlive() const override { return !bWrecked; }

	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void BeginPlay() override;

	/** Server stats for logs and tests. */
	int32 GetMovesAccepted() const { return MovesAccepted; }
	int32 GetMovesRefused() const { return MovesRefused; }

protected:
	UFUNCTION(Server, Unreliable)
	void ServerDriveMove(FVector_NetQuantize10 Location, float Yaw, float Pitch, float Roll, float Speed);

	UFUNCTION(Client, Reliable)
	void ClientCorrect(FVector_NetQuantize10 Location, float Yaw, float Speed);

	UFUNCTION()
	void OnRep_Look();
	UFUNCTION()
	void OnRep_Occupants();

	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UBoxComponent> Hull;
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UStaticMeshComponent> Body;
	UPROPERTY(VisibleAnywhere, Category = "SolarVoid")
	TObjectPtr<UTextRenderComponent> Label;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Material;

	UPROPERTY(ReplicatedUsing = OnRep_Look) FName TypeId;
	UPROPERTY(ReplicatedUsing = OnRep_Look) float Health = 0.0f;
	UPROPERTY(Replicated) float Fuel = 0.0f;
	UPROPERTY(ReplicatedUsing = OnRep_Look) uint8 Plates = 0;
	UPROPERTY(ReplicatedUsing = OnRep_Look) bool bWrecked = false;
	UPROPERTY(Replicated) uint8 TrunkCount = 0;
	UPROPERTY(ReplicatedUsing = OnRep_Occupants) TArray<TObjectPtr<ASVCharacter>> Occupants;
	UPROPERTY(Replicated) FSVVehicleNetMove NetMove;

	/** M6.8: the engine loop on this client while someone drives. */
	void TickEngineSound(const FSVVehicleTypeDef& Type);
	UPROPERTY(Transient) TObjectPtr<class UAudioComponent> EngineAudio;
	bool bEngineSounding = false;

private:
	/** The driver's own client simulation. */
	struct FState
	{
		FVector Location = FVector::ZeroVector;
		double Yaw = 0.0;
		double Pitch = 0.0;
		double Roll = 0.0;
		double Speed = 0.0;
		double VZ = 0.0;
	};
	void ApplyLook();
	void ApplyHull();
	FRotator RotationOf(const FState& S) const { return FRotator(S.Pitch, S.Yaw, S.Roll); }
	FState StateFromNet() const;
	/** One step of driving in the world (driver's client). */
	void Simulate(FState& S, const FSVDriveInput& Input, double Dt) const;
	/** Ground height under each wheel; false where there is none within reach. */
	bool GroundAt(const FVector& At, double& OutZ, double StepUpCm = 120.0) const;
	/** The server's check that a move does not pass through a wall (the driver's client runs it too). */
	bool WallBetween(const FVector& From, const FVector& To, double Yaw, FHitResult& OutHit) const;
	void CollectIgnored(struct FCollisionQueryParams& Params) const;
	void ServerAccept(const FState& S, double Elapsed);
	void ServerRam(const FState& S);
	void Wreck(const FString& Cause);
	FVector ExitSpot(int32 Seat) const;
	void UpdateDrivenRate();

	FName LookType;
	TArray<FSVItemStack> Trunk;
	FSVDriveInput LocalInput;
	FState Local;
	bool bLocalDrive = false;
	double SendAccumulator = 0.0;
	/** Others' smoothing. */
	bool bRenderInit = false;
	/** Server. */
	double LastMoveAt = -1.0;
	double MoveBudgetS = 0.0;
	double NextNoiseAt = 0.0;
	TMap<TWeakObjectPtr<AActor>, double> RammedAt;
	int32 MovesAccepted = 0;
	int32 MovesRefused = 0;
};
