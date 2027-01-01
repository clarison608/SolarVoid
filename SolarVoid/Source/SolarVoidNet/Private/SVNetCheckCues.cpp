// M6.8 art and audio hookups check (Scripts/RunCueTest.ps1, GAME_SPEC 12, 13, 13.1). One client outside the Anchor:
//   1  an Echo (stage 3) nearby is heard (its own idle or alert cue) and subtitled with where it is;
//   2  shooting it: the server's gunshot (with its muzzle flash) and hit cues reach the client;
//   3  charges at a generated building: the explosion cue arrives and the falling pieces play their rubble cue and dust;
//   4  driving a car runs its engine loop; getting out stops it;
//   5  a Fade in this zone dulls the ambient sound (quieter, muffled), as the HUD drains colour.
// Cues are counted whether or not the machine has an audio device (the test clients run with -nosound); the script can
// run the client with sound too, and then also checks that sounds really started.

#include "AudioDevice.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "SVCharacter.h"
#include "SVCueSubsystem.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSim.h"
#include "SVNetCheckSubsystem.h"
#include "SVPlayerController.h"
#include "SVVehicle.h"
#include "SVZoneGrid.h"
#include "SolarVoidNetLog.h"

namespace
{
	void CueAdmin(APlayerController* PC, const FString& Command)
	{
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: SVAdmin %s"), *Command);
		PC->ConsoleCommand(TEXT("SVAdmin ") + Command);
	}

