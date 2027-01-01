#pragma once

#include "CoreMinimal.h"
#include "Sound/SoundWaveProcedural.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/Interface.h"
#include "SVCueSubsystem.generated.h"

class AActor;
class AController;
class UAudioComponent;
class UInstancedStaticMeshComponent;
class USceneComponent;
class USoundAttenuation;
class USoundBase;
struct FSVEffectDef;
struct FSVSoundDef;

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class USVCueListener : public UInterface
{
	GENERATED_BODY()
};

/** M6.8: a player controller the server can tell about a cue; its client plays it. */
class SOLARVOIDWORLD_API ISVCueListener
{
	GENERATED_BODY()

public:
	virtual void SVSendCue(FName Cue, const FVector& At) = 0;
};

/** M6.8: plays a generated placeholder sound (SolarVoid::Synth) from a shared buffer, once or looping. */
UCLASS()
class SOLARVOIDWORLD_API USVSynthWave : public USoundWaveProcedural
{
	GENERATED_BODY()

public:
	void InitSynth(TSharedPtr<const TArray<int16>> InPcm, int32 Rate, bool bInLoop);
	virtual int32 OnGeneratePCMAudio(TArray<uint8>& OutAudio, int32 NumSamples) override;

private:
	TSharedPtr<const TArray<int16>> Pcm;
	int32 Cursor = 0;
	bool bLoopPcm = false;
};

/** A subtitle for a sound (GAME_SPEC 13 accessibility): what was heard, where, and when (world seconds). */
struct FSVSubtitle
{
	FString Text;
	FVector At = FVector::ZeroVector;
	double Time = 0.0;
};

/**
 * M6.8 art and audio hookups (GAME_SPEC 12, 13, 13.1). Gameplay code sends or plays cue ids; visuals.json says what each
 * cue sounds and looks like (an asset, or a generated placeholder). The server sends a cue only to players in hearing
 * range; each client plays it, shows its effect and, when subtitles are on, its subtitle. Clients also play cues for what
 * they see in replicated state (an Echo's mind, a collapse, debris), with no network traffic of their own.
 */
UCLASS()
class SOLARVOIDWORLD_API USVCueSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Server: every player whose view is within the cue's hearing range gets it (a listen or standalone host plays it). */
	static void Send(const UObject* WorldContext, FName Cue, const FVector& At);
	/** Server: only this player gets it (PvP turning on is private to the two in the fight). */
	static void SendTo(AController* Controller, FName Cue, const FVector& At);

	/** Client: plays the cue here now (sound, effect, subtitle). Does nothing on a dedicated server. */
	void Play(FName Cue, const FVector& At);
	/** Client: a looping sound carried by Parent (engines). Null on a server or without an audio device. */
	UAudioComponent* StartLoop(FName Sound, USceneComponent* Parent);

	/** Tests: how many times this cue was played here (counted with or without an audio device). */
	int32 TimesPlayed(FName Cue) const { return Played.FindRef(Cue); }
	/** Tests: how many times a loop of this sound was asked for here. */
	int32 LoopsRequested(FName Sound) const { return LoopRequests.FindRef(Sound); }
	/** Tests: sounds that really started on an audio device, and effect shapes shown. */
	int32 GetSoundsStarted() const { return SoundsStarted; }
	int32 GetEffectShapesShown() const { return EffectShapesShown; }
	int32 GetSoundsRefused() const { return SoundsRefused; }
	bool HasAudioDevice() const;
	/** The ambient bed's volume now (after the Fade's dulling). */
	double GetAmbientVolume() const { return AmbientVolumeNow; }
	double GetFadeDepth() const { return FadeDepth; }

	/** Current subtitles, oldest first (expired ones dropped in Tick). */
	const TArray<FSVSubtitle>& GetSubtitles() const { return Subtitles; }
	/** sv.Subtitles (on by default, owner ruling). */
	static bool AreSubtitlesOn();

private:
	bool IsClient() const;
	USoundBase* SoundFor(const FSVSoundDef& Def, bool bForLoop);
	USoundAttenuation* AttenuationFor(const FSVSoundDef& Def);
	TSharedPtr<const TArray<int16>> PcmFor(const FSVSoundDef& Def);
	void ShowEffect(const FSVEffectDef& Def, const FVector& At);
	void TickEffects(double Now);
	void TickAmbient();

	struct FShape
	{
		int32 Slot = INDEX_NONE;
		FVector Start = FVector::ZeroVector;
		FVector Drift = FVector::ZeroVector;
		double Born = 0.0;
	};
	struct FEffectPool
	{
		TWeakObjectPtr<UInstancedStaticMeshComponent> Ism;
		TArray<FShape> Live;
		TArray<int32> Free;
	};

	TMap<FName, TSharedPtr<const TArray<int16>>> PcmCache;
	UPROPERTY(Transient) TMap<FName, TObjectPtr<USoundBase>> AssetCache;
	UPROPERTY(Transient) TMap<FName, TObjectPtr<USoundAttenuation>> Attenuations;
	UPROPERTY(Transient) TObjectPtr<AActor> EffectsActor;
	UPROPERTY(Transient) TObjectPtr<UAudioComponent> Ambient;
	TMap<FName, FEffectPool> Effects;
	/** One-shot generated sounds are stopped when their samples end. */
	TArray<TPair<TWeakObjectPtr<UAudioComponent>, double>> OneShots;
	TMap<FName, double> LastPlayed;
	TMap<FName, int32> Played;
	TMap<FName, int32> LoopRequests;
	TArray<FSVSubtitle> Subtitles;
	int32 SoundsStarted = 0;
	int32 SoundsRefused = 0;
	int32 EffectShapesShown = 0;
	double FadeDepth = 0.0;
	double AmbientVolumeNow = 0.0;
	bool bAmbientTried = false;
};