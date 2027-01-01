#include "Components/CapsuleComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeRules.h"
#include "SVLifeSim.h"
#include "SVEchoStages.h"
#include "SVRegionNav.h"
#include "SVSeed.h"
#include "SVZoneGenerator.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags LifeTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;

	struct FDanger
	{
		int32 Stage = 0;
		double Biomass = 0.0;
		bool AtLeast(const FDanger& O) const { return Stage > O.Stage || (Stage == O.Stage && Biomass >= O.Biomass - 1e-6); }
		bool Above(const FDanger& O) const { return Stage > O.Stage || (Stage == O.Stage && Biomass > O.Biomass + 1e-6); }
		FString ToString() const { return FString::Printf(TEXT("stage %d (%.0f Biomass)"), Stage, Biomass); }
	};

	/** A few generated zones, the navigation over them and a life simulation, driven by a fake clock (no world). */
	struct FTestRegion
	{
		FSVGameData Data;
		FSVRegionNav Nav;
		FSVLifeSim Sim;
		TMap<FZoneCoord, TSharedPtr<FSVZoneLayout>> Layouts;
		TMap<FZoneCoord, FSVZoneRuntimeState> Zones;
		FDateTime Base = FDateTime(2027, 1, 1, 0, 0, 0);
		double T = 0.0;
		/** Unset: the real day/night clock. */
		TOptional<bool> FixedDay;
		/** M5 hooks: a base Core (when bCoreHere), and structure hits by Echoes. */
		bool bCoreHere = false;
		FVector CoreAt = FVector::ZeroVector;
		int32 StructureBlows = 0;
		double StructureDamage = 0.0;
		/** M6 hook: the nearest building (when bStructureHere). */
		bool bStructureHere = false;
		FVector StructureAt = FVector::ZeroVector;
		/** M6.6 hook: one loot box (when it holds something). */
		FVector LootAt = FVector::ZeroVector;
		FSVInventory LootBox;

		bool Load(FAutomationTestBase& Test)
		{
			TArray<FString> Errors;
			if (!Data.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), Errors))
			{
				Test.AddError(TEXT("Data/ did not load"));
				return false;
			}
			return true;
		}

		FName TypeAt(const FZoneCoord& C) const
		{
			const FName* Type = Data.Region.Types.Find(C);
			return Type ? *Type : FName(TEXT("town"));
		}

		void Build(const FZoneCoord& Min, int32 W, int32 H, int32 Generation, uint64 Secret)
		{
			Nav.Init(Data, Min, W, H);
			for (int32 Y = Min.Y; Y < Min.Y + H; ++Y)
			{
				for (int32 X = Min.X; X < Min.X + W; ++X)
				{
					const FZoneCoord C(X, Y);
					FSVGenRequest Req;
					Req.WorldSeed = Data.Server.WorldSeed;
					Req.Coord = C;
					Req.Generation = Generation;
					Req.ProfileType = TypeAt(C);
					Req.SecretSeed = Secret;
					TSharedPtr<FSVZoneLayout> L = MakeShared<FSVZoneLayout>(FSVZoneGenerator::Generate(Data, Req));
					Layouts.Add(C, L);
					Nav.SetZone(C, L, true);
					FSVZoneRuntimeState Z;
					Z.Coord = C;
					Z.ProfileType = Req.ProfileType;
					Z.Generation = Generation;
					Z.State = EZoneState::Fresh;
					const FSVZoneTiming Timing = FSVZoneTiming::For(Data, Z.ProfileType);
					Z.bPermanent = Timing.bPermanent;
					Z.CreatedUtc = Base;
					Z.CollapseUtc = Base + FTimespan::FromSeconds(Timing.LifetimeSeconds);
					Z.RebuildUtc = Z.CollapseUtc + FTimespan::FromSeconds(Timing.VoidSeconds);
					Zones.Add(C, Z);
				}
			}
			FSVLifeWorld World;
			World.ZoneState = [this](const FZoneCoord& C) { return StateOf(C); };
			World.ZoneGeneration = [this](const FZoneCoord& C) { const FSVZoneRuntimeState* Z = Zones.Find(C); return Z ? Z->Generation : INDEX_NONE; };
			World.IsDay = [this](double Time)
			{
				if (FixedDay.IsSet())
				{
					return FixedDay.GetValue();
				}
				const double Cycle = Data.Server.DayCycleMinutes * 60.0 / Data.Server.TimeScale;
				return SolarVoid::DayClock::IsDay(SolarVoid::DayClock::Phase(Base + FTimespan::FromSeconds(Time), Cycle), Data.Server.DayMinutes / Data.Server.DayCycleMinutes);
			};
			World.AnchorCore = [this](const FVector&, FVector& Out) { Out = CoreAt; return bCoreHere; };
			World.NearestStructure = [this](const FVector& At, double RadiusCm, FVector& Out)
			{
				Out = StructureAt;
				return bStructureHere && FVector::Dist2D(At, StructureAt) <= RadiusCm;
			};
			World.AttackStructure = [this](const FVector& Feet, const FVector&, double ReachCm, double Damage)
			{
				// Something to hit only next to the walls around the Core (6 m square).
				if (FVector::Dist2D(Feet, CoreAt) > 300.0 * 1.42 + ReachCm)
				{
					return false;
				}
				StructureBlows += 1;
				StructureDamage += Damage;
				return true;
			};
			World.FindLoot = [this](const FVector& At, double RadiusCm, FVector& Out)
			{
				Out = LootAt;
				return !LootBox.IsEmpty() && FVector::Dist2D(At, LootAt) <= RadiusCm;
			};
			World.TakeLoot = [this](const FVector& At, double ReachCm, FSVInventory& Into, int32 Slots, double Kg)
			{
				return FVector::Dist2D(At, LootAt) <= ReachCm ? FSVInventory::MoveAll(Data, LootBox, Into, Slots, Kg) : 0;
			};
			Sim.Init(Data, Nav, MoveTemp(World));
		}

		EZoneState StateOf(const FZoneCoord& C) const
		{
			const FSVZoneRuntimeState* Z = Zones.Find(C);
			if (!Z)
			{
				return EZoneState::Void;
			}
			return SolarVoid::ZoneClock::StateAt(*Z, Data.Zones, FSVZoneTiming::For(Data, Z->ProfileType), Base + FTimespan::FromSeconds(T));
		}

		void Populate(uint64 Seed)
		{
			for (const TPair<FZoneCoord, TSharedPtr<FSVZoneLayout>>& Pair : Layouts)
			{
				Sim.SpawnPopulation(*Pair.Value, Nav.GetGrid().ZoneOrigin(Pair.Key), SolarVoid::Seed::Combine(Seed, GetTypeHash(Pair.Key)), T);
			}
		}

		void RunUntil(double End, double Step, TFunctionRef<void()> EachStep)
		{
			while (T < End)
			{
				T = FMath::Min(End, T + Step);
				Sim.Tick(T);
				EachStep();
			}
		}

		/**
		 * How dangerous the zone is: its strongest Echo, by stage, then by Biomass (what it will be once its home
		 * limit lifts). Not a sum: with no food left, starving Echoes eat each other into fewer, larger ones (owner ruling).
		 */
		FDanger Danger() const
		{
			FDanger Out;
			Sim.ForEach([&](int32, const FSVLifeRecord& R)
			{
				if (R.IsEcho() && (R.Stage > Out.Stage || (R.Stage == Out.Stage && R.Biomass > Out.Biomass)))
				{
					Out.Stage = R.Stage;
					Out.Biomass = R.Biomass;
				}
			});
			return Out;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeDangerTest, "SolarVoid.Creatures.Life.DangerGrowsWithAge", LifeTestFlags)
