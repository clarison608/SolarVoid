#include "SVSynth.h"

#include "Misc/Crc.h"
#include "SVGameData.h"

namespace SolarVoid::Synth
{
	void Render(const FSVSoundDef& Def, int32 SampleRate, TArray<int16>& Out)
	{
		Out.Reset();
		const int32 Rate = FMath::Max(SampleRate, 1);
		const int32 Total = FMath::Max(1, FMath::RoundToInt(Def.DurationS * Rate));
		const int32 Pulses = FMath::Max(1, Def.Pulses);
		const int32 PulseLen = FMath::Max(1, Total / Pulses);
		TArray<float> Wave;
		Wave.SetNumZeroed(Total);

		// Noise from a fixed seed (the id's text), so every machine hears the same placeholder.
		uint32 Seed = FCrc::StrCrc32(*Def.Id.ToString()) | 1u;
		const double Alpha = 1.0 - FMath::Exp(-2.0 * PI * Def.PitchHz / Rate);
		double Low = 0.0;
		double Phase = 0.0;
		for (int32 I = 0; I < Total; ++I)
		{
			const int32 InPulse = I % PulseLen;
			const double T = double(InPulse) / PulseLen;
			const double Hz = FMath::Lerp(Def.PitchHz, Def.PitchEndHz, T);
			if (InPulse == 0)
			{
				Phase = 0.0;
			}
			Phase = FMath::Fmod(Phase + Hz / Rate, 1.0);
			double S = 0.0;
			switch (Def.Wave)
			{
			case ESVWave::Sine: S = FMath::Sin(2.0 * PI * Phase); break;
			case ESVWave::Square: S = Phase < 0.5 ? 1.0 : -1.0; break;
			case ESVWave::Saw: S = 2.0 * Phase - 1.0; break;
			case ESVWave::Noise:
				Seed = Seed * 1664525u + 1013904223u;
				Low += Alpha * ((double(Seed >> 8) / double(1u << 24)) * 2.0 - 1.0 - Low);
				S = Low;
				break;
			}
			double Amp = 1.0;
			if (!Def.bLoop)
			{
				const double Secs = double(InPulse) / Rate;
				const double Left = double(PulseLen - InPulse) / Rate;
				if (Def.AttackS > 0.0 && Secs < Def.AttackS) { Amp *= Secs / Def.AttackS; }
				if (Def.ReleaseS > 0.0 && Left < Def.ReleaseS) { Amp *= Left / Def.ReleaseS; }
			}
			if (Def.TremoloDepth > 0.0 && Def.TremoloHz > 0.0)
			{
				Amp *= 1.0 - Def.TremoloDepth * (0.5 - 0.5 * FMath::Cos(2.0 * PI * Def.TremoloHz * I / Rate));
			}
			Wave[I] = float(S * Amp);
		}

		float Peak = 0.0f;
		for (const float S : Wave)
		{
			Peak = FMath::Max(Peak, FMath::Abs(S));
		}
		const float Scale = Peak > 0.0f ? float(FMath::Clamp(Def.Volume, 0.0, 1.0)) * 32767.0f / Peak : 0.0f;
		Out.SetNumUninitialized(Total);
		for (int32 I = 0; I < Total; ++I)
		{
			Out[I] = int16(FMath::Clamp(FMath::RoundToInt(Wave[I] * Scale), -32767, 32767));
		}
	}
}