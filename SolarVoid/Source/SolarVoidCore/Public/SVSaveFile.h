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
	enum class EReadResult : uint8;

	/**
	 * M7.3: where saves go instead of files (the world service). Keys are the save file's name without its folder (e.g.
	 * "zones_life.json"); the backend adds the Region. Write only queues: the backend keeps the latest text per key and
	 * retries while the service is away. Read blocks.
	 */
	class SOLARVOIDCORE_API IBackend
	{
	public:
		virtual ~IBackend() = default;
		virtual void Write(const FString& Key, FString&& Text) = 0;
		virtual EReadResult Read(const FString& Key, FString& OutText, FString& OutError) = 0;
		/** Waits (up to the backend's own limit) until every queued write has been stored. */
		virtual void Flush() = 0;
		/** Where the saves go, for logs. */
		virtual FString Describe() const = 0;
	};

	/** Routes every save through Backend (null: back to files). Set before anything loads (module start-up). */
	SOLARVOIDCORE_API void SetBackend(TSharedPtr<IBackend> Backend);
	SOLARVOIDCORE_API bool HasBackend();
	/** The backend's description, or "files". */
	SOLARVOIDCORE_API FString Describe();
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

	/**
	 * The raw text of a save, for readers that parse it themselves: from the backend when one is set (M7.3 world service),
	 * otherwise FFileHelper::LoadFileToString on Path. False if there is none (or, with a backend, it could not be read).
	 */
	SOLARVOIDCORE_API bool LoadText(const FString& Path, FString& OutText);

	/** Moves a file that parsed but failed validation (e.g. an unknown version) aside. Returns the new name. */
	SOLARVOIDCORE_API FString MoveAside(const FString& Path);

	/** The "version" field, or 0 if missing. */
	SOLARVOIDCORE_API int32 VersionOf(const FJsonObject& Json);
}