bool FSVLifeDangerTest::RunTest(const FString& Parameters)
{
	// An untouched Town zone, alone (its borders closed), through its whole life with no players (M2 acceptance).
	FTestRegion R;
	if (!R.Load(*this))
	{
		return false;
	}
	const FZoneCoord Town(1, 2);
	R.Build(Town, 1, 1, 1, 777);
	R.Populate(31);
	const int32 People = R.Sim.Num();
	TestTrue(TEXT("the zone starts with people"), People > 10);
	TestEqual(TEXT("no Echo is ever placed at rebuild (GAME_SPEC 4.3 step 8)"), R.Sim.CountKind(ESVLifeKind::Echo), 0);

	const FSVZoneTiming Timing = FSVZoneTiming::For(R.Data, TEXT("town"));
	const double Life = Timing.LifetimeSeconds;
	const EZoneState Order[] = { EZoneState::Fresh, EZoneState::Settled, EZoneState::Overrun, EZoneState::Critical };
	TMap<EZoneState, FDanger> ThreatAtEnd;
	FDanger Previous;
	bool bNeverDrops = true;
	EZoneState Current = EZoneState::Fresh;
	FString OriginProblem;
	bool bOriginsOk = true;
	R.RunUntil(Life - Timing.FadeSeconds, 0.25, [&]()
	{
		const FDanger D = R.Danger();
		bNeverDrops &= D.AtLeast(Previous);
		Previous = D;
		EZoneState Now = R.StateOf(Town);
		if (Now != Current)
		{
			ThreatAtEnd.Add(Current, D);
			Current = Now;
		}
		if (bOriginsOk && !R.Sim.AuditOrigins(OriginProblem))
		{
			bOriginsOk = false;
		}
	});
	ThreatAtEnd.Add(Current, R.Danger());

	FString Report;
	for (const EZoneState S : Order)
	{
		Report += FString::Printf(TEXT("%s %s, "), SolarVoid::ZoneClock::StateName(S), *ThreatAtEnd.FindRef(S).ToString());
	}
	const FSVLifeStats& St = R.Sim.GetStats();
	AddInfo(FString::Printf(TEXT("strongest Echo at the end of each state: %s people %d, turned %d, eaten %d, Echoes eaten %d, Echoes left %d"),
		*Report, People, St.Turned, St.Eaten, St.EchoesEaten, R.Sim.CountKind(ESVLifeKind::Echo)));
	for (int32 K = 1; K < UE_ARRAY_COUNT(Order); ++K)
	{
		TestTrue(FString::Printf(TEXT("more dangerous at the end of %s than of %s"), SolarVoid::ZoneClock::StateName(Order[K]), SolarVoid::ZoneClock::StateName(Order[K - 1])),
			ThreatAtEnd.FindRef(Order[K]).AtLeast(ThreatAtEnd.FindRef(Order[K - 1])));
	}
	TestTrue(TEXT("the zone never got safer while nobody touched it"), bNeverDrops);
	TestTrue(TEXT("more dangerous at the end than after Fresh"), ThreatAtEnd.FindRef(EZoneState::Critical).Above(ThreatAtEnd.FindRef(EZoneState::Fresh)));
	TestTrue(TEXT("every Echo traces back to a person or animal, all the way through"), bOriginsOk);
	if (!bOriginsOk)
	{
		AddError(OriginProblem);
	}
	TestTrue(TEXT("every Echo came from turning"), R.Sim.CountKind(ESVLifeKind::Echo) <= St.Turned);
	TestEqual(TEXT("travel logic never exceeded the speed allowed"), St.SpeedViolations, 0);
	TestEqual(TEXT("nothing stood in deep water"), St.WaterViolations, 0);

	// A collapse deletes every record inside (GAME_SPEC 5.5).
	R.Sim.OnZoneCollapsed(Town);
	TestEqual(TEXT("collapse deletes everything inside"), R.Sim.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeNightTest, "SolarVoid.Creatures.Life.NightTurnsSlower", LifeTestFlags)
bool FSVLifeNightTest::RunTest(const FString& Parameters)
{
	// The same people by day and by night (M2 acceptance: people turn far more slowly at night).
	const double DayTurn = [&]()
	{
		FSVGameData D;
		TArray<FString> E;
		D.LoadFromDirectory(FSVGameData::DefaultDataDirectory(), E);
		return SolarVoid::Life::SecondsToTurn(D, true, false, 1.0);
	}();
	int32 TurnedByDay = 0;
	int32 TurnedByNight = 0;
	int32 Susceptible = 0;
	for (const bool bDay : { true, false })
	{
		FTestRegion R;
		if (!R.Load(*this))
		{
			return false;
		}
		R.FixedDay = bDay;
		R.Build(FZoneCoord(1, 2), 1, 1, 1, 777);
		R.Populate(31);
		if (bDay)
		{
			R.Sim.ForEach([&](int32, const FSVLifeRecord& Rec) { Susceptible += Rec.bResists ? 0 : 1; });
		}
		// Long enough for everyone by day (rate at least 0.7): 1 / 0.7 of the day time, plus a margin.
		R.RunUntil(DayTurn * 1.6, 0.25, []() {});
		const int32 Turned = R.Sim.GetStats().Turned + R.Sim.GetStats().Eaten;
		(bDay ? TurnedByDay : TurnedByNight) = Turned;
		if (!bDay)
		{
			TestEqual(TEXT("at night nobody turns in the time everyone turns by day"), R.Sim.GetStats().Turned, 0);
			R.RunUntil(DayTurn * 10.0 * 1.6, 0.5, []() {});
			TestTrue(TEXT("at night they still turn, about 10x later"), R.Sim.GetStats().Turned > 0);
		}
	}
	AddInfo(FString::Printf(TEXT("%d susceptible people and animals; turned or eaten after %.0f s: day %d, night %d"), Susceptible, DayTurn * 1.6, TurnedByDay, TurnedByNight));
	TestEqual(TEXT("by day everyone susceptible has turned (or been eaten after the first turned)"), TurnedByDay, Susceptible);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeTravelTest, "SolarVoid.Creatures.Life.NoOverspeedNoWater", LifeTestFlags)
bool FSVLifeTravelTest::RunTest(const FString& Parameters)
{
	// A 3x3 block around a zone with water, everyone turned, chasing noises all over (including over water) for 10 minutes.
	FTestRegion R;
	if (!R.Load(*this))
	{
		return false;
	}
	FZoneCoord WaterZone(INDEX_NONE, INDEX_NONE);
	int32 WaterGeneration = 1;
	for (int32 Gen = 1; Gen < 40 && WaterZone.X == INDEX_NONE; ++Gen)
	{
		for (const TPair<FZoneCoord, FName>& Pair : R.Data.Region.Types)
		{
			const bool bInner = Pair.Key.X > R.Data.Region.OriginX && Pair.Key.Y > R.Data.Region.OriginY
				&& Pair.Key.X < R.Data.Region.OriginX + R.Data.Region.Width - 1 && Pair.Key.Y < R.Data.Region.OriginY + R.Data.Region.Height - 1;
			if (!bInner || (Pair.Value != TEXT("wilderness") && Pair.Value != TEXT("rural")))
			{
				continue;
			}
			FSVGenRequest Req;
			Req.WorldSeed = R.Data.Server.WorldSeed;
			Req.Coord = Pair.Key;
			Req.Generation = Gen;
			Req.ProfileType = Pair.Value;
			Req.SecretSeed = 5;
			if (FSVZoneGenerator::Generate(R.Data, Req).bHasWater)
			{
				WaterZone = Pair.Key;
				WaterGeneration = Gen;
				break;
			}
		}
	}
	if (WaterZone.X == INDEX_NONE)
	{
		AddError(TEXT("no inner wilderness or rural zone with water found"));
		return false;
	}
	R.Build(FZoneCoord(WaterZone.X - 1, WaterZone.Y - 1), 3, 3, WaterGeneration, 5);
	R.Populate(77);
	TArray<int32> People;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec) { People.Add(Index); });
	for (const int32 Index : People)
	{
		R.Sim.TurnNow(Index, 0.0);
	}
	const int32 Echoes = R.Sim.CountKind(ESVLifeKind::Echo);
	TestTrue(TEXT("plenty of Echoes"), Echoes > 20);

	const FVector Origin = R.Nav.GetGrid().ZoneOrigin(FZoneCoord(WaterZone.X - 1, WaterZone.Y - 1));
	const double SpanCm = R.Nav.GetGrid().ZoneSizeCm() * 3.0;
	FSVRandom Rng(99);
	int32 InWater = 0;
	int32 Samples = 0;
	double NextNoise = 0.0;
	R.RunUntil(600.0, 0.25, [&]()
	{
		if (R.T >= NextNoise)
		{
			NextNoise = R.T + 10.0;
			// Loud noises anywhere, often across the lake: Echoes must go round or give up.
			R.Sim.ReportNoise(Origin + FVector(Rng.NextUnit() * SpanCm, Rng.NextUnit() * SpanCm, 0.0), 40000.0, R.T);
		}
		R.Sim.ForEach([&](int32, const FSVLifeRecord& Rec)
		{
			++Samples;
			InWater += R.Nav.IsDeepWaterAt(Rec.Position) ? 1 : 0;
		});
	});
	const FSVLifeStats& St = R.Sim.GetStats();
	AddInfo(FString::Printf(TEXT("water zone %s gen %d: %d Echoes, %d travel updates, %d position samples, max speed ratio %.3f, longest tick %.2f ms"),
		*WaterZone.ToString(), WaterGeneration, Echoes, St.TravelUpdates, Samples, St.MaxSpeedRatio, St.LongestTickMs));
	TestTrue(TEXT("Echoes travelled"), St.TravelUpdates > Echoes * 5);
	TestEqual(TEXT("no Echo moved further than StageSpeed x 0.5 x elapsed"), St.SpeedViolations, 0);
	TestTrue(TEXT("max distance ratio within the limit"), St.MaxSpeedRatio <= 1.0 + 1e-6);
	TestEqual(TEXT("no move ended in deep water"), St.WaterViolations, 0);
	TestEqual(TEXT("no Echo ever stood in deep water"), InWater, 0);

	// Every route leg is clear and never touches deep water, sampled every 50 cm.
	int32 Routes = 0;
	int32 WetLegs = 0;
	for (int32 K = 0; K < 300; ++K)
	{
		FVector A, B;
		if (!R.Nav.RandomPassableNear(Origin + FVector(SpanCm, SpanCm, 0.0) * 0.5, SpanCm * 0.5, Rng, A) || !R.Nav.RandomPassableNear(Origin + FVector(SpanCm, SpanCm, 0.0) * 0.5, SpanCm * 0.5, Rng, B))
		{
			continue;
		}
		TArray<FVector> Path;
		if (!R.Nav.FindPath(A, B, R.Data.Echoes.Sim.PathMaxNodes * 4, Path))
		{
			continue;
		}
		++Routes;
		FVector From = A;
		for (const FVector& To : Path)
		{
			const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector::Dist2D(From, To) / 50.0));
			for (int32 S = 0; S <= Steps; ++S)
			{
				if (R.Nav.IsDeepWaterAt(FMath::Lerp(From, To, double(S) / Steps)))
				{
					++WetLegs;
					break;
				}
			}
			From = To;
		}
	}
	AddInfo(FString::Printf(TEXT("%d random routes checked"), Routes));
	TestTrue(TEXT("routes were found"), Routes > 100);
	TestEqual(TEXT("no route crosses deep water"), WetLegs, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeHungerTest, "SolarVoid.Creatures.Life.HungerAndPacks", LifeTestFlags)
