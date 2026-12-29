#include "Misc/AutomationTest.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "SVCharacter.h"
#include "SVGameData.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVPlayerCharacterFromDataTest, "SolarVoid.Player.CharacterUsesData", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FSVPlayerCharacterFromDataTest::RunTest(const FString& Parameters)
{
	if (!FSVGameData::IsGlobalValid())
	{
		AddError(TEXT("Data/ did not load"));
		return false;
	}
	const FSVPlayerData& P = FSVGameData::Get().Player;

	// A throwaway game world, so the character goes through its normal spawn path.
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	ASVCharacter* Character = World->SpawnActor<ASVCharacter>(FVector(0, 0, 200), FRotator::ZeroRotator);
	if (TestNotNull(TEXT("character spawns"), Character))
	{
		TestTrue(TEXT("character replicates"), Character->GetIsReplicated());
		TestEqual(TEXT("capsule radius from player.json"), static_cast<double>(Character->GetCapsuleComponent()->GetUnscaledCapsuleRadius()), P.CapsuleRadiusCm, 0.01);
		TestEqual(TEXT("capsule half height from player.json"), static_cast<double>(Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight()), P.CapsuleHalfHeightCm, 0.01);
		TestEqual(TEXT("walk speed from player.json"), static_cast<double>(Character->GetCharacterMovement()->MaxWalkSpeed), P.WalkSpeedMps * 100.0, 0.01);
		TestEqual(TEXT("camera at eye height"), Character->GetFirstPersonCamera()->GetRelativeLocation().Z, P.EyeHeightCm - P.CapsuleHalfHeightCm, 0.01);
		TestTrue(TEXT("camera follows control rotation (first person)"), Character->GetFirstPersonCamera()->bUsePawnControlRotation);

		const UStaticMeshComponent* Body = Character->FindComponentByClass<UStaticMeshComponent>();
		if (TestNotNull(TEXT("placeholder body exists"), Body))
		{
			TestNotNull(TEXT("placeholder mesh loaded from visuals.json"), Body->GetStaticMesh().Get());
			TestTrue(TEXT("owner does not see own body"), Body->bOwnerNoSee);
		}
	}

	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

#endif