	ASVLifeCharacter* NearestEchoActor(UWorld* World, const FVector& From, double MaxCm)
	{
		ASVLifeCharacter* Best = nullptr;
		double BestD = MaxCm;
		for (TActorIterator<ASVLifeCharacter> It(World); It; ++It)
		{
			const double D = FVector::Dist2D(It->GetActorLocation(), From);
			if (It->GetRecordId() != 0 && It->GetLook().Kind == uint8(ESVLifeKind::Echo) && D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}

	ASVVehicle* NearestCar(UWorld* World, const FVector& At, double MaxCm)
	{
		ASVVehicle* Best = nullptr;
		double BestD = MaxCm;
		for (TActorIterator<ASVVehicle> It(World); It; ++It)
		{
			const double D = FVector::Dist(It->GetActorLocation(), At);
			if (It->GetType() && It->GetTypeId() == TEXT("car") && D < BestD)
			{
				BestD = D;
				Best = *It;
			}
		}
		return Best;
	}

	int32 CueEchoHeard(const USVCueSubsystem& Cues, int32 Stage)
	{
		int32 N = 0;
		for (const TCHAR* What : { TEXT("idle"), TEXT("alert"), TEXT("attack") })
		{
			N += Cues.TimesPlayed(SolarVoid::Cues::Echo(Stage, What));
		}
		return N;
	}
}

void USVNetCheckSubsystem::TickCues(APlayerController* PC, ASVCharacter* Body, float DeltaTime)
{
	UWorld* World = GetWorld();
	StepSeconds += DeltaTime;
	ActionCooldown -= DeltaTime;
	USVCueSubsystem* Cues = World->GetSubsystem<USVCueSubsystem>();
	ASVPlayerController* SVPC = Cast<ASVPlayerController>(PC);
	auto Fail = [&](const FString& Why)
	{
		if (SVPC) { SVPC->SetTestInput(false); }
		Finish(false, FString::Printf(TEXT("cue step %d: %s (%s)"), Step, *Why, *FString::Join(LoopNotes, TEXT("; "))));
	};
	if (Body->IsDead())
	{
		Fail(TEXT("the client died"));
		return;
	}
	if (!Cues || !SVPC || Body->GetVitals().MaxHealth <= 0.0f || Body->GetCharacterName().IsEmpty() || !FSVGameData::IsGlobalValid())
	{
		return;
	}
	const FSVGameData& Data = FSVGameData::Get();
	// A -nullrhi client never draws its viewport, which is where the engine moves the audio listener; without this the
	// listener stays at the world origin and the engine drops short sounds as out of earshot. Do what the viewport does.
	if (FAudioDevice* Audio = World->GetAudioDeviceRaw())
	{
		FVector Ear;
		FRotator Facing;
		PC->GetPlayerViewPoint(Ear, Facing);
		Audio->SetListener(World, 0, FTransform(Facing, Ear), DeltaTime);
	}
	auto Next = [&](const FString& Note)
	{
		LoopNotes.Add(Note);
		UE_LOG(LogSolarVoidNet, Display, TEXT("SVNetCheck: cue step %d done: %s"), Step, *Note);
		SVPC->SetTestInput(false);
		Step += 1;
		StepSeconds = 0.0;
		ActionCooldown = 0.0;
		Target = nullptr;
		ArsenalValue = 0.0;
	};
	// Keep the body able: this check is about what is heard and seen, not the fight.
	FightLogSeconds -= DeltaTime;
	if (Step > 0 && FightLogSeconds <= 0.0 && Body->GetVitals().Health < Body->GetVitals().MaxHealth * 0.6f)
	{
		FightLogSeconds = 1.0;
		CueAdmin(PC, FString::Printf(TEXT("sv.Admin.SetStat me health %.0f"), Body->GetVitals().MaxHealth));
	}
	if (StepSeconds > 60.0)
	{
		Fail(TEXT("took longer than 60 s"));
		return;
	}
	const FVector M = Body->GetActorLocation() / 100.0;

	switch (Step)
	{
	case 0: // Armed, steady, nothing around yet.
		if (StepSeconds > 3.0 && ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			CueAdmin(PC, TEXT("sv.Admin.Give me pistol 1"));
			CueAdmin(PC, TEXT("sv.Admin.Give me pistol_ammo 60"));
			CueAdmin(PC, TEXT("sv.Admin.SetAttribute me endurance 100"));
			CueAdmin(PC, TEXT("sv.Admin.SetStat me stability 100"));
			CueAdmin(PC, FString::Printf(TEXT("sv.Life.ClearEchoes %.1f %.1f 80"), M.X, M.Y));
		}
		if (StepSeconds > 6.0)
		{
			if (!Body->GetInventory().ContainsByPredicate([](const FSVNetItem& S) { return S.Item == TEXT("pistol"); }))
			{
				Fail(TEXT("the pistol never arrived"));
				return;
			}
			Next(FString::Printf(TEXT("armed; subtitles %s; audio device %s"), USVCueSubsystem::AreSubtitlesOn() ? TEXT("on") : TEXT("off"), Cues->HasAudioDevice() ? TEXT("yes") : TEXT("no")));
		}
		break;

	case 1: // GAME_SPEC 13: an Echo is heard (often before it is seen), each stage by its own sound.
	{
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			const FVector At = M + Body->GetActorForwardVector().GetSafeNormal2D() * 18.0;
			CueAdmin(PC, FString::Printf(TEXT("sv.Life.MakeEcho %.1f %.1f 3"), At.X, At.Y));
		}
		// The zone's stage limits decide what it became: listen for that stage.
		const ASVLifeCharacter* Echo = NearestEchoActor(World, Body->GetActorLocation(), 4000.0);
		const int32 Stage = Echo ? Echo->GetLook().Stage : 0;
		const FSVEchoStageDef* Def = Stage > 0 ? Data.FindEchoStage(Stage) : nullptr;
		if (!Def)
		{
			break;
		}
		for (const FSVSubtitle& S : Cues->GetSubtitles())
		{
			if (S.Text.Contains(Def->Name))
			{
				ArsenalSkill = 1.0; // a subtitle said so
			}
		}
		const int32 Heard = CueEchoHeard(*Cues, Stage);
		int32 Others = 0;
		for (int32 K = 1; K <= Data.Echoes.Stages.Num(); ++K)
		{
			Others += K == Stage ? 0 : CueEchoHeard(*Cues, K);
		}
		if (Heard > 0 && ArsenalSkill > 0.0)
		{
			Next(FString::Printf(TEXT("heard the stage %d Echo %d time(s) (idle %d, alert %d, attack %d; other stages %d) with a '%s' subtitle"), Stage, Heard,
				Cues->TimesPlayed(SolarVoid::Cues::Echo(Stage, TEXT("idle"))), Cues->TimesPlayed(SolarVoid::Cues::Echo(Stage, TEXT("alert"))), Cues->TimesPlayed(SolarVoid::Cues::Echo(Stage, TEXT("attack"))), Others, *Def->Name));
			ArsenalSkill = 0.0;
		}
		else if (Heard > 0 && !USVCueSubsystem::AreSubtitlesOn())
		{
			Fail(TEXT("subtitles are off by default (owner ruling: on)"));
		}
		break;
	}

	case 2: // Shooting it: the server's fire and hit cues come back, with a muzzle flash.
	{
		ASVLifeCharacter* Echo = NearestEchoActor(World, Body->GetActorLocation(), 4000.0);
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ArsenalSkill = double(Cues->GetEffectShapesShown());
			Body->RequestEquip(TEXT("pistol"));
		}
		const int32 Fired = Cues->TimesPlayed(SolarVoid::Cues::FireGun);
		const int32 Hits = Cues->TimesPlayed(SolarVoid::Cues::HitEcho);
		if (Fired > 0 && Hits > 0 && Cues->GetEffectShapesShown() > int32(ArsenalSkill))
		{
			Next(FString::Printf(TEXT("gunshot cue %d time(s), Echo hit cue %d, %d effect shape(s) shown"), Fired, Hits, Cues->GetEffectShapesShown() - int32(ArsenalSkill)));
			CueAdmin(PC, FString::Printf(TEXT("sv.Life.ClearEchoes %.1f %.1f 80"), M.X, M.Y));
			break;
		}
		if (!Echo)
		{
			break;
		}
		PC->SetControlRotation((Echo->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
		if (FVector::Dist2D(Echo->GetActorLocation(), Body->GetActorLocation()) > 2000.0)
		{
			Body->AddMovementInput((Echo->GetActorLocation() - Body->GetActorLocation()).GetSafeNormal2D(), 1.0f);
			break;
		}
		if (ActionCooldown > 0.0 || Body->GetEquipped() != TEXT("pistol"))
		{
			if (Body->GetEquipped() != TEXT("pistol") && ActionCooldown <= 0.0)
			{
				ActionCooldown = 1.0;
				Body->RequestEquip(TEXT("pistol"));
			}
			break;
		}
		const FSVNetItem* Pistol = Body->GetInventory().FindByPredicate([](const FSVNetItem& S) { return S.Item == TEXT("pistol"); });
		if (Pistol && Pistol->Loaded <= 0)
		{
			ActionCooldown = 3.0;
			Body->RequestReload();
			break;
		}
		ActionCooldown = 0.7;
		Body->RequestAttack();
		break;
	}

	case 3: // Charges at a generated building: the blast is heard, the pieces fall with rubble sound and dust.
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			CueAdmin(PC, TEXT("sv.Admin.BlastBuilding me 2"));
		}
		if (Cues->TimesPlayed(SolarVoid::Cues::Explosion) > 0 && Cues->TimesPlayed(SolarVoid::Cues::BuildingBreak) > 0)
		{
			Next(FString::Printf(TEXT("explosion cue %d time(s); rubble cue %d (at most one per %.1f s)"), Cues->TimesPlayed(SolarVoid::Cues::Explosion),
				Cues->TimesPlayed(SolarVoid::Cues::BuildingBreak), Data.FindCue(SolarVoid::Cues::BuildingBreak)->MinGapS));
		}
		break;

	case 4: // A car: its engine loop runs while driven and stops when its driver gets out.
	{
		ASVVehicle* Car = Cast<ASVVehicle>(Target.Get());
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			CueAdmin(PC, TEXT("sv.Admin.SpawnVehicle me car 20 1"));
		}
		if (!Car)
		{
			Target = NearestCar(World, Body->GetActorLocation(), 1200.0);
			break;
		}
		const FName Engine = SolarVoid::Cues::EngineSound(TEXT("car"));
		if (ArsenalSkill == 0.0)
		{
			// Get in: walk up, look at it, press E.
			if (Body->GetVehicle() == Car)
			{
				if (Car->IsEngineSounding() && Cues->LoopsRequested(Engine) > 0)
				{
					ArsenalSkill = 1.0;
					ActionCooldown = 2.0;
					LoopNotes.Add(TEXT("the engine runs while driven"));
				}
				break;
			}
			PC->SetControlRotation((Car->GetActorLocation() - Body->GetPawnViewLocation()).Rotation());
			if (FVector::Dist2D(Car->GetActorLocation(), Body->GetActorLocation()) > 350.0)
			{
				SVPC->SetTestInput(true, FVector2D(0.0, 1.0));
			}
			else
			{
				SVPC->SetTestInput(false);
				if (ActionCooldown <= 0.0)
				{
					ActionCooldown = 1.5;
					Body->RequestInteract();
				}
			}
			break;
		}
		// Get out again.
		if (Body->GetVehicle())
		{
			if (ActionCooldown <= 0.0)
			{
				ActionCooldown = 1.5;
				Body->RequestInteract();
			}
			break;
		}
		if (!Car->IsEngineSounding())
		{
			Next(FString::Printf(TEXT("car engine loop asked for %d time(s), stopped when the driver got out"), Cues->LoopsRequested(Engine)));
		}
		break;
	}

	case 5: // GAME_SPEC 13: a Fade drains the colour and dulls the ambient sound.
	{
		const double FadeSeconds = Data.Server.FadeMinutes * 60.0 / FMath::Max(Data.Server.TimeScale, 1e-6);
		if (ArsenalValue == 0.0)
		{
			ArsenalValue = 1.0;
			ArsenalSkill = Cues->GetAmbientVolume();
			const FZoneCoord Here = FSVZoneGrid::FromSettings(Data.Server).WorldToZone(Body->GetActorLocation());
			// 60% of a Fade left: already 40% in, with a few seconds to see it before the collapse.
			CueAdmin(PC, FString::Printf(TEXT("sv.Zone.SetCollapseIn %d %d %.1f"), Here.X, Here.Y, FadeSeconds * 0.6));
		}
		if (Cues->GetFadeDepth() >= 0.3)
		{
			const double Quiet = Cues->GetAmbientVolume();
			if (!(Quiet < ArsenalSkill - 0.05) || ArsenalSkill < Data.Audio.AmbientVolume - 0.01)
			{
				Fail(FString::Printf(TEXT("the ambient bed did not dull: %.2f before, %.2f at Fade depth %.2f (full volume %.2f)"), ArsenalSkill, Quiet, Cues->GetFadeDepth(), Data.Audio.AmbientVolume));
				return;
			}
			Next(FString::Printf(TEXT("Fade depth %.2f: ambient volume %.2f -> %.2f, muffled below %.0f Hz at the deepest"), Cues->GetFadeDepth(), ArsenalSkill, Quiet, Data.Audio.FadeLowPassHz));
			UE_LOG(LogSolarVoidNet, Display, TEXT("SVCueSummary: audio_device=%d sounds_started=%d sounds_refused=%d effect_shapes=%d"), Cues->HasAudioDevice() ? 1 : 0, Cues->GetSoundsStarted(), Cues->GetSoundsRefused(), Cues->GetEffectShapesShown());
			if (Cues->HasAudioDevice() && (Cues->GetSoundsStarted() == 0 || Cues->GetSoundsRefused() > 0))
			{
				Fail(FString::Printf(TEXT("the audio device started %d sound(s) and refused %d"), Cues->GetSoundsStarted(), Cues->GetSoundsRefused()));
				return;
			}
			bPassed = true;
			Finish(true, FString::Join(LoopNotes, TEXT("; ")));
		}
		else if (StepSeconds > FadeSeconds * 0.5)
		{
			Fail(FString::Printf(TEXT("the Fade never reached this client (depth %.2f)"), Cues->GetFadeDepth()));
		}
		break;
	}

	default:
		break;
	}
}