bool FSVLifeHungerTest::RunTest(const FString& Parameters)
{
	// Owner rulings: Echoes eat each other only when starving with no other food; never die of hunger; smaller ones keep away from larger ones.
	FTestRegion R;
	if (!R.Load(*this))
	{
		return false;
	}
	R.FixedDay = false; // people turn slowly: they stay food
	R.Build(FZoneCoord(1, 2), 1, 1, 1, 777);
	R.Populate(31);
	int32 PersonA = INDEX_NONE;
	int32 PersonB = INDEX_NONE;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec)
	{
		if (Rec.Kind == ESVLifeKind::Person && PersonA == INDEX_NONE) { PersonA = Index; }
		else if (Rec.Kind == ESVLifeKind::Person && PersonB == INDEX_NONE) { PersonB = Index; }
	});
	const uint64 A = R.Sim.TurnNow(PersonA, 0.0);
	const uint64 B = R.Sim.TurnNow(PersonB, 0.0);
	// Put the two Echoes side by side, both starving, with people still around.
	FSVLifeRecord* EA = R.Sim.Find(A);
	FSVLifeRecord* EB = R.Sim.Find(B);
	R.Sim.MoveTo(R.Sim.IndexOf(B), EA->Position + FVector(100.0, 0.0, 0.0), -1.0);
	EA->Hunger = 0.0f;
	EB->Hunger = 0.0f;
	R.Sim.Think(R.Sim.IndexOf(A), 0.0, [](const FVector&, const FVector&) { return false; });
	const FSVLifeRecord* AfterA = R.Sim.Find(A);
	const FSVLifeRecord* Target = AfterA ? R.Sim.Find(AfterA->TargetId) : nullptr;
	TestTrue(TEXT("a starving Echo with people in reach hunts people, not the Echo beside it"), Target && !Target->IsEcho());

	// Remove every other source of food: now it turns on the other Echo.
	TArray<int32> Prey;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec) { if (!Rec.IsEcho()) { Prey.Add(Index); } });
	for (const int32 Index : Prey)
	{
		R.Sim.TurnNow(Index, 0.0);
	}
	TArray<int32> Others;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec) { if (Rec.Id != A && Rec.Id != B) { Others.Add(Index); } });
	for (const int32 Index : Others)
	{
		// Far away: out of reach.
		R.Sim.MoveTo(Index, R.Sim.Find(A)->Position + FVector(20000.0, 20000.0, 0.0), -1.0);
	}
	R.Sim.Find(A)->Hunger = 1.0f;
	R.Sim.Think(R.Sim.IndexOf(A), 0.0, [](const FVector&, const FVector&) { return false; });
	TestNotEqual(TEXT("a hungry (not starving) Echo leaves other Echoes alone"), R.Sim.Find(A)->TargetId, B);
	R.Sim.Find(A)->Hunger = 0.0f;
	R.Sim.Find(A)->Mind = ESVMind::Idle;
	R.Sim.Think(R.Sim.IndexOf(A), 0.0, [](const FVector&, const FVector&) { return false; });
	TestEqual(TEXT("a starving Echo with no other food goes for the other Echo"), R.Sim.Find(A)->TargetId, B);

	// Starving for a long time never kills.
	R.Sim.Find(B)->Hunger = 0.0f;
	R.Sim.AdvanceNeeds(R.Sim.IndexOf(B), 100000.0);
	TestTrue(TEXT("an Echo does not die of hunger"), R.Sim.Find(B) != nullptr && R.Sim.Find(B)->Hunger == 0.0f);

	// A smaller Echo keeps away from a larger one.
	FSVLifeRecord* Big = R.Sim.Find(A);
	FSVLifeRecord* Small = R.Sim.Find(B);
	Big->Biomass = 50.0f;
	Big->bEscapedHome = true;
	R.Sim.UpdateStage(*Big); // as the game does: stages only change through UpdateStage
	TestEqual(TEXT("50 Biomass, escaped: stage 3"), int32(Big->Stage), 3);
	Small->Hunger = R.Data.Echoes.Sim.HungerMax;
	Small->Mind = ESVMind::Idle;
	R.Sim.MoveTo(R.Sim.IndexOf(B), Big->Position + FVector(300.0, 0.0, 0.0), -1.0);
	R.Sim.Think(R.Sim.IndexOf(B), 0.0, [](const FVector&, const FVector&) { return false; });
	TestEqual(TEXT("a smaller Echo backs away from a larger one"), uint8(R.Sim.Find(B)->Mind), uint8(ESVMind::Flee));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeCoreTest, "SolarVoid.Creatures.Life.EchoesAndCores", LifeTestFlags)
