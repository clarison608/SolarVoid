#include "Misc/AutomationTest.h"
#include "SVGameMode.h"
#include "SVCharacter.h"
#include "SVPlayerController.h"
#include "SVRequestValidation.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVNetValidationTest, "SolarVoid.Net.RequestValidation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter)
bool FSVNetValidationTest::RunTest(const FString& Parameters)
{
	using namespace SolarVoid::Validation;

	TestTrue(TEXT("within reach"), IsWithinReach(FVector(0, 0, 0), FVector(300, 0, 0), 300.0));
	TestFalse(TEXT("out of reach"), IsWithinReach(FVector(0, 0, 0), FVector(300.1, 0, 0), 300.0));
	TestFalse(TEXT("negative reach never passes"), IsWithinReach(FVector(0, 0, 0), FVector(0, 0, 0), -1.0));

	TestTrue(TEXT("can afford"), CanAfford(10, 10));
	TestFalse(TEXT("cannot afford"), CanAfford(9, 10));
	TestFalse(TEXT("negative cost is rejected"), CanAfford(10, -5));

	const FGuid Owner = FGuid::NewGuid();
	TestTrue(TEXT("owner"), IsOwner(Owner, Owner));
	TestFalse(TEXT("not owner"), IsOwner(FGuid::NewGuid(), Owner));
	TestFalse(TEXT("invalid id never owns"), IsOwner(FGuid(), FGuid()));

	// 2 per second, burst 3: three at once pass, the fourth fails, one more passes after 0.5 s.
	FSVRateLimiter Limiter(2.0, 3.0);
	TestTrue(TEXT("burst 1"), Limiter.TryConsume(0.0));
	TestTrue(TEXT("burst 2"), Limiter.TryConsume(0.0));
	TestTrue(TEXT("burst 3"), Limiter.TryConsume(0.0));
	TestFalse(TEXT("burst exhausted"), Limiter.TryConsume(0.0));
	TestTrue(TEXT("refilled after 0.5 s"), Limiter.TryConsume(0.5));
	TestFalse(TEXT("time going backwards does not refill"), Limiter.TryConsume(0.1));

	// The game mode wires up the Solar Void player classes.
	const ASVGameMode* GameMode = GetDefault<ASVGameMode>();
	TestTrue(TEXT("default pawn is ASVCharacter"), GameMode->DefaultPawnClass.Get() == ASVCharacter::StaticClass());
	TestTrue(TEXT("player controller is ASVPlayerController"), GameMode->PlayerControllerClass.Get() == ASVPlayerController::StaticClass());
	return true;
}

#endif
