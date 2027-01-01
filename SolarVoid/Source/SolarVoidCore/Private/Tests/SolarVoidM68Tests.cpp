// M6.8 art and audio hookups (GAME_SPEC 12, 13, 13.1; owner rulings in docs/DECISIONS.md): sounds, effects and cues in
// visuals.json, the generated placeholder tones, and the validation that keeps every hooked cue defined.

#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SVGameData.h"
#include "SVSynth.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SVM68Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	TMap<FString, FString> ReadAllDataFiles()
	{
		TMap<FString, FString> Files;
		const FString Dir = FSVGameData::DefaultDataDirectory();
		TArray<FString> Names = FSVGameData::RequiredFiles();
		Names.Append(FSVGameData::OptionalFiles());
		for (const FString& Name : Names)
		{
			FString Text;
			if (FFileHelper::LoadFileToString(Text, *FPaths::Combine(Dir, Name + TEXT(".json"))))
			{
				Files.Add(Name, Text);
			}
		}
		return Files;
	}

	bool FailsWith(FAutomationTestBase& Test, const TCHAR* What, TMap<FString, FString> Files, const FString& Needle)
	{
		FSVGameData Data;
		TArray<FString> Errors;
		const bool bLoaded = Data.LoadFromStrings(Files, Errors);
		const bool bReported = Errors.ContainsByPredicate([&Needle](const FString& E) { return E.Contains(Needle); });
		if (bLoaded || !bReported)
		{
			Test.AddError(FString::Printf(TEXT("%s: expected an error containing '%s'; got %d error(s)%s%s"), What, *Needle, Errors.Num(),
				Errors.Num() > 0 ? TEXT(", first: ") : TEXT(""), Errors.Num() > 0 ? *Errors[0] : TEXT("")));
			return false;
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM68CuesTest, "SolarVoid.Core.M6.CuesInData", SVM68Flags)
bool FSVM68CuesTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
	{
		for (const FString& E : Errors) { AddError(E); }
		return false;
	}
	using namespace SolarVoid::Cues;
	// Every cue gameplay code sends is defined (validation enforces it; this names them).
	for (const FName Id : { FireMelee, FireBow, FireGun, HitEcho, HitBody, HitStructure, Explosion, ZoneCollapse, BuildingBreak, PvpOn })
	{
		TestNotNull(*FString::Printf(TEXT("cue %s"), *Id.ToString()), Data.FindCue(Id));
	}
	// GAME_SPEC 13: each Echo stage has its own sound, recognisable at 50 m; later stages are heard farther.
	TSet<FName> IdleSounds;
	double LastRange = 0.0;
	for (int32 Stage = 1; Stage <= Data.Echoes.Stages.Num(); ++Stage)
	{
		const FSVCueDef* Idle = Data.FindCue(Echo(Stage, TEXT("idle")));
		const FSVSoundDef* Sound = Idle ? Data.FindSound(Idle->Sound) : nullptr;
		if (!TestNotNull(*FString::Printf(TEXT("stage %d idle sound"), Stage), Sound))
		{
			continue;
		}
		IdleSounds.Add(Sound->Id);
		TestTrue(*FString::Printf(TEXT("stage %d is heard at 50 m or more below stage 2 only (%.0f m)"), Stage, Sound->RadiusM), Sound->RadiusM >= (Stage >= 2 ? 50.0 : 40.0));
		TestTrue(*FString::Printf(TEXT("stage %d is heard at least as far as stage %d"), Stage, Stage - 1), Sound->RadiusM >= LastRange);
		LastRange = Sound->RadiusM;
		for (const TCHAR* What : { TEXT("alert"), TEXT("attack") })
		{
			TestNotNull(*FString::Printf(TEXT("stage %d %s cue"), Stage, What), Data.FindCue(Echo(Stage, What)));
		}
		TestFalse(*FString::Printf(TEXT("stage %d idle has a subtitle"), Stage), Idle->Subtitle.IsEmpty());
	}
	TestEqual(TEXT("six different idle sounds"), IdleSounds.Num(), Data.Echoes.Stages.Num());
	// Engines and the ambient bed loop; cues do not.
	for (const FSVVehicleTypeDef& T : Data.Vehicles.Types)
	{
		const FSVSoundDef* Engine = Data.FindSound(EngineSound(T.Id));
		TestTrue(*FString::Printf(TEXT("%s has a looping engine"), *T.Id.ToString()), Engine && Engine->bLoop);
	}
	const FSVSoundDef* Ambient = Data.FindSound(Data.Audio.AmbientSound);
	TestTrue(TEXT("the ambient bed loops"), Ambient && Ambient->bLoop);
	TestTrue(TEXT("the Fade dulls the ambient bed (quieter, muffled)"), Data.Audio.FadeAmbientVolume < Data.Audio.AmbientVolume && Data.Audio.FadeLowPassHz > 0.0 && Data.Audio.FadeLowPassHz < 20000.0);
	// Placeholders only for now (GAME_SPEC 13.1): no asset is named yet, and every placeholder has an effect or sound.
	for (const FSVSoundDef& S : Data.Sounds)
	{
		TestTrue(*FString::Printf(TEXT("sound %s is a generated placeholder"), *S.Id.ToString()), S.Asset.IsEmpty());
	}
	TestTrue(TEXT("the gunshot shows a muzzle flash"), Data.FindCue(FireGun)->Effect == FName(TEXT("muzzle_flash")));
	TestTrue(TEXT("a collapse raises dust"), !Data.FindCue(ZoneCollapse)->Effect.IsNone() && !Data.FindCue(BuildingBreak)->Effect.IsNone());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM68ValidationTest, "SolarVoid.Core.M6.CueValidation", SVM68Flags)
