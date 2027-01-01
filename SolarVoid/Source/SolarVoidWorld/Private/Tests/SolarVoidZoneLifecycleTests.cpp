#include "SVCueSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVRegionLifecycle.h"
#include "SVZoneActor.h"
#include "SVZoneGenerator.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags LifeTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVZoneLifecycleTest, "SolarVoid.World.Lifecycle", LifeTestFlags)
bool FSVZoneLifecycleTest::RunTest(const FString& Parameters)
{
	FSVGameData Data;
	TArray<FString> Errors;
	if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
	{
		AddError(TEXT("Data/ did not load"));
		return false;
	}
	FSVRegionLifecycle Life;
	Life.Init(Data, {});
	TestEqual(TEXT("every profile zone is tracked"), Life.GetZones().Num(), Data.Region.Width * Data.Region.Height);

	const FDateTime T0(2027, 1, 1, 12, 0, 0);
	for (const TPair<FZoneCoord, FSVZoneRuntimeState>& Pair : Life.GetZones())
	{
		TestEqual(TEXT("a new region starts by building every zone"), Pair.Value.State, EZoneState::Rebuilding);
	}
	for (const FZoneCoord& Coord : Data.Region.Coords())
	{
		Life.FinishRebuild(Coord, 0, EDeadZone::None, T0);
	}

	// Time scale divides every duration, the Fade included (owner ruling 2026-12-29).
	const FZoneCoord Town(1, 2);
	TestEqual(TEXT("(1,2) is a town in the profile"), Data.Region.TypeAt(Town), FName(TEXT("town")));
	const FSVZoneTiming Timing = Life.TimingFor(Town);
	TestEqual(TEXT("town lifetime is 24 h / time_scale"), Timing.LifetimeSeconds, 24.0 * 3600.0 / Data.Server.TimeScale, 1e-6);
	TestEqual(TEXT("fade is 10 min / time_scale"), Timing.FadeSeconds, 10.0 * 60.0 / Data.Server.TimeScale, 1e-6);
	TestEqual(TEXT("void is 30 min / time_scale"), Timing.VoidSeconds, 30.0 * 60.0 / Data.Server.TimeScale, 1e-6);

	auto At = [&](double Seconds) { return T0 + FTimespan::FromSeconds(Seconds); };
	auto StateAt = [&](const FZoneCoord& C, double Seconds)
	{
		const FSVZoneRuntimeState* Z = Life.Find(C);
		return SolarVoid::ZoneClock::StateAt(*Z, Data.Zones, Life.TimingFor(C), At(Seconds));
	};
	const double L = Timing.LifetimeSeconds;
	TestEqual(TEXT("fresh at the start"), StateAt(Town, 0.0), EZoneState::Fresh);
	TestEqual(TEXT("settled at 20%"), StateAt(Town, L * 0.20), EZoneState::Settled);
	TestEqual(TEXT("overrun at 60%"), StateAt(Town, L * 0.60), EZoneState::Overrun);
	TestEqual(TEXT("critical before the fade"), StateAt(Town, L - Timing.FadeSeconds - 1.0), EZoneState::Critical);
	TestEqual(TEXT("fade in the last 10 scaled minutes"), StateAt(Town, L - Timing.FadeSeconds + 1.0), EZoneState::Fade);
	TestEqual(TEXT("void right after the collapse"), StateAt(Town, L + 1.0), EZoneState::Void);
	TestEqual(TEXT("anchor never ages"), StateAt(FZoneCoord(2, 2), L * 100.0), EZoneState::Fresh);

	// Two neighbours with equal timers collapse in the same step.
	const FZoneCoord A(2, 3);
	const FZoneCoord B(3, 3);
	TestEqual(TEXT("(2,3) is a town"), Data.Region.TypeAt(A), FName(TEXT("town")));
	TestEqual(TEXT("(3,3) is also a town"), Data.Region.TypeAt(B), FName(TEXT("town")));
	Life.SetCollapseIn(A, 30.0, T0);
	Life.SetCollapseIn(B, 30.0, T0);
	FSVLifecycleEvents Before = Life.Step(At(29.0));
	TestFalse(TEXT("nothing collapses early"), Before.Collapsed.Contains(A) || Before.Collapsed.Contains(B));
	TestTrue(TEXT("both are fading"), Life.Find(A)->State == EZoneState::Fade && Life.Find(B)->State == EZoneState::Fade);
	FSVLifecycleEvents Collapse = Life.Step(At(30.0));
	TestTrue(TEXT("equal timers: both collapse in the same step"), Collapse.Collapsed.Contains(A) && Collapse.Collapsed.Contains(B));
	TestTrue(TEXT("both are Void"), Life.Find(A)->State == EZoneState::Void && Life.Find(B)->State == EZoneState::Void);

	// Void ends, the rebuild starts with the next generation, and Fresh begins when it is done.
	const int32 OldGeneration = Life.Find(A)->Generation;
	FSVLifecycleEvents Rebuild = Life.Step(At(30.0 + Timing.VoidSeconds));
	TestTrue(TEXT("both start rebuilding after the void"), Rebuild.RebuildStarted.Contains(A) && Rebuild.RebuildStarted.Contains(B));
	TestEqual(TEXT("next generation"), Life.Find(A)->Generation, OldGeneration + 1);
	Life.Step(At(1000.0 + Timing.VoidSeconds));
	TestEqual(TEXT("rebuilding lasts until generation finishes"), Life.Find(A)->State, EZoneState::Rebuilding);
	Life.FinishRebuild(A, 2, EDeadZone::None, At(2000.0));
	TestEqual(TEXT("fresh once rebuilt"), Life.Find(A)->State, EZoneState::Fresh);
	TestEqual(TEXT("new lifetime counts from the rebuild"), (Life.Find(A)->CollapseUtc - At(2000.0)).GetTotalSeconds(), L, 1e-3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVZoneRubbleActorTest, "SolarVoid.World.RubbleSameWithAndWithoutAnimation", LifeTestFlags)
bool FSVZoneRubbleActorTest::RunTest(const FString& Parameters)
{
	if (!FSVGameData::IsGlobalValid())
	{
		AddError(TEXT("game data invalid"));
		return false;
	}
	const FSVGameData& Data = FSVGameData::Get();
	TSharedPtr<FSVZoneLayout> Layout;
	for (int32 Generation = 1; Generation < 200 && !Layout.IsValid(); ++Generation)
	{
		FSVGenRequest Req;
		Req.WorldSeed = Data.Server.WorldSeed;
		Req.Coord = FZoneCoord(1, 2);
		Req.Generation = Generation;
		Req.ProfileType = TEXT("town");
		FSVZoneLayout L = FSVZoneGenerator::Generate(Data, Req);
		if (!L.Rubble.IsEmpty())
		{
			Layout = MakeShared<FSVZoneLayout>(MoveTemp(L));
		}
	}
	if (!Layout.IsValid())
	{
		AddError(TEXT("no collapsing cut building found"));
		return false;
	}

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	FSVZonePublicState State;
	State.Coord = Layout->Coord;
	State.ProfileType = Layout->ProfileType;
	State.Generation = Layout->Generation;
	State.Attempt = Layout->Attempt;
	State.State = EZoneState::Fresh;

	// One copy nobody watched (appears at rest), one that plays the whole collapse frame by frame.
	ASVZoneActor* Unwatched = World->SpawnActor<ASVZoneActor>(FVector::ZeroVector, FRotator::ZeroRotator);
	ASVZoneActor* Watched = World->SpawnActor<ASVZoneActor>(FVector::ZeroVector, FRotator::ZeroRotator);
	Unwatched->ServerApplyLayout(Layout, State);
	Unwatched->FinishBuildNow();
	Watched->ServerApplyLayout(Layout, State);
	Watched->FinishBuildNow();
	USVCueSubsystem* Cues = World->GetSubsystem<USVCueSubsystem>();
	const int32 HeardBefore = Cues ? Cues->TimesPlayed(SolarVoid::Cues::ZoneCollapse) : -1;
	Watched->PlayCollapseForTest(1.0 / 30.0);
	// M6.8: a watched collapse has sound and dust (GAME_SPEC 4.3); the one nobody watched made none.
	TestEqual(TEXT("nobody heard the unwatched collapse"), HeardBefore, 0);
	TestEqual(TEXT("the watched collapse played its cue once"), Cues ? Cues->TimesPlayed(SolarVoid::Cues::ZoneCollapse) : -1, 1);
	TestTrue(TEXT("the watched collapse raised dust"), Cues && Cues->GetEffectShapesShown() > 0);

	const TArray<FTransform> A = Unwatched->GetRubbleVisualTransforms();
	const TArray<FTransform> B = Watched->GetRubbleVisualTransforms();
	TestEqual(TEXT("same number of pieces"), A.Num(), B.Num());
	TestEqual(TEXT("one piece per rubble chunk"), A.Num(), Layout->Rubble.Num());
	int32 Different = 0;
	for (int32 K = 0; K < FMath::Min(A.Num(), B.Num()); ++K)
	{
		Different += A[K].Equals(B[K], 0.01) ? 0 : 1;
	}
	TestEqual(TEXT("animated and unanimated rubble end identical"), Different, 0);
	TestTrue(TEXT("both show the final state"), Unwatched->IsCollapseShownFinal() && Watched->IsCollapseShownFinal());

	const TArray<FTransform> Blockers = Unwatched->GetRubbleBlockerTransforms();
	int32 BlockerMismatch = Blockers.Num() == A.Num() ? 0 : 1;
	for (int32 K = 0; K < FMath::Min(A.Num(), Blockers.Num()); ++K)
	{
		BlockerMismatch += A[K].Equals(Blockers[K], 0.01) ? 0 : 1;
	}
	TestEqual(TEXT("collision shapes sit exactly where the rubble ends"), BlockerMismatch, 0);
	AddInfo(FString::Printf(TEXT("%d rubble pieces, collapse %.2f s, game-thread build %.1f ms"), A.Num(), Layout->CollapseDurationS(), Unwatched->GetLastBuildMs()));

	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

#endif
