#pragma once

#include "CoreMinimal.h"
#include "SVCharacterRecord.h"

/**
 * Player accounts on the server's disk: one JSON file per account (GAME_SPEC 11.4: characters, banks and memorials survive restarts).
 * Folder: -SVAccountsDir=<path>, else Saved/SolarVoid/Accounts. Files are written to a temporary name and then moved, so a crash
 * mid-write never leaves half an account.
 */
class SOLARVOIDNET_API FSVAccountStore
{
public:
	FSVAccountStore();

	const FString& GetDirectory() const { return Directory; }

	/** Account names are kept to letters, digits, '-' and '_' (at most 32). Empty if nothing usable is left. */
	static FString CleanName(const FString& Name);

	/** Loads the account, or returns false if it has no file. A corrupt file is logged, kept aside and treated as missing. */
	bool Load(const FString& Name, FSVAccount& OutAccount) const;
	bool Save(const FSVAccount& Account) const;

private:
	FString PathFor(const FString& Name) const;

	FString Directory;
};
