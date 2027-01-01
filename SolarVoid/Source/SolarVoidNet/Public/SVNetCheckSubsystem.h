#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SVBlockHash.h"
#include "SVZoneCoord.h"
#include "SVNetCheckSubsystem.generated.h"

/**
 * Automated multiplayer check, active only on a client started with -SVNetCheck (see Scripts/RunNetTest.ps1).
 * The local character walks in a circle through normal input; the subsystem watches the OTHER players'
 * characters and logs "SVNetCheck RESULT: PASS" once it has seen each expected remote player move.
 * Options: -SVNetCheckRemotes=1 -SVNetCheckSeconds=40 -SVNetCheckMinMoveCm=300 -SVNetCheckShot
 * -SVNetCheckZones=25 also requires that many zones rebuilt on this client with the server's layout hash (also at the end).
 * -SVNetCheckCollapseAt=10 asks the server (admin command) to collapse this player's zone after 10 s, through a full Fade.
 * -SVNetCheckExpectRespawn requires that this player is killed by a collapse and respawned with a new character.
 * M3:
 * -SVNetCheckLoop plays the core loop through real requests: knife, rifle and running heavy-melee kills on Echoes (each must raise
 *  the right attributes), picks up the Catalyst they drop, banks it in the Anchor, then checks 0 remaining is still playable,
 *  that dying at 0 leaves only the memorial, and that a granted character shows 99 remaining.
 * -SVNetCheckLogoutReset logs out in zone (3, 2) after arranging its collapse; -SVNetCheckExpectLoginDeath (same account, later)
 *  requires the next login to be a collapse death (GAME_SPEC 3.4).
 * M4:
 * -SVNetCheckRestart=setup|verify|final plays one phase of Scripts/RunRestartTest.ps1.
 * -SVNetCheckCheat plays a cheating client: every malformed request must be refused with no change.
 * -SVNetCheckPvp=A|B|C plays one role of the Anchor flag test (GAME_SPEC 10.1) with accounts netc0, netc1 and netc2.
 * M5:
 * -SVNetCheckBuild plays Scripts/RunBuildTest.ps1 (netc0 builds and blows up a tower, netc1 watches).
 * -SVNetCheckAnchorWipe=A|B plays Scripts/RunAnchorWipeTest.ps1.
 * -SVNetCheckPlotSun plays Scripts/RunPlotSunTest.ps1.
 * -SVBlockHashLog logs the blocking hash of every zone with structures once it settles (any mode).
 */