bool FSVLifeCoreTest::RunTest(const FString& Parameters)
{
	// Owner ruling (M5): inside an Anchor every Echo is drawn to the base Core, unless a player or a living person is near
	// (animals are just animals); and with no players about, Echoes still break what walls them off (travel logic, 5.5 step 6).
	FTestRegion R;
	if (!R.Load(*this))
	{
		return false;
	}
	R.FixedDay = false;
	R.Build(FZoneCoord(1, 2), 1, 1, 1, 778);
	R.Populate(32);
	int32 First = INDEX_NONE;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec) { if (Rec.Kind == ESVLifeKind::Person && First == INDEX_NONE) { First = Index; } });
	if (!TestTrue(TEXT("the zone has people"), First != INDEX_NONE))
	{
		return false;
	}
	const uint64 E = R.Sim.TurnNow(First, 0.0);
	// Everyone else out of the way: people far off, animals far off.
	TArray<int32> Others;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec) { if (Rec.Id != E) { Others.Add(Index); } });
	const FVector Here = R.Sim.Find(E)->Position;
	for (const int32 Index : Others)
	{
		R.Sim.MoveTo(Index, Here + FVector(30000.0, 30000.0, 0.0), -1.0);
	}
	auto Think = [&]()
	{
		R.Sim.Think(R.Sim.IndexOf(E), 0.0, [](const FVector&, const FVector&) { return false; });
		return *R.Sim.Find(E);
	};
	R.CoreAt = Here + FVector(1500.0, 0.0, 0.0);
	R.Sim.Find(E)->Hunger = R.Data.Echoes.Sim.HungerMax; // full: not hunting

	R.bCoreHere = false;
	TestFalse(TEXT("outside an Anchor an Echo is not drawn to a Core"), Think().bCoreTarget);

	R.bCoreHere = true;
	FSVLifeRecord After = Think();
	TestTrue(TEXT("in an Anchor, a full (not hungry) Echo with nobody near goes for the Core"), After.bCoreTarget && After.Mind == ESVMind::Investigate && FVector::Dist2D(After.Goal, R.CoreAt) < 1.0);

	int32 Person = INDEX_NONE;
	int32 Animal = INDEX_NONE;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec)
	{
		if (Rec.Kind == ESVLifeKind::Person && Person == INDEX_NONE) { Person = Index; }
		if (Rec.Kind == ESVLifeKind::Animal && Animal == INDEX_NONE) { Animal = Index; }
	});
	if (Person != INDEX_NONE)
	{
		const FVector Back = R.Sim.At(Person).Position;
		R.Sim.MoveTo(Person, Here + FVector(500.0, 300.0, 0.0), -1.0);
		TestFalse(TEXT("a living person nearby keeps the Echo off the Core"), Think().bCoreTarget);
		R.Sim.MoveTo(Person, Back, -1.0);
	}
	if (Animal != INDEX_NONE)
	{
		const FVector Back = R.Sim.At(Animal).Position;
		R.Sim.MoveTo(Animal, Here + FVector(500.0, 300.0, 0.0), -1.0);
		TestTrue(TEXT("an animal nearby does not keep the Echo off the Core"), Think().bCoreTarget);
		R.Sim.MoveTo(Animal, Back, -1.0);
	}
	else
	{
		AddWarning(TEXT("no animal in this zone: the animal case was not checked"));
	}
	R.Sim.SetPlayers({ FSVLifePlayer{ Here + FVector(800.0, 0.0, 0.0), TEXT("player") } });
	TestFalse(TEXT("a player nearby keeps the Echo off the Core"), Think().bCoreTarget);
	R.Sim.SetPlayers({});

	// Wall the Core in (a 6 m square nobody can walk through) and let the travel logic run with no actors and no players.
	const FZoneCoord Zone(1, 2);
	const FVector Local = (R.CoreAt - R.Nav.GetGrid().ZoneOrigin(Zone)) / 100.0;
	R.Nav.SetZoneObstacles(Zone, { FBox2D(FVector2D(Local.X - 3.0, Local.Y - 3.0), FVector2D(Local.X + 3.0, Local.Y + 3.0)) }, {});
	const double StartD = FVector::Dist2D(R.Sim.Find(E)->Position, R.CoreAt);
	R.RunUntil(R.T + 120.0, 0.5, [] {});
	const FSVLifeRecord* Late = R.Sim.Find(E);
	const double EndD = Late ? FVector::Dist2D(Late->Position, R.CoreAt) : StartD;
	AddInfo(FString::Printf(TEXT("Echo from %.1f m to %.1f m off the Core; %d blow(s) on the walls, %.0f damage"), StartD / 100.0, EndD / 100.0, R.StructureBlows, R.StructureDamage));
	TestTrue(TEXT("with no route the Echo still closes in on the walled-in Core"), EndD < StartD - 500.0);
	TestTrue(TEXT("and, with no actor and no player about, hits the walls in its way"), R.StructureBlows > 0 && R.StructureDamage > 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeHighStagesTest, "SolarVoid.Creatures.Life.EchoStages4To6", LifeTestFlags)
