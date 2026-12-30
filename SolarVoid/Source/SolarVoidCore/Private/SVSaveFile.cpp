#include "SVSaveFile.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace SolarVoid::SaveFile
{
	bool Write(const FString& Path, const TSharedRef<FJsonObject>& Json, FString& OutError)
	{
		FString Text;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
		if (!FJsonSerializer::Serialize(Json, Writer))
		{
			OutError = TEXT("could not serialise");
			return false;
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
		if (!IFileManager::Get().FileExists(*Path))
		{
			return EReadResult::Missing;
		}
		FString Text;
		TSharedPtr<FJsonObject> Json;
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

	int32 VersionOf(const FJsonObject& Json)
	{
		double Version = 0.0;
		return Json.TryGetNumberField(TEXT("version"), Version) ? int32(Version) : 0;
	}
}