UCLASS()
class SOLARVOIDNET_API USVNetCheckSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	void Finish(bool bPassed, const FString& Reason);
	void TickLoop(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	void TickLogoutReset(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	void TickExpectLoginDeath(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	void LoopStep(int32 NewStep, const FString& Note);
	/** Melee or shoot the target Echo; returns true once it is dead. */
	bool FightEcho(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime, int32 Style);
	bool PickUpNear(class APlayerController* PC, class ASVCharacter* Body, const FVector& Where, float DeltaTime);
	/** M4 (-SVNetCheckPvp=A|B|C): the Anchor flag rules with three players (SVNetCheckPvp.cpp). */
	void TickPvp(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	/** Walks up to another player and swings the weapon in hand. True when a swing was sent. */
	bool SwingAt(class APlayerController* PC, class ASVCharacter* Body, class ASVCharacter* Other, float DeltaTime);
	FString PvpRole;
	/** M4 (-SVNetCheckCheat): malformed requests straight to the server; all must be refused (SVNetCheckCheat.cpp). */
	void TickCheat(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	bool bCheat = false;
	/** M4 (-SVNetCheckRestart=setup|verify|final): one phase of the restart test (SVNetCheckRestart.cpp). */
	void TickRestart(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	FString RestartRole;
	/** M5 (-SVNetCheckBuild): the five-storey tower check (SVNetCheckBuild.cpp). */
	void TickBuild(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	bool bBuild = false;
	bool BuildZoneSet = false;
	FZoneCoord BuildZone;
	int32 BuildCandidate = 0;
	int32 BuildTowerPieces = 0;
	int32 BuildCharges = 0;
	double BuildGroundZ = 0.0;
	double BuildGiveCooldown = 0.0;
	TMap<int32, double> BuildCharged;
	/** M5 owner ruling: charges hurt whoever is near, so after setting one the tester walks off until it has gone off. */
	double BuildRetreatUntil = -1.0;
	double BuildRetreatMoveUntil = -1.0;
	FVector BuildRetreatDir = FVector::ZeroVector;
	double BuildKeepAlive = 0.0;
	bool bBuildDied = false;
	double BuildGuard = 0.0;
	int32 BuildWalkWall = INDEX_NONE;
	double BuildWalkSince = 0.0;
	int64 BuildBytesStart = -1;
	double BuildBytesSeconds = 0.0;
	double BuildAvgKbps = 0.0;
	double BuildPeakKbps = 0.0;
	/** M5 (-SVNetCheckAnchorWipe=A|B): Echoes wipe out an Anchor plot (SVNetCheckAnchorWipe.cpp). */
	void TickAnchorWipe(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	FString WipeRole;
	/** M5 (-SVNetCheckPlotSun): plot expiry and sun damage on loose items (SVNetCheckPlotSun.cpp). */
	void TickPlotSun(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	bool bPlotSun = false;
	/** M6.4 crafting, stations, repair and upgrades (Scripts/RunCraftTest.ps1, SVNetCheckCraft.cpp). */
	bool bCraft = false;
	void TickCraft(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	/** M6.5 vehicles, fuel and the drone (Scripts/RunVehicleTest.ps1, SVNetCheckVehicle.cpp). */
	bool bVehicle = false;
	void TickVehicle(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	/** M6.6: survivors (-SVNetCheckSurvivor, Scripts/RunSurvivorTest.ps1). */
	bool bSurvivor = false;
	bool bLargeProbed = false;
	/** Vehicle ram step: seconds stuck with the throttle on, and seconds of reversing left to get free. */
	double VStuckS = 0.0;
	double VReverseS = 0.0;
	/** Build check: when to clear Echoes around the waiting body next. */
	double BuildClearAt = 0.0;
	/** M6.8: -SVNetCheckCues (Scripts/RunCueTest.ps1, SVNetCheckCues.cpp). */
	bool bCues = false;
	/** M7: download rate sums for the bot's minute report (kbps x seconds, seconds). */
	double BotKbpsSum = 0.0;
	double BotKbpsSamples = 0.0;
	void TickCues(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	/** M6.8 PvP check: when this client first saw PvP on (the pvp_on cue should follow). */
	double PvpOnSeenAt = -1.0;

	/** M7.4: -SVNetCheckBorder=cross|watch (Scripts/RunBorderTest.ps1, SVNetCheckBorder.cpp). */
	FString BorderRole;
	int32 BorderPortB = 0;
	bool bBorderCounted = false;
	int32 BorderVisit = 0;
	double BorderGhostMovedCm = 0.0;
	FVector BorderGhostLast = FVector::ZeroVector;
	int32 BorderSeen = 0;
	void TickBorder(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	/** M6.7: -SVNetCheckLargeZone (Scripts/RunLargeZoneTest.ps1). */
	bool bLargeZone = false;
	FVector LargeMark = FVector::ZeroVector;
	void TickLargeZone(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	void TickSurvivor(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	/** M6.3 weapons, durability, abilities and skills (Scripts/RunArsenalTest.ps1, SVNetCheckArsenal.cpp). */
	bool bArsenal = false;
	void TickArsenal(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	int32 ArsenalWeapon = 0;
	FVector ArsenalMark = FVector::ZeroVector;
	double ArsenalValue = 0.0;
	double ArsenalSkill = 0.0;
	FVector ArsenalWalkDir = FVector::ForwardVector;
	/** M6.2 zone tour (Scripts/RunTourTest.ps1, SVNetCheckTour.cpp). */
	bool bTour = false;
	void TickTour(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	bool bTourAsked = false;
	double TourSeenAt = -1.0;
	/** M6.1 stages check (Scripts/RunStagesTest.ps1). */
	bool bStages = false;
	void TickStages(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	int32 LivesBefore = 0;
	FVector KillSpot = FVector::ZeroVector;
	TSet<uint8> StagesSeen;
	bool bRespawnedInStages = false;
	bool bHadStagesTarget = false;
	double WipeCoreAt = -1.0;
	double FightLogSeconds = 0.0;
	double PlotClaimedAt = 0.0;
	FVector PlotStart = FVector::ZeroVector;
	FVector PlotCoreFrom = FVector::ZeroVector;
	double PlotRetreatUntil = -1.0;
	int32 PlotWallHealth = 0;
	FVector WipeBait = FVector::ZeroVector;
	int32 WipeChests = 0;
	int32 WipeLeft = 0;
	int32 WipeWaypoint = 0;
	int32 WipeTurned = 0;
	int32 WipeShots = 0;
	double WipeBrokenAt = -1.0;
	double WipeLastLure = 0.0;
	bool bHashLog = false;
	FSVBlockHashWatcher HashWatcher;
	/** M4 (-SVNetCheckBot=<index>): a bot that keeps playing for -SVNetCheckSeconds (SVNetCheckBot.cpp). */
	void TickBot(class APlayerController* PC, class ASVCharacter* Body, float DeltaTime);
	void BotActivity(int32 Next);
	int32 BotIndex = -1;
	int32 BotState = 0;
	int32 BotCycle = 0;
	int32 BotSocialStep = 0;
	int32 BotSwings = 0;
	double BotUpkeep = 0.0;
	double BotReport = 0.0;
	double BotAcceptCooldown = 0.0;
	FName BotWeapon;
	TWeakObjectPtr<class ASVCharacter> BotBody;
	TMap<FString, int32> BotCounts;
	int32 CheatIndex = 0;
	FString CheatBefore;
	bool bSawFlagFromC = false;
	double SwingLog = 0.0;
	double SidestepSeconds = 0.0;
	int32 SwingsSinceSidestep = 0;

	bool bLoop = false;
	bool bLogoutReset = false;
	bool bExpectLoginDeath = false;
	int32 Step = 0;
	double StepSeconds = 0.0;
	double ActionCooldown = 0.0;
	double NextRespawnAsk = 0.0;
	TWeakObjectPtr<AActor> Target;
	FVector LastTargetAt = FVector::ZeroVector;
	TArray<float> ProgressBefore;
	TArray<FString> LoopNotes;
	int32 TurnRequests = 0;
	double NearTargetSeconds = 0.0;
	double StrafeSign = 1.0;
	int32 CatalystBefore = 0;
	/** Seconds since the kill was seen (replicated progress arrives a little later); negative before. */
	double SettleSeconds = -1.0;
	/** Seconds until the loop may top up Health again during a fight. */
	double HealCooldown = 0.0;
	int32 CatalystCarried = 0;
	FVector StepStart = FVector::ZeroVector;
	void CountZones();
	void WatchLife();

	int32 ExpectedRemotes = 1;
	double DurationSeconds = 40.0;
	double TimeoutSeconds = 180.0;
	double MinMoveCm = 300.0;
	bool bScreenshot = false;
	int32 ExpectedZones = 0;
	int32 ZonesVerified = 0;
	int32 ZonesMismatched = 0;
	double CollapseAt = -1.0;
	bool bExpectRespawn = false;
	bool bCollapseSent = false;
	bool bRespawned = false;
	TWeakObjectPtr<APawn> FirstPawn;

	double WallSeconds = 0.0;
	double ActiveSeconds = 0.0;
	double NextReport = 0.0;
	bool bPassed = false;
	bool bScreenshotTaken = false;
	bool bFinished = false;

	TMap<TWeakObjectPtr<APawn>, FVector> RemoteStart;
	TMap<TWeakObjectPtr<APawn>, double> RemoteMaxMoved;
	FVector LocalStart = FVector::ZeroVector;
	double LocalMaxMoved = 0.0;

	/** People, animals and Echoes replicated to this client (M2): at least this many must be seen. */
	int32 ExpectedLife = 0;
	TMap<int64, FVector> LifeStart;
	TMap<int64, double> LifeMoved;
	int32 LifeEchoesSeen = 0;
	TSet<int64> LifeEchoIds;
	int32 LifeNow = 0;
	int32 LifeMovingCount() const;
};