bool FSVM68ValidationTest::RunTest(const FString& Parameters)
{
	const TMap<FString, FString> Real = ReadAllDataFiles();
	{
		TMap<FString, FString> F = Real;
		F["visuals"].ReplaceInline(TEXT("{ \"id\": \"pvp_on\","), TEXT("{ \"id\": \"pvp_gone\","));
		FailsWith(*this, TEXT("a hooked cue missing"), F, TEXT("no cue 'pvp_on'"));
	}
	{
		TMap<FString, FString> F = Real;
		F["visuals"].ReplaceInline(TEXT("\"sound\": \"gunshot\""), TEXT("\"sound\": \"no_such_sound\""));
		FailsWith(*this, TEXT("a cue naming a missing sound"), F, TEXT("no sound 'no_such_sound'"));
	}
	{
		TMap<FString, FString> F = Real;
		F["visuals"].ReplaceInline(TEXT("{ \"id\": \"echo_2_idle\",   \"sound\": \"echo_2_idle\""), TEXT("{ \"id\": \"echo_2_idle\",   \"sound\": \"echo_1_idle\""));
		FailsWith(*this, TEXT("two stages sharing one idle sound"), F, TEXT("share the idle sound"));
	}
	{
		TMap<FString, FString> F = Real;
		F["visuals"].ReplaceInline(TEXT("\"radius_m\": 80, \"loop\": true },\n    { \"id\": \"engine_sturdy_car\""), TEXT("\"radius_m\": 80 },\n    { \"id\": \"engine_sturdy_car\""));
		FailsWith(*this, TEXT("an engine that does not loop"), F, TEXT("an engine sound must loop"));
	}
	{
		TMap<FString, FString> F = Real;
		F["visuals"].ReplaceInline(TEXT("\"fade_ambient_volume\": 0.15"), TEXT("\"fade_ambient_volume\": 0.9"));
		FailsWith(*this, TEXT("a Fade that makes the ambient louder"), F, TEXT("fade_ambient_volume"));
	}
	{
		TMap<FString, FString> F = Real;
		F["visuals"].ReplaceInline(TEXT("\"wave\": \"saw\",    \"pitch_hz\": 220"), TEXT("\"wave\": \"kazoo\",    \"pitch_hz\": 220"));
		FailsWith(*this, TEXT("an unknown wave"), F, TEXT("unknown wave 'kazoo'"));
	}
	{
		TMap<FString, FString> F = Real;
		F["visuals"].ReplaceInline(TEXT("\"pitch_hz\": 6000, \"duration_s\": 0.15"), TEXT("\"pitch_hz\": 6000, \"duration_s\": -0.15"));
		FailsWith(*this, TEXT("a negative duration"), F, TEXT("duration_s"));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVM68SynthTest, "SolarVoid.Core.M6.PlaceholderTones", SVM68Flags)
bool FSVM68SynthTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
	{
		for (const FString& E : Errors) { AddError(E); }
		return false;
	}
	const int32 Rate = Data.Audio.SampleRate;
	for (const FSVSoundDef& S : Data.Sounds)
	{
		TArray<int16> A, B;
		SolarVoid::Synth::Render(S, Rate, A);
		SolarVoid::Synth::Render(S, Rate, B);
		const FString Name = S.Id.ToString();
		TestEqual(*(Name + TEXT(": length is duration x rate")), A.Num(), int32(FMath::RoundToInt(S.DurationS * Rate)));
		TestTrue(*(Name + TEXT(": same samples every time (and on every machine)")), A == B);
		int32 Peak = 0;
		for (const int16 V : A) { Peak = FMath::Max(Peak, FMath::Abs(int32(V))); }
		TestTrue(*FString::Printf(TEXT("%s: loudest sample is its volume (%d vs %d)"), *Name, Peak, FMath::RoundToInt(S.Volume * 32767.0)), FMath::Abs(Peak - FMath::RoundToInt(S.Volume * 32767.0)) <= 1);
		if (!S.bLoop && S.ReleaseS > 0.0)
		{
			TestTrue(*(Name + TEXT(": a one-shot ends in silence (no click)")), FMath::Abs(int32(A.Last())) < 200);
		}
	}
	// The six stages sound different from one another: compare their idle tones sample by sample.
	TArray<TArray<int16>> Idle;
	for (int32 Stage = 1; Stage <= 6; ++Stage)
	{
		const FSVSoundDef* S = Data.FindSound(SolarVoid::Cues::Echo(Stage, TEXT("idle")));
		if (S)
		{
			SolarVoid::Synth::Render(*S, Rate, Idle.AddDefaulted_GetRef());
		}
	}
	for (int32 I = 0; I < Idle.Num(); ++I)
	{
		for (int32 J = I + 1; J < Idle.Num(); ++J)
		{
			TestFalse(*FString::Printf(TEXT("stage %d and %d idle sounds differ"), I + 1, J + 1), Idle[I] == Idle[J]);
		}
	}
	// A pitch glide: the rising alert crosses zero more often at its end than at its start.
	{
		FSVSoundDef Rise;
		Rise.Id = TEXT("test_rise");
		Rise.PitchHz = 200.0;
		Rise.PitchEndHz = 800.0;
		Rise.DurationS = 1.0;
		Rise.Volume = 0.5;
		TArray<int16> Pcm;
		SolarVoid::Synth::Render(Rise, 8000, Pcm);
		auto Crossings = [&Pcm](int32 From, int32 To)
		{
			int32 N = 0;
			for (int32 I = From + 1; I < To; ++I) { N += (Pcm[I - 1] < 0) != (Pcm[I] < 0) ? 1 : 0; }
			return N;
		};
		TestTrue(TEXT("a rising glide rises"), Crossings(6000, 8000) > 2 * Crossings(0, 2000));
	}
	return true;
}

#endif