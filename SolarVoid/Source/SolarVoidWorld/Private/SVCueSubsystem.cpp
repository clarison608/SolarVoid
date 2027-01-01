#include "SVCueSubsystem.h"

#include "Components/AudioComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Sound/SoundAttenuation.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "SVGameData.h"
#include "SVZoneManagerSubsystem.h"
#include "SVSynth.h"
#include "SolarVoidWorldLog.h"

namespace
{
	constexpr double CmPerM = 100.0;

	TAutoConsoleVariable<int32> CVarSubtitles(TEXT("sv.Subtitles"), 1,
		TEXT("Sound subtitles on the HUD (GAME_SPEC 13 accessibility): 1 on (default), 0 off."), ECVF_Default);

	/** How far away a cue is sent: its sound's range, or 50 m for an effect alone, plus a margin for movement. */
	double HearingRangeCm(const FSVGameData& Data, const FSVCueDef& Cue)
	{
		const FSVSoundDef* Sound = Data.FindSound(Cue.Sound);
		return ((Sound ? Sound->RadiusM : 50.0) + 10.0) * CmPerM;
	}
}

void USVSynthWave::InitSynth(TSharedPtr<const TArray<int16>> InPcm, int32 Rate, bool bInLoop)
{
	Pcm = MoveTemp(InPcm);
	bLoopPcm = bInLoop;
	Cursor = 0;
	SetSampleRate(uint32(Rate));
	NumChannels = 1;
	SoundGroup = SOUNDGROUP_Default;
	bLooping = bInLoop;
	Duration = bInLoop ? INDEFINITELY_LOOPING_DURATION : float(Pcm.IsValid() ? double(Pcm->Num()) / Rate : 0.0);
	bCanProcessAsync = true;
}

int32 USVSynthWave::OnGeneratePCMAudio(TArray<uint8>& OutAudio, int32 NumSamples)
{
	// Audio render thread: Pcm is immutable and only this wave moves Cursor.
	if (!Pcm.IsValid() || Pcm->Num() == 0 || (!bLoopPcm && Cursor >= Pcm->Num()))
	{
		return 0;
	}
	OutAudio.SetNumUninitialized(NumSamples * int32(sizeof(int16)));
	int16* Dest = reinterpret_cast<int16*>(OutAudio.GetData());
	int32 Written = 0;
	while (Written < NumSamples)
	{
		if (Cursor >= Pcm->Num())
		{
			if (!bLoopPcm)
			{
				break;
			}
			Cursor = 0;
		}
		const int32 Take = FMath::Min(NumSamples - Written, Pcm->Num() - Cursor);
		FMemory::Memcpy(Dest + Written, Pcm->GetData() + Cursor, Take * sizeof(int16));
		Written += Take;
		Cursor += Take;
	}
	return Written;
}

bool USVCueSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

void USVCueSubsystem::Deinitialize()
{
	if (Ambient)
	{
		Ambient->Stop();
	}
	if (EffectsActor)
	{
		EffectsActor->Destroy();
	}
	Super::Deinitialize();
}

TStatId USVCueSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USVCueSubsystem, STATGROUP_Tickables);
}

bool USVCueSubsystem::AreSubtitlesOn()
{
	return CVarSubtitles.GetValueOnGameThread() != 0;
}

bool USVCueSubsystem::IsClient() const
{
	const UWorld* World = GetWorld();
	return World && World->GetNetMode() != NM_DedicatedServer;
}

bool USVCueSubsystem::HasAudioDevice() const
{
	const UWorld* World = GetWorld();
	return World && World->GetAudioDeviceRaw() != nullptr;
}

void USVCueSubsystem::Send(const UObject* WorldContext, FName Cue, const FVector& At)
{
	UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	if (!World || World->GetNetMode() == NM_Client || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVCueDef* Def = Data.FindCue(Cue);
	if (!Def)
	{
		UE_LOG(LogSolarVoidWorld, Warning, TEXT("SVCue: no cue '%s' in visuals.json"), *Cue.ToString());
		return;
	}
	const double Range = HearingRangeCm(Data, *Def);
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* PC = It->Get();
		ISVCueListener* Listener = Cast<ISVCueListener>(PC);
		if (!Listener)
		{
			continue;
		}
		FVector Eyes;
		FRotator Unused;
		PC->GetPlayerViewPoint(Eyes, Unused);
		if (FVector::DistSquared(Eyes, At) <= FMath::Square(Range))
		{
			Listener->SVSendCue(Cue, At);
		}
	}
}

