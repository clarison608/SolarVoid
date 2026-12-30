#include "SVAccountStore.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SVGameData.h"
#include "SolarVoidNetLog.h"

FSVAccountStore::FSVAccountStore()
{
	FString Override;
	Directory = FParse::Value(FCommandLine::Get(), TEXT("SVAccountsDir="), Override) ? Override : FPaths::ProjectSavedDir() / TEXT("SolarVoid/Accounts");
}

FString FSVAccountStore::CleanName(const FString& Name)
{
	FString Out;
	for (const TCHAR C : Name)
	{
		if (FChar::IsAlnum(C) || C == TEXT('-') || C == TEXT('_'))
		{
			Out.AppendChar(C);
		}
		if (Out.Len() >= 32)
		{
			break;
		}
	}
	return Out;
}

FString FSVAccountStore::PathFor(const FString& Name) const
{
	return Directory / (Name.ToLower() + TEXT(".json"));
}

bool FSVAccountStore::Load(const FString& Name, FSVAccount& OutAccount) const
{
	const FString Path = PathFor(Name);
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		return false;
	}
	TSharedPtr<FJsonObject> Root;
	FString Error;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		Error = TEXT("not valid JSON");
	}
	else if (OutAccount.FromJson(*Root, FSVGameData::Get(), Error))
	{
		return true;
	}
	// Never silently overwrite a player's save: keep the bad file for inspection.
	const FString Aside = Path + FString::Printf(TEXT(".bad-%s"), *FDateTime::UtcNow().ToString(TEXT("%Y%m%d%H%M%S")));
	IFileManager::Get().Move(*Aside, *Path);
	UE_LOG(LogSolarVoidNet, Error, TEXT("Account save %s is unusable (%s); moved to %s"), *Path, *Error, *Aside);
	OutAccount = FSVAccount();
	return false;
}

bool FSVAccountStore::Save(const FSVAccount& Account) const
{
	FString Text;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
	if (!FJsonSerializer::Serialize(Account.ToJson(), Writer))
	{
		UE_LOG(LogSolarVoidNet, Error, TEXT("Could not write account %s to JSON"), *Account.Name);
		return false;
	}
	const FString Path = PathFor(Account.Name);
	const FString Temp = Path + TEXT(".tmp");
	if (!FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) || !IFileManager::Get().Move(*Path, *Temp, true, true))
	{
		UE_LOG(LogSolarVoidNet, Error, TEXT("Could not save account %s to %s"), *Account.Name, *Path);
		return false;
	}
	return true;
}
