#pragma once

#include "CoreMinimal.h"

class FJsonObject;

/**
 * Every save file on the server goes through these (GAME_SPEC 11.4): JSON with a "version" field, written to a
 * temporary file and then moved over the old one, so a crash or a killed server never leaves a half-written save.
 * A file that cannot be read is moved aside (".bad-<time>"), never silently overwritten.
 */
namespace SolarVoid::SaveFile
{
	/** Writes Json to Path atomically. False (with a reason) on failure; the old file is then untouched. */
	SOLARVOIDCORE_API bool Write(const FString& Path, const TSharedRef<FJsonObject>& Json, FString& OutError);

	/**
	 * M6.7: Write on a background thread (turning a large save into text and writing it took ~250 ms of a frame). Writes to one
	 * path happen in the order asked; Json must not be changed afterwards. A failure is logged.
	 */
	SOLARVOIDCORE_API void WriteAsync(const FString& Path, const TSharedRef<FJsonObject>& Json);

	/** Waits for every background write (before a last save on shutdown, or a test that reads the file). */
	SOLARVOIDCORE_API void WaitForWrites();

	enum class EReadResult : uint8
	{
		Ok,
		/** No file: a fresh start. */
		Missing,
		/** Unreadable or not JSON: moved aside to OutAside. */
		Bad,
	};

	/** Reads and parses Path. A bad file is moved aside so the next save cannot destroy the evidence. */
	SOLARVOIDCORE_API EReadResult Read(const FString& Path, TSharedPtr<FJsonObject>& OutJson, FString& OutError, FString* OutAside = nullptr);

	/** Moves a file that parsed but failed validation (e.g. an unknown version) aside. Returns the new name. */
	SOLARVOIDCORE_API FString MoveAside(const FString& Path);

	/** The "version" field, or 0 if missing. */
	SOLARVOIDCORE_API int32 VersionOf(const FJsonObject& Json);
}