void USVCueSubsystem::SendTo(AController* Controller, FName Cue, const FVector& At)
{
	if (ISVCueListener* Listener = Cast<ISVCueListener>(Controller))
	{
		Listener->SVSendCue(Cue, At);
	}
}

TSharedPtr<const TArray<int16>> USVCueSubsystem::PcmFor(const FSVSoundDef& Def)
{
	if (const TSharedPtr<const TArray<int16>>* Found = PcmCache.Find(Def.Id))
	{
		return *Found;
	}
	TSharedRef<TArray<int16>> Pcm = MakeShared<TArray<int16>>();
	SolarVoid::Synth::Render(Def, FSVGameData::Get().Audio.SampleRate, *Pcm);
	PcmCache.Add(Def.Id, Pcm);
	return Pcm;
}

USoundBase* USVCueSubsystem::SoundFor(const FSVSoundDef& Def, bool bForLoop)
{
	if (!Def.Asset.IsEmpty())
	{
		// The artist's sound (GAME_SPEC 13.1: replacing a placeholder needs no code change).
		if (TObjectPtr<USoundBase>* Found = AssetCache.Find(Def.Id))
		{
			return *Found;
		}
		USoundBase* Loaded = LoadObject<USoundBase>(nullptr, *Def.Asset);
		if (!Loaded)
		{
			UE_LOG(LogSolarVoidWorld, Warning, TEXT("SVCue: sound '%s': cannot load '%s'; using the generated placeholder"), *Def.Id.ToString(), *Def.Asset);
		}
		else
		{
			AssetCache.Add(Def.Id, Loaded);
			return Loaded;
		}
	}
	// A generated wave plays its buffer once through, so each play gets its own (the samples are shared).
	USVSynthWave* Wave = NewObject<USVSynthWave>(this);
	Wave->InitSynth(PcmFor(Def), FSVGameData::Get().Audio.SampleRate, bForLoop && Def.bLoop);
	return Wave;
}

USoundAttenuation* USVCueSubsystem::AttenuationFor(const FSVSoundDef& Def)
{
	if (TObjectPtr<USoundAttenuation>* Found = Attenuations.Find(Def.Id))
	{
		return *Found;
	}
	USoundAttenuation* A = NewObject<USoundAttenuation>(this);
	A->Attenuation.bAttenuate = true;
	A->Attenuation.bSpatialize = true;
	A->Attenuation.AttenuationShape = EAttenuationShape::Sphere;
	A->Attenuation.AttenuationShapeExtents = FVector(FMath::Min(200.0, Def.RadiusM * CmPerM * 0.1), 0.0, 0.0);
	A->Attenuation.FalloffDistance = float(Def.RadiusM * CmPerM);
	Attenuations.Add(Def.Id, A);
	return A;
}