bool FSVLifeHighStagesTest::RunTest(const FString& Parameters)
{
	// M6.1 (GAME_SPEC 5.1, 5.3, 6.3): stages 4-6, the per-zone Warden and Apex limits, Wardens commanding, Brutes through
	// walls, the Apex going for buildings, and the heavy rifle against the big stages.
	FTestRegion R;
	if (!R.Load(*this))
	{
		return false;
	}
	R.FixedDay = false;
	const FZoneCoord Zone(1, 2);
	R.Build(Zone, 1, 1, 1, 991);
	// A home zone in its last seconds is Critical: the home limit allows every stage (echoes.json home_stage_limits).
	{
		FSVZoneRuntimeState& Z = R.Zones[Zone];
		const FSVZoneTiming Timing = FSVZoneTiming::For(R.Data, Z.ProfileType);
		Z.bPermanent = false;
		Z.CollapseUtc = R.Base + FTimespan::FromSeconds(10.0);
		Z.CreatedUtc = Z.CollapseUtc - FTimespan::FromSeconds(Timing.LifetimeSeconds);
		Z.RebuildUtc = Z.CollapseUtc + FTimespan::FromSeconds(Timing.VoidSeconds);
	}
	TestEqual(TEXT("the home zone is Critical"), int32(R.StateOf(Zone)), int32(EZoneState::Critical));
	R.Populate(77);
	TArray<int32> People;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec) { if (Rec.Kind == ESVLifeKind::Person) { People.Add(Index); } });
	if (!TestTrue(TEXT("the zone has at least 9 people"), People.Num() >= 9))
	{
		return false;
	}
	const FSVEchoData& E = R.Data.Echoes;
	TestEqual(TEXT("all six stages are enabled"), E.MaxStageEnabled, 6);
	TArray<uint64> Echoes;
	for (int32 I = 0; I < 7; ++I)
	{
		Echoes.Add(R.Sim.TurnNow(People[I], 0.0));
	}
	// Five fed to Apex size at home, then one more that has escaped.
	TMap<int32, int32> ByStage;
	for (int32 I = 0; I < 6; ++I)
	{
		FSVLifeRecord& Rec = *R.Sim.Find(Echoes[I]);
		Rec.Home = Zone;
		Rec.bEscapedHome = I == 5;
		Rec.Biomass = float(E.Stages.Last().Biomass + 10.0);
		R.Sim.UpdateStage(Rec);
		ByStage.FindOrAdd(Rec.Stage) += Rec.bEscapedHome ? 0 : 1;
		if (Rec.bEscapedHome)
		{
			TestEqual(TEXT("an escaped Echo is not held by its home zone's limits"), int32(Rec.Stage), 6);
		}
	}
	TestEqual(TEXT("one Apex of its own (max_apex_per_zone)"), ByStage.FindRef(6), E.MaxApexPerZone);
	TestEqual(TEXT("three Wardens of its own (max_wardens_per_zone)"), ByStage.FindRef(5), E.MaxWardensPerZone);
	TestEqual(TEXT("the fifth waits as a Brute, Biomass kept"), ByStage.FindRef(4), 1);
	TestTrue(TEXT("held promotions are counted"), R.Sim.GetStats().BossCapsHeld >= 2);

	// Everyone else well away so only what is set up here matters.
	TArray<int32> Others;
	TSet<uint64> Mine(Echoes);
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord& Rec) { if (!Mine.Contains(Rec.Id) && Rec.Id != R.Sim.At(People[8]).Id) { Others.Add(Index); } });
	const FVector Here = R.Sim.Find(Echoes[0])->Position;
	for (const int32 Index : Others)
	{
		R.Sim.MoveTo(Index, Here + FVector(40000.0, 40000.0, 0.0), -1.0);
	}
	auto Place = [&](uint64 Id, const FVector& At, int32 Stage)
	{
		FSVLifeRecord& Rec = *R.Sim.Find(Id);
		R.Sim.MoveTo(R.Sim.IndexOf(Id), At, -1.0);
		Rec.bEscapedHome = true;
		Rec.Biomass = float(E.StageDef(Stage).Biomass + 1.0);
		R.Sim.UpdateStage(Rec);
		Rec.Hunger = float(E.Sim.HungerMax);
		Rec.Mind = ESVMind::Idle;
		Rec.TargetId = 0;
		Rec.TargetPlayer = INDEX_NONE;
		Rec.BusyUntil = 0.0;
		return R.Sim.IndexOf(Id);
	};
	auto Think = [&](uint64 Id, double Now)
	{
		R.Sim.Think(R.Sim.IndexOf(Id), Now, [](const FVector&, const FVector&) { return false; });
		return *R.Sim.Find(Id);
	};
	for (int32 I = 2; I < 6; ++I)
	{
		Place(Echoes[I], Here + FVector(30000.0, -30000.0 + I * 3000.0, 0.0), 1);
	}

	// Wardens command (GAME_SPEC 5.1): a small Echo near a hunting Warden takes up its hunt; near a hunting Brute it does not.
	const uint64 Prey = R.Sim.At(People[8]).Id;
	R.Sim.MoveTo(R.Sim.IndexOf(Prey), Here + FVector(3000.0, 0.0, 0.0), -1.0);
	const int32 Lead = Place(Echoes[0], Here, 5);
	R.Sim.At(Lead).Mind = ESVMind::Hunt;
	R.Sim.At(Lead).TargetId = Prey;
	Place(Echoes[1], Here + FVector(0.0, 1500.0, 0.0), 1);
	FSVLifeRecord Small = Think(Echoes[1], 10.0);
	TestTrue(TEXT("a small Echo near a hunting Warden joins its hunt"), Small.bCommanded && Small.Mind == ESVMind::Hunt && Small.TargetId == Prey);
	Place(Echoes[0], Here, 4);
	R.Sim.At(R.Sim.IndexOf(Echoes[0])).Mind = ESVMind::Hunt;
	R.Sim.At(R.Sim.IndexOf(Echoes[0])).TargetId = Prey;
	Place(Echoes[1], Here + FVector(0.0, 1500.0, 0.0), 1);
	Small = Think(Echoes[1], 20.0);
	TestFalse(TEXT("a Brute does not command"), Small.bCommanded);

	// The Apex, with nothing to hunt, goes for the nearest building; a Warden does not.
	R.Sim.MoveTo(R.Sim.IndexOf(Prey), Here + FVector(-35000.0, 35000.0, 0.0), -1.0);
	Place(Echoes[1], Here + FVector(30000.0, 30000.0, 0.0), 1);
	R.bStructureHere = true;
	R.StructureAt = Here + FVector(2000.0, 0.0, 0.0);
	Place(Echoes[0], Here, 5);
	TestFalse(TEXT("a Warden does not go for buildings"), Think(Echoes[0], 30.0).bRazeTarget);
	Place(Echoes[0], Here, 6);
	const FSVLifeRecord Apex = Think(Echoes[0], 40.0);
	TestTrue(TEXT("an idle Apex goes for the nearest building"), Apex.bRazeTarget && Apex.Mind == ESVMind::Investigate && FVector::Dist2D(Apex.Goal, R.StructureAt) < 1.0);
	R.bStructureHere = false;

	// Brutes come through walls for a player in sight (GAME_SPEC 5.1); a stage 3 gives up a player it cannot reach.
	const FVector Local = (Here - R.Nav.GetGrid().ZoneOrigin(Zone)) / 100.0 + FVector(15.0, 0.0, 0.0);
	R.Nav.SetZoneObstacles(Zone, { FBox2D(FVector2D(Local.X - 3.0, Local.Y - 3.0), FVector2D(Local.X + 3.0, Local.Y + 3.0)) }, {});
	const FVector Shut = R.Nav.GetGrid().ZoneOrigin(Zone) + FVector(Local.X, Local.Y, 0.0) * 100.0;
	R.Sim.SetPlayers({ FSVLifePlayer{ Shut, TEXT("player") } });
	for (const int32 Stage : { 3, 4 })
	{
		const int32 Index = Place(Echoes[0], Here, Stage);
		FSVLifeRecord& Rec = R.Sim.At(Index);
		Rec.Mind = ESVMind::Hunt;
		Rec.TargetPlayer = 0;
		Rec.Goal = Shut;
		Rec.Route.Reset();
		Rec.bWalledIn = false;
		R.Sim.EnsureRoute(Index);
		const FSVLifeRecord& After = R.Sim.At(Index);
		AddInfo(FString::Printf(TEXT("stage %d: walled=%d mind=%d route=%d points, %.1f m to the player, passable there=%d"), Stage, After.bWalledIn ? 1 : 0, int32(After.Mind),
			After.Route.Num(), FVector::Dist2D(After.Position, Shut) / 100.0, R.Nav.IsPassable(Shut) ? 1 : 0));
		if (Stage == 3)
		{
			TestTrue(TEXT("a stage 3 takes the route to the wall and does not go through"), !After.bWalledIn && After.Route.Num() > 0);
		}
		else
		{
			TestTrue(TEXT("a Brute goes straight through the walls for a shut-in player"), After.bWalledIn && After.Mind == ESVMind::Hunt && After.Route.Num() == 0);
		}
	}
	R.Sim.SetPlayers({});
	TestTrue(TEXT("walls take more from bigger stages"), E.StageDef(6).StructureMultiplier > E.StageDef(4).StructureMultiplier && E.StageDef(4).StructureMultiplier > E.StageDef(3).StructureMultiplier);
	TestTrue(TEXT("only the Apex can drop a life"), E.StageDef(6).LifeDropChance > 0.0 && E.StageDef(5).LifeDropChance == 0.0);

	// The heavy rifle (GAME_SPEC 8.1: for Stage 4 and above): seconds to kill on body hits, rifle against heavy rifle.
	const FSVWeaponDef* Rifle = R.Data.Weapons.Find(TEXT("rifle"));
	const FSVWeaponDef* Heavy = R.Data.Weapons.Find(TEXT("heavy_rifle"));
	if (TestNotNull(TEXT("rifle"), Rifle) && TestNotNull(TEXT("heavy rifle"), Heavy))
	{
		for (const int32 Stage : { 4, 5, 6 })
		{
			auto Rounds = [&](const FSVWeaponDef& W) { return FMath::CeilToDouble(E.StageDef(Stage).HP / SolarVoid::Echo::DamageTaken(E, Stage, W.Damage, false)); };
			auto Seconds = [&](const FSVWeaponDef& W) { return (Rounds(W) - 1.0) / W.RatePerS; };
			AddInfo(FString::Printf(TEXT("stage %d %s: rifle %.0f rounds %.1f s, heavy rifle %.0f rounds %.1f s"), Stage, *E.StageDef(Stage).Name,
				Rounds(*Rifle), Seconds(*Rifle), Rounds(*Heavy), Seconds(*Heavy)));
			TestTrue(*FString::Printf(TEXT("the heavy rifle needs fewer rounds than the rifle against stage %d"), Stage), Rounds(*Heavy) < Rounds(*Rifle));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeLevelTest, "SolarVoid.Creatures.Life.LevelChangePreservesEcho", LifeTestFlags)
bool FSVLifeLevelTest::RunTest(const FString& Parameters)
{
	// Record -> actor (Full level) -> record: the Echo is the same individual (M2 acceptance).
	if (!FSVGameData::IsGlobalValid())
	{
		AddError(TEXT("game data not loaded"));
		return false;
	}
	FSVLifeRecord Rec;
	Rec.Id = 4242;
	Rec.Kind = ESVLifeKind::Echo;
	Rec.Stage = 2;
	Rec.Biomass = 17.5f;
	Rec.Health = 80.0f;
	Rec.Hunger = 33.0f;
	Rec.OriginId = 99;
	Rec.OriginKind = ESVLifeKind::Animal;
	Rec.Home = FZoneCoord(3, 1);
	Rec.HomeGeneration = 4;
	Rec.bEscapedHome = true;
	Rec.Position = FVector(1000.0, 2000.0, 0.0);
	const FSVLifeRecord Before = Rec;

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	double Radius = 0.0;
	double Half = 0.0;
	ASVLifeCharacter::BodySize(uint8(Rec.Kind), Rec.Stage, Radius, Half);
	ASVLifeCharacter* Actor = World->SpawnActor<ASVLifeCharacter>(Rec.Position + FVector(0.0, 0.0, Half), FRotator::ZeroRotator);
	TestNotNull(TEXT("actor spawned"), Actor);
	if (Actor)
	{
		Actor->ServerSetLook(Rec);
		TestEqual(TEXT("actor shows the record"), Actor->GetRecordId(), Rec.Id);
		TestEqual(TEXT("actor stage"), Actor->GetLook().Stage, Rec.Stage);
		TestEqual(TEXT("capsule from data for its stage"), double(Actor->GetCapsuleComponent()->GetUnscaledCapsuleRadius()), FSVGameData::Get().Echoes.StageDef(Rec.Stage).CapsuleRadiusCm, 0.01);
		TestEqual(TEXT("feet where the record stands"), Actor->GetFeet(), Rec.Position, 1.0);
		// Demote: only the position comes back from the actor.
		Rec.Position = Actor->GetFeet();
	}
	TestEqual(TEXT("id kept"), Rec.Id, Before.Id);
	TestEqual(TEXT("origin kept"), Rec.OriginId, Before.OriginId);
	TestEqual(TEXT("home kept"), Rec.Home, Before.Home);
	TestEqual(TEXT("home generation kept"), Rec.HomeGeneration, Before.HomeGeneration);
	TestEqual(TEXT("biomass kept"), Rec.Biomass, Before.Biomass);
	TestEqual(TEXT("stage kept"), Rec.Stage, Before.Stage);
	TestEqual(TEXT("health kept"), Rec.Health, Before.Health);
	TestEqual(TEXT("hunger kept"), Rec.Hunger, Before.Hunger);
	TestEqual(TEXT("escape kept"), Rec.bEscapedHome, Before.bEscapedHome);
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeBudgetTest, "SolarVoid.Creatures.Life.Budget50000Records", LifeTestFlags)
bool FSVLifeBudgetTest::RunTest(const FString& Parameters)
{
	// GAME_SPEC 11.5: 50,000 Echo records per server, under 2 ms per tick. Travel logic over the whole 5x5 Region.
	FTestRegion R;
	if (!R.Load(*this))
	{
		return false;
	}
	R.Build(FZoneCoord(R.Data.Region.OriginX, R.Data.Region.OriginY), R.Data.Region.Width, R.Data.Region.Height, 1, 3);
	while (R.Sim.Num() < 50000)
	{
		R.Populate(uint64(R.Sim.Num()) + 1);
	}
	TArray<int32> All;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord&) { All.Add(Index); });
	for (const int32 Index : All)
	{
		const uint64 Id = R.Sim.TurnNow(Index, 0.0);
		if (FSVLifeRecord* E = R.Sim.Find(Id))
		{
			E->Hunger = R.Data.Echoes.Sim.HungerMax; // fed: they wander rather than all hunting each other
			E->NextTravel = R.Data.Echoes.Sim.TravelIntervalS * (Id % 1000) / 1000.0;
		}
	}
	const int32 Records = R.Sim.Num();
	// 30 Hz for 60 s: every record gets two travel updates.
	const double Step = 1.0 / 30.0;
	double Total = 0.0;
	double Longest = 0.0;
	int32 Ticks = 0;
	while (R.T < 60.0)
	{
		R.T += Step;
		const double Start = FPlatformTime::Seconds();
		R.Sim.Tick(R.T);
		const double Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
		Total += Ms;
		Longest = FMath::Max(Longest, Ms);
		++Ticks;
	}
	const double Mean = Total / Ticks;
	AddInfo(FString::Printf(TEXT("%d records, %d ticks: mean %.3f ms, longest %.2f ms, %d travel updates"), Records, Ticks, Mean, Longest, R.Sim.GetStats().TravelUpdates));
	TestTrue(TEXT("50,000 records"), Records >= 50000);
	TestTrue(TEXT("every record updated on schedule"), R.Sim.GetStats().TravelUpdates >= Records);
	TestTrue(TEXT("mean under 2 ms per tick"), Mean < 2.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSVLifeSurvivorTest, "SolarVoid.Creatures.Life.Survivors", LifeTestFlags)
