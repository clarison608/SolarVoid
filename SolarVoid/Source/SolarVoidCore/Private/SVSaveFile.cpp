#include "SVSaveFile.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Tasks/Task.h"
#include "Misc/ScopeLock.h"
#include "SVGameData.h"

namespace SolarVoid::SaveFile
{
	namespace
	{
		FCriticalSection WritesLock;
		TMap<FString, UE::Tasks::FTask> LastWrite;
		TSharedPtr<IBackend> GBackend;

		bool ToText(const TSharedRef<FJsonObject>& Json, FString& OutText)
		{
			const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutText);
			return FJsonSerializer::Serialize(Json, Writer);
		}
	}

	void SetBackend(TSharedPtr<IBackend> Backend)
	{
		GBackend = Backend;
	}

	bool HasBackend()
	{
		return GBackend.IsValid();
	}

	FString Describe()
	{
		return GBackend.IsValid() ? GBackend->Describe() : FString(TEXT("files"));
	}

	void WriteAsync(const FString& Path, const TSharedRef<FJsonObject>& Json)
	{
		if (GBackend.IsValid())
		{
			// The backend sends in the background already; only turning the save into text happens here.
			FString Text;
			if (ToText(Json, Text))
			{
				GBackend->Write(FPaths::GetCleanFilename(Path), MoveTemp(Text));
			}
			return;
		}
		FScopeLock Lock(&WritesLock);
		UE::Tasks::FTask* Previous = LastWrite.Find(Path);
		TArray<UE::Tasks::FTask> After;
		if (Previous && Previous->IsValid())
		{
			After.Add(*Previous);
		}
		LastWrite.Add(Path, UE::Tasks::Launch(TEXT("SVSaveWrite"), [Path, Json]()
		{
			FString Error;
			if (!Write(Path, Json, Error))
			{
				UE_LOG(LogSolarVoidData, Error, TEXT("SVSave: %s not saved: %s"), *Path, *Error);
			}
		}, After));
	}

	void WaitForWrites()
	{
		TArray<UE::Tasks::FTask> Tasks;
		{
			FScopeLock Lock(&WritesLock);
			LastWrite.GenerateValueArray(Tasks);
			LastWrite.Reset();
		}
		UE::Tasks::Wait(Tasks);
		if (GBackend.IsValid())
		{
			GBackend->Flush();
		}
	}
	bool Write(const FString& Path, const TSharedRef<FJsonObject>& Json, FString& OutError)
	{
		FString Text;
		if (!ToText(Json, Text))
		{
			OutError = TEXT("could not serialise");
			return false;
		}
		if (GBackend.IsValid())
		{
			GBackend->Write(FPaths::GetCleanFilename(Path), MoveTemp(Text));
			return true;
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
		const FString Temp = Path + TEXT(".tmp");
		if (!FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			OutError = FString::Printf(TEXT("could not write %s"), *Temp);
			return false;
		}
		if (!IFileManager::Get().Move(*Path, *Temp, true, true))
		{
			OutError = FString::Printf(TEXT("could not move %s into place"), *Temp);
			return false;
		}
		return true;
	}

	FString MoveAside(const FString& Path)
	{
		const FString Aside = Path + FString::Printf(TEXT(".bad-%s"), *FDateTime::UtcNow().ToString(TEXT("%Y%m%d%H%M%S")));
		IFileManager::Get().Move(*Aside, *Path, true, true);
		return Aside;
	}

	EReadResult Read(const FString& Path, TSharedPtr<FJsonObject>& OutJson, FString& OutError, FString* OutAside)
	{
		OutJson.Reset();
		FString Text;
		TSharedPtr<FJsonObject> Json;
		if (GBackend.IsValid())
		{
			const EReadResult Result = GBackend->Read(FPaths::GetCleanFilename(Path), Text, OutError);
			if (Result != EReadResult::Ok)
			{
				return Result;
			}
			if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) || !Json.IsValid())
			{
				// The service keeps every revision's body as it was sent; a bad one is reported, never overwritten here.
				OutError = FString::Printf(TEXT("%s in %s is not valid JSON"), *FPaths::GetCleanFilename(Path), *GBackend->Describe());
				return EReadResult::Bad;
			}
			OutJson = Json;
			return EReadResult::Ok;
		}
		if (!IFileManager::Get().FileExists(*Path))
		{
			return EReadResult::Missing;
		}
		if (!FFileHelper::LoadFileToString(Text, *Path) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) || !Json.IsValid())
		{
			OutError = FString::Printf(TEXT("%s is not valid JSON"), *Path);
			const FString Aside = MoveAside(Path);
			if (OutAside)
			{
				*OutAside = Aside;
			}
			return EReadResult::Bad;
		}
		OutJson = Json;
		return EReadResult::Ok;
	}

	bool LoadText(const FString& Path, FString& OutText)
	{
		if (GBackend.IsValid())
		{
			FString Error;
			const EReadResult Result = GBackend->Read(FPaths::GetCleanFilename(Path), OutText, Error);
			if (Result == EReadResult::Bad)
			{
				UE_LOG(LogTemp, Error, TEXT("SVSave: %s could not be read from %s: %s"), *FPaths::GetCleanFilename(Path), *GBackend->Describe(), *Error);
			}
			return Result == EReadResult::Ok;
		}
		return FFileHelper::LoadFileToString(OutText, *Path);
	}

	int32 VersionOf(const FJsonObject& Json)
	{
		double Version = 0.0;
		return Json.TryGetNumberField(TEXT("version"), Version) ? int32(Version) : 0;
	}
}