void USVCueSubsystem::Play(FName Cue, const FVector& At)
{
	if (!IsClient() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const FSVCueDef* Def = Data.FindCue(Cue);
	if (!Def)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	// Out of earshot: not played, counted or subtitled (a subtitle must only say what the player could hear).
	const FSVSoundDef* Sound = Data.FindSound(Def->Sound);
	if (Sound)
	{
		if (APlayerController* Local = GetWorld()->GetFirstPlayerController(); Local && Local->IsLocalController())
		{
			FVector Ear;
			FRotator Unused;
			Local->GetPlayerViewPoint(Ear, Unused);
			if (FVector::DistSquared(Ear, At) > FMath::Square(Sound->RadiusM * CmPerM))
			{
				return;
			}
		}
	}
	if (Def->MinGapS > 0.0)
	{
		if (const double* Last = LastPlayed.Find(Cue); Last && Now - *Last < Def->MinGapS)
		{
			return;
		}
	}
	LastPlayed.Add(Cue, Now);
	Played.FindOrAdd(Cue) += 1;
	UE_LOG(LogSolarVoidWorld, Verbose, TEXT("SVCue: %s at %s"), *Cue.ToString(), *At.ToCompactString());

	if (!Def->Subtitle.IsEmpty() && AreSubtitlesOn())
	{
		Subtitles.Add({ Def->Subtitle, At, Now });
		while (Subtitles.Num() > FMath::Max(1, Data.Audio.MaxSubtitles))
		{
			Subtitles.RemoveAt(0);
		}
	}
	if (Sound && HasAudioDevice())
	{
		if (UAudioComponent* Audio = UGameplayStatics::SpawnSoundAtLocation(this, SoundFor(*Sound, false), At, FRotator::ZeroRotator, 1.0f, 1.0f, 0.0f, AttenuationFor(*Sound)))
		{
			SoundsStarted += 1;
			if (Sound->Asset.IsEmpty())
			{
				OneShots.Emplace(Audio, Now + Sound->DurationS + 0.1);
			}
		}
		else
		{
			SoundsRefused += 1;
			UE_LOG(LogSolarVoidWorld, Log, TEXT("SVCue: %s: the audio device did not start sound '%s' (%s)"), *Cue.ToString(), *Sound->Id.ToString(), *At.ToCompactString());
		}
	}
	if (const FSVEffectDef* Effect = Data.FindEffect(Def->Effect))
	{
		ShowEffect(*Effect, At);
	}
}

UAudioComponent* USVCueSubsystem::StartLoop(FName SoundId, USceneComponent* Parent)
{
	if (!IsClient() || !FSVGameData::IsGlobalValid())
	{
		return nullptr;
	}
	LoopRequests.FindOrAdd(SoundId) += 1;
	const FSVSoundDef* Sound = FSVGameData::Get().FindSound(SoundId);
	if (!Sound || !HasAudioDevice())
	{
		return nullptr;
	}
	UAudioComponent* Audio = Parent
		? UGameplayStatics::SpawnSoundAttached(SoundFor(*Sound, true), Parent, NAME_None, FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::KeepRelativeOffset, true, 1.0f, 1.0f, 0.0f, AttenuationFor(*Sound), nullptr, false)
		: UGameplayStatics::CreateSound2D(this, SoundFor(*Sound, true), 1.0f, 1.0f, 0.0f, nullptr, false, false);
	if (Audio)
	{
		if (!Parent)
		{
			Audio->Play();
		}
		SoundsStarted += 1;
	}
	return Audio;
}

void USVCueSubsystem::ShowEffect(const FSVEffectDef& Def, const FVector& At)
{
	UWorld* World = GetWorld();
	if (!EffectsActor)
	{
		FActorSpawnParameters Params;
		Params.Name = MakeUniqueObjectName(World, AActor::StaticClass(), TEXT("SVEffects"));
		Params.ObjectFlags |= RF_Transient;
		EffectsActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		if (!EffectsActor)
		{
			return;
		}
		USceneComponent* Root = NewObject<USceneComponent>(EffectsActor, TEXT("Root"));
		EffectsActor->SetRootComponent(Root);
		Root->RegisterComponent();
	}
	FEffectPool& Pool = Effects.FindOrAdd(Def.Id);
	UInstancedStaticMeshComponent* Ism = Pool.Ism.Get();
	if (!Ism)
	{
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *Def.Mesh);
		if (!Mesh)
		{
			UE_LOG(LogSolarVoidWorld, Warning, TEXT("SVCue: effect '%s': cannot load mesh '%s'"), *Def.Id.ToString(), *Def.Mesh);
			return;
		}
		Ism = NewObject<UInstancedStaticMeshComponent>(EffectsActor, *FString::Printf(TEXT("Effect_%s"), *Def.Id.ToString()));
		Ism->SetStaticMesh(Mesh);
		Ism->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Ism->SetCastShadow(false);
		Ism->SetMobility(EComponentMobility::Movable);
		if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, *Def.Material))
		{
			UMaterialInstanceDynamic* Tinted = UMaterialInstanceDynamic::Create(Base, Ism);
			Tinted->SetVectorParameterValue(TEXT("Color"), Def.Color);
			Ism->SetMaterial(0, Tinted);
		}
		Ism->SetupAttachment(EffectsActor->GetRootComponent());
		Ism->RegisterComponent();
		Pool.Ism = Ism;
	}
	const double Now = World->GetTimeSeconds();
	FRandomStream Rng(GetTypeHash(At) ^ uint32(Played.Num()) ^ uint32(EffectShapesShown));
	const double Scale = Def.SizeM; // basic shapes are 1 m across
	for (int32 I = 0; I < Def.Count; ++I)
	{
		FShape Shape;
		Shape.Start = At + Rng.GetUnitVector() * Rng.FRandRange(0.0, Def.SpreadM * CmPerM);
		Shape.Drift = FVector(Rng.FRandRange(-0.3, 0.3), Rng.FRandRange(-0.3, 0.3), 1.0) * Def.RiseMps * CmPerM;
		Shape.Born = Now;
		const FTransform T(FRotator(Rng.FRandRange(0.0, 360.0), Rng.FRandRange(0.0, 360.0), 0.0), Shape.Start, FVector(Scale));
		if (Pool.Free.Num() > 0)
		{
			Shape.Slot = Pool.Free.Pop(EAllowShrinking::No);
			Ism->UpdateInstanceTransform(Shape.Slot, T, true, false, true);
		}
		else
		{
			Shape.Slot = Ism->AddInstance(T, true);
		}
		Pool.Live.Add(Shape);
		EffectShapesShown += 1;
	}
	Ism->MarkRenderStateDirty();
}