bool FSVLifeSurvivorTest::RunTest(const FString& Parameters)
{
	// M6.6 owner rulings: survivors run at the same three levels as Echoes; recruits go to a base or follow; people carry items.
	FTestRegion R;
	if (!R.Load(*this))
	{
		return false;
	}
	R.FixedDay = false;
	R.Build(FZoneCoord(1, 2), 1, 1, 1, 777);
	R.Populate(31);
	int32 People = 0, Named = 0, Carrying = 0;
	FVector Open = FVector::ZeroVector;
	R.Sim.ForEach([&](int32, const FSVLifeRecord& Rec)
	{
		if (Rec.Kind == ESVLifeKind::Person)
		{
			++People;
			Named += Rec.Name.IsEmpty() ? 0 : 1;
			Carrying += Rec.Pack.IsEmpty() ? 0 : 1;
		}
	});
	const double ZoneCm = R.Data.Server.ZoneSizeMeters * 100.0;
	auto Walkable = [&](const FVector& At)
	{
		FVector Out = At;
		R.Nav.NearestPassable(At, 5000.0, Out);
		return Out;
	};
	Open = Walkable(R.Nav.GetGrid().ZoneOrigin(FZoneCoord(1, 2)) + FVector(ZoneCm * 0.5, ZoneCm * 0.5, 0.0));
	TestTrue(TEXT("the zone has people"), People > 3);
	TestEqual(TEXT("every person has a name"), Named, People);
	TestTrue(TEXT("some people carry something"), Carrying > 0);
	// Clear the zone so the tests below are not disturbed.
	TArray<int32> All;
	R.Sim.ForEach([&](int32 Index, const FSVLifeRecord&) { All.Add(Index); });
	for (const int32 Index : All)
	{
		R.Sim.MoveTo(Index, Open + FVector(60000.0, 60000.0, 0.0), -1.0);
	}
	auto NoSight = [](const FVector&, const FVector&) { return false; };
	auto MakeEcho = [&](const FVector& At, int32 Stage) -> uint64
	{
		const uint64 Host = R.Sim.AddPerson(At, false, {}, R.T, 9000 + Stage);
		const uint64 Id = R.Sim.TurnNow(R.Sim.IndexOf(Host), R.T);
		FSVLifeRecord* E = R.Sim.Find(Id);
		E->Biomass = float(R.Data.Echoes.StageDef(Stage).Biomass + 1.0);
		E->bEscapedHome = true;
		E->Hunger = float(R.Data.Echoes.Sim.HungerMax);
		R.Sim.UpdateStage(*E);
		E->Health = float(R.Data.Echoes.StageDef(E->Stage).HP);
		E->bHasActor = true; // held still: only what the test does moves it
		return Id;
	};
	FSVItemStack Knife;
	Knife.Item = TEXT("knife");
	Knife.Count = 1;

	// Actor level: an armed person fights a Faint and kills it.
	const uint64 Fighter = R.Sim.AddPerson(Open, false, { Knife }, R.T, 1);
	R.Sim.Find(Fighter)->bHasActor = true;
	const uint64 Faint = MakeEcho(Open + FVector(500.0, 0.0, 0.0), 1);
	R.Sim.Think(R.Sim.IndexOf(Fighter), R.T, NoSight);
	TestEqual(TEXT("an armed person goes for a Faint"), uint8(R.Sim.Find(Fighter)->Mind), uint8(ESVMind::Fight));
	TestEqual(TEXT("...that one"), R.Sim.Find(Fighter)->TargetId, Faint);
	R.Sim.MoveTo(R.Sim.IndexOf(Fighter), Open + FVector(400.0, 0.0, 0.0), -1.0);
	for (int32 Step = 0; Step < 20 && R.Sim.Find(Faint); ++Step)
	{
		R.T += 0.5;
		R.Sim.Resolve(R.Sim.IndexOf(Fighter), R.T, 200.0);
	}
	TestNull(TEXT("the knife kills the Faint"), R.Sim.Find(Faint));
	TestTrue(TEXT("counted as a survivor kill"), R.Sim.GetStats().SurvivorKills >= 1);

	// An Echo that reaches an armed person hurts them instead of eating them on the spot; an unarmed person is eaten.
	const uint64 Walker = MakeEcho(Open + FVector(0.0, 800.0, 0.0), 2);
	FSVLifeRecord* W = R.Sim.Find(Walker);
	W->Mind = ESVMind::Hunt;
	W->TargetId = Fighter;
	R.Sim.MoveTo(R.Sim.IndexOf(Fighter), W->Position + FVector(100.0, 0.0, 0.0), -1.0);
	R.Sim.Resolve(R.Sim.IndexOf(Walker), R.T, 200.0);
	const FSVLifeRecord* Hurt = R.Sim.Find(Fighter);
	TestTrue(TEXT("the armed person is still there, hurt"), Hurt && Hurt->Health > 0.0f && Hurt->Health < R.Data.Echoes.People.PersonHealth);
	TestEqual(TEXT("and fights back"), Hurt ? uint8(Hurt->Mind) : uint8(0), uint8(ESVMind::Fight));
	const uint64 Unarmed = R.Sim.AddPerson(W->Position + FVector(0.0, 100.0, 0.0), false, {}, R.T, 2);
	R.Sim.Find(Unarmed)->bHasActor = true;
	R.T += 2.0;
	W = R.Sim.Find(Walker);
	W->Mind = ESVMind::Hunt;
	W->TargetId = Unarmed;
	W->BusyUntil = 0.0;
	R.Sim.Resolve(R.Sim.IndexOf(Walker), R.T, 200.0);
	TestNull(TEXT("an unarmed person is eaten on the spot"), R.Sim.Find(Unarmed));

	// Too big: a knife does not make anyone stand against a Brute.
	const uint64 Brute = MakeEcho(Open + FVector(-3000.0, 0.0, 0.0), 4);
	const uint64 Wary = R.Sim.AddPerson(Open + FVector(-2200.0, 0.0, 0.0), false, { Knife }, R.T, 3);
	R.Sim.Think(R.Sim.IndexOf(Wary), R.T, NoSight);
	TestEqual(TEXT("a person runs from a Brute"), uint8(R.Sim.Find(Wary)->Mind), uint8(ESVMind::Flee));
	R.Sim.MoveTo(R.Sim.IndexOf(Brute), Open + FVector(60000.0, 0.0, 0.0), -1.0);
	R.Sim.MoveTo(R.Sim.IndexOf(Walker), Open + FVector(60000.0, 3000.0, 0.0), -1.0);

	// Travel level: nobody near, the fight is settled over the time since the last update.
	const FVector Far = Walkable(Open + FVector(-6000.0, -6000.0, 0.0));
	FSVItemStack Rifle;
	Rifle.Item = TEXT("rifle");
	Rifle.Count = 1;
	Rifle.Loaded = 30;
	const uint64 Guard = R.Sim.AddPerson(Far, true, { Rifle }, R.T, 4);
	const uint64 Prey = MakeEcho(R.Sim.Find(Guard)->Position + FVector(300.0, 0.0, 0.0), 1);
	R.Sim.Find(Prey)->bHasActor = false;
	const int32 Settled = R.Sim.GetStats().SettledFights;
	R.RunUntil(R.T + 200.0, 5.0, [] {});
	TestTrue(TEXT("a fight far from players is settled by travel logic"), R.Sim.GetStats().SettledFights > Settled);
	TestNull(TEXT("the rifle wins it"), R.Sim.Find(Prey));
	const FSVLifeRecord* G = R.Sim.Find(Guard);
	TestTrue(TEXT("rounds were used"), G && G->Pack.Num() == 1 && G->Pack[0].Loaded < 30);

	// Gathering (survivors only): walks to a loot box and takes what fits.
	R.LootAt = Walkable(G->Position + FVector(1500.0, 0.0, 0.0));
	R.LootBox.Add(R.Data, TEXT("ration"), 3, -1, -1.0);
	R.Sim.Find(Guard)->NextGather = 0.0;
	R.RunUntil(R.T + 400.0, 5.0, [] {});
	G = R.Sim.Find(Guard);
	TestTrue(TEXT("the survivor emptied the box"), R.LootBox.IsEmpty());
	TestTrue(TEXT("and carries the rations"), G && G->Pack.ContainsByPredicate([](const FSVItemStack& S) { return S.Item == TEXT("ration") && S.Count == 3; }));
	TestEqual(TEXT("counted"), R.Sim.GetStats().ItemsGathered, 3);

	// Recruits: follow their owner by key; go home to the plot.
	FSVLifeRecord* Rec = R.Sim.Find(Guard);
	Rec->Owner = TEXT("key-1");
	Rec->OwnerName = TEXT("Tester");
	Rec->RecruitMode = ESVRecruitMode::Follow;
	R.Sim.SetPlayers({ { Rec->Position + FVector(0.0, 2000.0, 0.0), TEXT("Tester"), TEXT("key-1") } });
	R.Sim.Think(R.Sim.IndexOf(Guard), R.T, NoSight);
	TestEqual(TEXT("a recruit 20 m from its owner follows"), uint8(R.Sim.Find(Guard)->Mind), uint8(ESVMind::Follow));
	R.Sim.SetPlayers({ { Rec->Position + FVector(0.0, 200.0, 0.0), TEXT("Tester"), TEXT("key-1") } });
	R.Sim.Think(R.Sim.IndexOf(Guard), R.T, NoSight);
	TestEqual(TEXT("close to its owner it waits"), uint8(R.Sim.Find(Guard)->Mind), uint8(ESVMind::Idle));
	Rec = R.Sim.Find(Guard);
	Rec->RecruitMode = ESVRecruitMode::Home;
	Rec->HomeBase = Rec->Position + FVector(4000.0, 0.0, 0.0);
	R.Sim.Think(R.Sim.IndexOf(Guard), R.T, NoSight);
	TestEqual(TEXT("sent home, it heads for the plot"), uint8(R.Sim.Find(Guard)->Mind), uint8(ESVMind::Migrate));
	Rec = R.Sim.Find(Guard);
	Rec->HealthPoints = 2;
	Rec->DamagePoints = 1;

	// Saved and loaded: name, items, owner, mode, home and training all come back.
	const FSVLifeRecord Before = *R.Sim.Find(Guard);
	const TSharedRef<FJsonObject> Saved = R.Sim.Save(R.Base, R.T);
	FTestRegion L;
	L.Load(*this);
	L.FixedDay = false;
	L.Build(FZoneCoord(1, 2), 1, 1, 1, 777);
	L.Sim.Load(*Saved, R.Base, R.T);
	const FSVLifeRecord* After = L.Sim.Find(Guard);
	TestTrue(TEXT("the recruit is loaded"), After != nullptr);
	if (After)
	{
		TestEqual(TEXT("name"), After->Name, Before.Name);
		TestEqual(TEXT("items"), After->Pack.Num(), Before.Pack.Num());
		TestEqual(TEXT("rounds in the rifle"), After->Pack[0].Loaded, Before.Pack[0].Loaded);
		TestEqual(TEXT("owner"), After->Owner, FString(TEXT("key-1")));
		TestEqual(TEXT("mode"), uint8(After->RecruitMode), uint8(ESVRecruitMode::Home));
		TestTrue(TEXT("home"), After->HomeBase.Equals(Before.HomeBase, 1.0));
		TestTrue(TEXT("training"), After->HealthPoints == 2 && After->DamagePoints == 1);
	}
	return true;
}
#endif
