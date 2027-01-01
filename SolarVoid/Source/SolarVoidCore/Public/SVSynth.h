#pragma once

#include "CoreMinimal.h"

struct FSVSoundDef;

/**
 * M6.8 placeholder sounds (owner ruling: tones and noise generated at runtime, one per sound id, until the artist's audio
 * arrives). Pure and deterministic: the same definition always gives the same samples on every machine.
 */
namespace SolarVoid::Synth
{
	/** Renders Def as mono 16-bit samples at SampleRate. The loudest sample is Def.Volume of full scale. */
	SOLARVOIDCORE_API void Render(const FSVSoundDef& Def, int32 SampleRate, TArray<int16>& Out);
}