void USVCueSubsystem::TickEffects(double Now)
{
	const FSVGameData& Data = FSVGameData::Get();
	for (TPair<FName, FEffectPool>& It : Effects)
	{
		FEffectPool& Pool = It.Value;
		UInstancedStaticMeshComponent* Ism = Pool.Ism.Get();
		const FSVEffectDef* Def = Data.FindEffect(It.Key);
		if (!Ism || !Def || Pool.Live.Num() == 0)
		{
			continue;
		}
		for (int32 K = Pool.Live.Num() - 1; K >= 0; --K)
		{
			const FShape& S = Pool.Live[K];
			const double Age = Now - S.Born;
			FTransform T;
			Ism->GetInstanceTransform(S.Slot, T, true);
			if (Age >= Def->DurationS)
			{
				// Parked out of sight, kept for the next burst (removing instances costs more than moving them).
				T.SetScale3D(FVector::ZeroVector);
				T.SetLocation(FVector(0.0, 0.0, -1.0e6));
				Pool.Free.Add(S.Slot);
				Pool.Live.RemoveAtSwap(K, EAllowShrinking::No);
			}
			else
			{
				T.SetLocation(S.Start + S.Drift * Age);
				T.SetScale3D(FVector(FMath::Lerp(Def->SizeM, Def->EndSizeM, Age / Def->DurationS)));
			}
			Ism->UpdateInstanceTransform(S.Slot, T, true, false, true);
		}
		Ism->MarkRenderStateDirty();
	}
}

void USVCueSubsystem::TickAmbient()
{
	const FSVAudioData& A = FSVGameData::Get().Audio;
	// The same depth the HUD drains colour by (GAME_SPEC 13: colour drains, ambient sound dulls).
	const APlayerController* Local = GetWorld()->GetFirstPlayerController();
	const APawn* Pawn = Local ? Local->GetPawn() : nullptr;
	const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	const AGameStateBase* GameState = GetWorld()->GetGameState();
	FadeDepth = (Pawn && Zones && GameState) ? Zones->FadeDepthAt(Pawn->GetActorLocation(), GameState->GetServerWorldTimeSeconds()) : 0.0;
	AmbientVolumeNow = FMath::Lerp(A.AmbientVolume, A.FadeAmbientVolume, FadeDepth);
	UWorld* World = GetWorld();
	if (!Ambient && !bAmbientTried && World->GetFirstPlayerController() && World->GetFirstPlayerController()->IsLocalController())
	{
		bAmbientTried = true; // once: without an audio device there is nothing to retry
		Ambient = StartLoop(A.AmbientSound, nullptr);
	}
	if (Ambient)
	{
		Ambient->SetVolumeMultiplier(float(AmbientVolumeNow));
		Ambient->SetLowPassFilterEnabled(FadeDepth > 0.0);
		Ambient->SetLowPassFilterFrequency(float(FMath::Lerp(20000.0, A.FadeLowPassHz, FadeDepth)));
	}
}

void USVCueSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!IsClient() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	for (int32 K = OneShots.Num() - 1; K >= 0; --K)
	{
		UAudioComponent* Audio = OneShots[K].Key.Get();
		if (!Audio || Now >= OneShots[K].Value)
		{
			if (Audio)
			{
				Audio->Stop();
			}
			OneShots.RemoveAtSwap(K, EAllowShrinking::No);
		}
	}
	const double Keep = FSVGameData::Get().Audio.SubtitleSeconds;
	Subtitles.RemoveAll([&](const FSVSubtitle& S) { return Now - S.Time > Keep; });
	TickEffects(Now);
	TickAmbient();
}