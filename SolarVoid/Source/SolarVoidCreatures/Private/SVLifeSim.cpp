#include "SVLifeSim.h"

#include "Dom/JsonObject.h"
#include "SVEchoStages.h"
#include "SVGameData.h"
#include "SVLifeRules.h"
#include "SVRegionNav.h"
#include "SVSeed.h"
#include "SVSurvivorRules.h"
#include "SVZoneLayout.h"

namespace
{
	constexpr double CmPerM = 100.0;
	constexpr double BucketCm = 3200.0;
	/** Exposure is integrated in steps no longer than this, so a day/night change inside a travel update is honoured. */
	constexpr double NeedsStepS = 1.0;
	/** An Echo that has reached a noise stops investigating it. */
	constexpr double NoiseReachedCm = 500.0;

	double Unit(uint64 Seed)
	{
		return double(SolarVoid::Seed::Mix(Seed) >> 11) / double(1ull << 53);
	}

	TArray<TSharedPtr<FJsonValue>> VecJson(const FVector& V)
	{
		return { MakeShared<FJsonValueNumber>(V.X), MakeShared<FJsonValueNumber>(V.Y), MakeShared<FJsonValueNumber>(V.Z) };
	}

	FVector JsonVec(const FJsonObject& O, const TCHAR* Key)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (O.TryGetArrayField(Key, A) && A && A->Num() == 3)
		{
			return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		}
		return FVector::ZeroVector;
	}
}

void FSVLifeSim::Init(const FSVGameData& InData, FSVRegionNav& InNav, FSVLifeWorld InWorld)
{
	Data = &InData;
	Nav = &InNav;
	World = MoveTemp(InWorld);
	Records.Empty();
	IdToIndex.Reset();
	Buckets.Reset();
	TopStage.Reset();
	Origins.Reset();
	Noises.Reset();
	NextId = 1;
	Cursor = 0;
	Stats = FSVLifeStats();
}

FIntPoint FSVLifeSim::BucketOf(const FVector& At)
{
	return FIntPoint(FMath::FloorToInt(At.X / BucketCm), FMath::FloorToInt(At.Y / BucketCm));
}

int32 FSVLifeSim::Add(FSVLifeRecord&& Record)
{
	Record.Id = NextId++;
	const uint64 Id = Record.Id;
	const FIntPoint Bucket = BucketOf(Record.Position);
	const int32 Index = Records.Add(MoveTemp(Record));
	IdToIndex.Add(Id, Index);
	Buckets.FindOrAdd(Bucket).Add(Index);
	RaiseTop(Bucket, Records[Index]);
	return Index;
}

void FSVLifeSim::RaiseTop(const FIntPoint& Bucket, const FSVLifeRecord& R) const
{
	if (R.IsEcho())
	{
		uint8& Top = TopStage.FindOrAdd(Bucket);
		Top = FMath::Max(Top, R.Stage);
	}
}

bool FSVLifeSim::AnyLargerEchoNear(const FVector& At, double RadiusCm, uint8 Stage) const
{
	const FIntPoint Min = BucketOf(At - FVector(RadiusCm, RadiusCm, 0.0));
	const FIntPoint Max = BucketOf(At + FVector(RadiusCm, RadiusCm, 0.0));
	for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
	{
		for (int32 X = Min.X; X <= Max.X; ++X)
		{
			const uint8* Top = TopStage.Find(FIntPoint(X, Y));
			if (Top && *Top > Stage)
			{
				return true;
			}
		}
	}
	return false;
}

void FSVLifeSim::Remove(int32 Index)
{
	const FSVLifeRecord& R = Records[Index];
	const uint64 Id = R.Id;
	if (TArray<int32>* List = Buckets.Find(BucketOf(R.Position)))
	{
		List->RemoveSingleSwap(Index);
	}
	IdToIndex.Remove(Id);
	Records.RemoveAt(Index);
}

void FSVLifeSim::Rebucket(int32 Index, const FVector& From, const FVector& To)
{
	const FIntPoint A = BucketOf(From);
	const FIntPoint B = BucketOf(To);
	if (A != B)
	{
		if (TArray<int32>* List = Buckets.Find(A))
		{
			List->RemoveSingleSwap(Index);
		}
		Buckets.FindOrAdd(B).Add(Index);
		RaiseTop(B, Records[Index]);
	}
}

int32 FSVLifeSim::IndexOf(uint64 Id) const
{
	const int32* Index = IdToIndex.Find(Id);
	return Index ? *Index : INDEX_NONE;
}

FSVLifeRecord* FSVLifeSim::Find(uint64 Id)
{
	const int32 Index = IndexOf(Id);
	return Index != INDEX_NONE ? &Records[Index] : nullptr;
}

const FSVLifeRecord* FSVLifeSim::Find(uint64 Id) const
{
	const int32 Index = IndexOf(Id);
	return Index != INDEX_NONE ? &Records[Index] : nullptr;
}

void FSVLifeSim::Near(const FVector& At, double RadiusCm, TArray<int32>& Out) const
{
	Out.Reset();
	const FIntPoint Min = BucketOf(At - FVector(RadiusCm, RadiusCm, 0.0));
	const FIntPoint Max = BucketOf(At + FVector(RadiusCm, RadiusCm, 0.0));
	const double R2 = RadiusCm * RadiusCm;
	for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
	{
		for (int32 X = Min.X; X <= Max.X; ++X)
		{
			if (const TArray<int32>* List = Buckets.Find(FIntPoint(X, Y)))
			{
				for (const int32 Index : *List)
				{
					if (FVector::DistSquared2D(Records[Index].Position, At) <= R2)
					{
						Out.Add(Index);
					}
				}
			}
		}
	}
}

int32 FSVLifeSim::CountKind(ESVLifeKind Kind) const
{
	int32 Count = 0;
	for (const FSVLifeRecord& R : Records)
	{
		Count += R.Kind == Kind ? 1 : 0;
	}
	return Count;
}

void FSVLifeSim::SpawnPopulation(const FSVZoneLayout& Layout, const FVector& ZoneOriginCm, uint64 PopulationSeed, double Now)
{
	const double Interval = Data->Echoes.Sim.TravelIntervalS;
	for (int32 K = 0; K < Layout.SpawnPoints.Num(); ++K)
	{
		const FSVMarker& Marker = Layout.SpawnPoints[K];
		const bool bAnimal = Marker.Kind == TEXT("animal");
		if (!bAnimal && Marker.Kind != TEXT("person"))
		{
			continue;
		}
		const uint64 Seed = SolarVoid::Seed::Combine(PopulationSeed, uint64(K));
		FSVLifeRecord R;
		R.Kind = bAnimal ? ESVLifeKind::Animal : ESVLifeKind::Person;
		R.Position = ZoneOriginCm + Marker.Location * CmPerM;
		// Spawn markers may sit on any reachable ground, wading depth included: stand on walkable ground.
		FVector Walkable;
		if (!Nav->IsPassable(R.Position) || Nav->IsDeepWaterAt(R.Position))
		{
			if (!Nav->NearestPassable(R.Position, 3000.0, Walkable))
			{
				continue;
			}
			R.Position = Walkable;
		}
		R.HomeSpot = R.Position;
		R.Home = Layout.Coord;
		R.HomeGeneration = Layout.Generation;
		R.RateScale = float(SolarVoid::Life::PersonRateScale(*Data, Seed));
		R.bResists = !bAnimal && SolarVoid::Life::ResistsSun(*Data, Seed);
		if (!bAnimal)
		{
			// M6.6: every person has a name and something in their pockets (survivors.json pockets_table).
			R.Name = SolarVoid::Survivors::MakeName(Data->Survivors, Seed);
			if (const FSVLootTable* Pockets = Data->FindLootTable(Data->Survivors.PocketsTable))
			{
				R.Pack = SolarVoid::Loot::Roll(*Data, *Pockets, Seed ^ 0x706f636bull);
			}
		}
		const double Angle = Unit(Seed ^ 0xbeefull) * UE_TWO_PI;
		R.Heading = FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.0);
		R.NeedsTime = Now;
		R.LastTravel = Now;
		// Spread the first updates over one interval so they do not all land in one frame.
		R.NextTravel = Now + Interval * Unit(Seed ^ 0x51a6ull);
		ScheduleTurn(R, Now);
		const int32 Index = Add(MoveTemp(R));
		Origins.Add(Records[Index].Id, { Records[Index].Kind, Layout.Coord, Layout.Generation });
		Stats.PeopleCreated += 1;
	}
}

void FSVLifeSim::OnZoneCollapsed(const FZoneCoord& Coord)
{
	TArray<int32> Doomed;
	for (auto It = Records.CreateConstIterator(); It; ++It)
	{
		if (Nav->ZoneAt(It->Position) == Coord)
		{
			Doomed.Add(It.GetIndex());
		}
	}
	Carcasses.RemoveAll([this, &Coord](const FCarcass& C) { return Nav->ZoneAt(C.Position) == Coord; });
	for (const int32 Index : Doomed)
	{
		const FSVLifeRecord& R = Records[Index];
		const uint64 Id = R.Id;
		Origins.Remove(R.IsEcho() ? R.OriginId : R.Id);
		Remove(Index);
		Stats.LostToCollapse += 1;
		if (OnRemoved)
		{
			OnRemoved(Id);
		}
	}
}

void FSVLifeSim::OnZoneFade(const FZoneCoord& Coord)
{
	for (FSVLifeRecord& R : Records)
	{
		if (R.IsEcho() && Nav->ZoneAt(R.Position) == Coord && Unit(R.Id ^ 0xfadeull) < Data->Echoes.Sim.FadeLeaveChance)
		{
			R.bLeavingFade = true;
		}
	}
}

void FSVLifeSim::ReportNoise(const FVector& Location, double RadiusCm, double Now)
{
	Noises.Add({ Location, RadiusCm, Now });
}

bool FSVLifeSim::HeardNoise(const FSVLifeRecord& R, double Now, double Multiplier, FVector& Out) const
{
	double Newest = -1.0;
	for (const FNoise& N : Noises)
	{
		if (Now - N.Time > Data->Echoes.Sim.NoiseMemoryS || N.Time <= Newest)
		{
			continue;
		}
		const double D = FVector::Dist2D(N.Location, R.Position);
		if (D <= N.RadiusCm * Data->Echoes.Sim.HearingMultiplier * Multiplier && D > NoiseReachedCm)
		{
			Newest = N.Time;
			Out = N.Location;
		}
	}
	return Newest >= 0.0;
}

void FSVLifeSim::UpdateStage(FSVLifeRecord& R) const
{
	if (!R.IsEcho())
	{
		return;
	}
	const EZoneState HomeState = World.ZoneState ? World.ZoneState(R.Home) : EZoneState::Fresh;
	int32 Stage = SolarVoid::Echo::EffectiveStage(Data->Echoes, R.Biomass, SolarVoid::Life::HomeLimitKey(HomeState), R.bEscapedHome);
	if (Stage > R.Stage && !R.bEscapedHome)
	{
		// GAME_SPEC 5.3: a zone has at most 3 Wardens and 1 Apex of its own; the rest wait at the stage below with their Biomass.
		const int32 Allowed = CapForHome(R, Stage);
		if (Allowed < Stage)
		{
			++BossCapsHeldCount;
			Stage = FMath::Max(Allowed, int32(R.Stage));
		}
		if (Stage > R.Stage && Data->Echoes.HomeLimitForStage(Stage) >= 0)
		{
			TArray<int32>& Counts = HomeBossCounts.FindOrAdd(FIntVector(R.Home.X, R.Home.Y, R.HomeGeneration));
			Counts.SetNumZeroed(FMath::Max(Counts.Num(), Data->Echoes.Stages.Num() + 1));
			Counts[Stage] += 1;
		}
	}
	if (Stage > R.Stage && Data->Echoes.StageDef(Stage).bCommands)
	{
		const int32 Index = IndexOf(R.Id);
		if (Index != INDEX_NONE)
		{
			Commanders.AddUnique(Index);
		}
	}
	if (Stage > R.Stage)
	{
		FSVLifeRecord Grown = R;
		Grown.Stage = uint8(Stage);
		RaiseTop(BucketOf(R.Position), Grown);
	}
	if (Stage != R.Stage)
	{
		const double OldMax = Data->Echoes.StageDef(R.Stage).HP;
		const double NewMax = Data->Echoes.StageDef(Stage).HP;
		R.Health = float(OldMax > 0.0 ? R.Health / OldMax * NewMax : NewMax);
		R.Stage = uint8(Stage);
	}
}

void FSVLifeSim::RecountHomeBosses(double Now) const
{
	if (HomeBossCountedAt >= 0.0 && Now - HomeBossCountedAt < 1.0)
	{
		return;
	}
	HomeBossCountedAt = Now;
	HomeBossCounts.Reset();
	Commanders.Reset();
	TopStage.Reset();
	const int32 Size = Data->Echoes.Stages.Num() + 1;
	for (auto It = Records.CreateConstIterator(); It; ++It)
	{
		const FSVLifeRecord& O = *It;
		RaiseTop(BucketOf(O.Position), O);
		if (O.IsEcho() && Data->Echoes.StageDef(O.Stage).bCommands)
		{
			Commanders.Add(It.GetIndex());
		}
		if (O.IsEcho() && !O.bEscapedHome && Data->Echoes.HomeLimitForStage(O.Stage) >= 0)
		{
			TArray<int32>& Counts = HomeBossCounts.FindOrAdd(FIntVector(O.Home.X, O.Home.Y, O.HomeGeneration));
			Counts.SetNumZeroed(Size);
			Counts[O.Stage] += 1;
		}
	}
}

int32 FSVLifeSim::CapForHome(const FSVLifeRecord& R, int32 Stage) const
{
	if (R.bEscapedHome || Stage <= R.Stage)
	{
		return Stage;
	}
	RecountHomeBosses(FPlatformTime::Seconds());
	const TArray<int32>* Counts = HomeBossCounts.Find(FIntVector(R.Home.X, R.Home.Y, R.HomeGeneration));
	for (int32 S = Stage; S > R.Stage; --S)
	{
		const int32 Limit = Data->Echoes.HomeLimitForStage(S);
		const int32 Have = Counts && Counts->IsValidIndex(S) ? (*Counts)[S] : 0;
		if (Limit < 0 || Have < Limit)
		{
			return S;
		}
	}
	return R.Stage;
}

double FSVLifeSim::SpeedMps(const FSVLifeRecord& R) const
{
	const FSVPeopleData& P = Data->Echoes.People;
	switch (R.Kind)
	{
	case ESVLifeKind::Person: return R.Mind == ESVMind::Flee ? P.PersonFleeSpeedMps : P.PersonSpeedMps;
	case ESVLifeKind::Animal: return R.Mind == ESVMind::Flee ? P.AnimalFleeSpeedMps : P.AnimalSpeedMps;
	default: return Data->Echoes.StageDef(R.Stage).SpeedMps;
	}
}

int32 FSVLifeSim::AdvanceNeeds(int32 Index, double Now)
{
	FSVLifeRecord& R = Records[Index];
	if (Now <= R.NeedsTime)
	{
		return Index;
	}
	if (R.IsEcho())
	{
		R.Hunger = float(FMath::Max(0.0, R.Hunger - SolarVoid::Life::HungerDrainPerSecond(*Data) * (Now - R.NeedsTime)));
		R.NeedsTime = Now;
		UpdateStage(R);
		return Index;
	}
	if (R.bResists)
	{
		R.NeedsTime = Now;
		return Index;
	}
	const double Max = Data->Sun.ExposureMax;
	double T = R.NeedsTime;
	while (T < Now)
	{
		const double Step = FMath::Min(NeedsStepS, Now - T);
		const bool bDay = !World.IsDay || World.IsDay(T + Step * 0.5);
		const double Rate = SolarVoid::Life::ExposurePerSecond(*Data, bDay, false, R.RateScale);
		const double Need = Max - R.Exposure;
		if (Rate > 0.0 && Rate * Step >= Need)
		{
			// The exact turning point (owner ruling): before it, a person never eats; after it, they are an Echo.
			T += Need / Rate;
			R.Exposure = float(Max);
			R.NeedsTime = T;
			const int32 EchoIndex = Turn(Index, T);
			return AdvanceNeeds(EchoIndex, Now);
		}
		R.Exposure = float(R.Exposure + Rate * Step);
		T += Step;
	}
	R.NeedsTime = Now;
	return Index;
}

int32 FSVLifeSim::Turn(int32 Index, double Now)
{
	const FSVLifeRecord Person = Records[Index];
	FSVLifeRecord Echo;
	Echo.Kind = ESVLifeKind::Echo;
	Echo.Position = Person.Position;
	Echo.Heading = Person.Heading;
	Echo.HomeSpot = Person.Position;
	// Home is the zone and generation where it turned (GAME_SPEC 5.3).
	Echo.Home = Nav->ZoneAt(Person.Position);
	Echo.HomeGeneration = World.ZoneGeneration ? World.ZoneGeneration(Echo.Home) : Person.HomeGeneration;
	Echo.OriginId = Person.Id;
	Echo.OriginKind = Person.Kind;
	Echo.Stage = 1;
	Echo.Biomass = 0.0f;
	Echo.Health = float(Data->Echoes.StageDef(1).HP);
	Echo.Hunger = float(Data->Echoes.Sim.HungerMax * Data->Echoes.Sim.HungerStartFraction);
	Echo.NeedsTime = Now;
	Echo.LastTravel = Person.LastTravel;
	Echo.NextTravel = Person.NextTravel;
	Echo.bHasActor = Person.bHasActor;
	UpdateStage(Echo);

	// [ASSUMPTION] what a person carried is lost when they turn (a pile for every person turning at dawn would litter every zone).
	if (FOrigin* Origin = Origins.Find(Person.Id))
	{
		Origin->Zone = Echo.Home;
		Origin->Generation = Echo.HomeGeneration;
	}
	Remove(Index);
	const int32 EchoIndex = Add(MoveTemp(Echo));
	Stats.Turned += 1;
	if (OnTurned)
	{
		OnTurned(Person.Id, Records[EchoIndex].Id);
	}
	return EchoIndex;
}

uint64 FSVLifeSim::TurnNow(int32 Index, double Now)
{
	if (!Records.IsValidIndex(Index) || Records[Index].IsEcho())
	{
		return 0;
	}
	Records[Index].Exposure = float(Data->Sun.ExposureMax);
	return Records[Turn(Index, Now)].Id;
}

uint64 FSVLifeSim::AddPerson(const FVector& Position, bool bResists, const TArray<FSVItemStack>& Pack, double Now, uint64 Seed)
{
	FSVLifeRecord R;
	R.Kind = ESVLifeKind::Person;
	R.Position = Position;
	FVector Walkable;
	if ((!Nav->IsPassable(R.Position) || Nav->IsDeepWaterAt(R.Position)) && Nav->NearestPassable(R.Position, 3000.0, Walkable))
	{
		R.Position = Walkable;
	}
	R.HomeSpot = R.Position;
	R.Home = Nav->ZoneAt(R.Position);
	R.HomeGeneration = World.ZoneGeneration ? World.ZoneGeneration(R.Home) : 0;
	R.RateScale = float(SolarVoid::Life::PersonRateScale(*Data, Seed));
	R.bResists = bResists;
	R.Name = SolarVoid::Survivors::MakeName(Data->Survivors, Seed);
	R.Pack = Pack;
	R.NeedsTime = Now;
	R.LastTravel = Now;
	R.NextTravel = Now + Data->Echoes.Sim.TravelIntervalS;
	ScheduleTurn(R, Now);
	const int32 Index = Add(MoveTemp(R));
	Origins.Add(Records[Index].Id, { ESVLifeKind::Person, Records[Index].Home, Records[Index].HomeGeneration });
	Stats.PeopleCreated += 1;
	return Records[Index].Id;
}

int32 FSVLifeSim::PlayerIndexOfKey(const FString& Key) const
{
	return Key.IsEmpty() ? INDEX_NONE : Players.IndexOfByPredicate([&Key](const FSVLifePlayer& P) { return P.Key == Key; });
}

void FSVLifeSim::DropPack(const FSVLifeRecord& R) const
{
	// Only where a player can see it (actor level): travel-logic deaths far from everyone lose what they carried.
	if (R.Kind == ESVLifeKind::Person && !R.Pack.IsEmpty() && R.bHasActor && OnDropPack)
	{
		OnDropPack(R.Position, R.Pack);
	}
}

bool FSVLifeSim::ThinkSurvivor(int32 Index, double Now)
{
	FSVLifeRecord& R = Records[Index];
	const FSVSurvivorData& S = Data->Survivors;
	const FSVPeopleData& P = Data->Echoes.People;
	const int32 Weapon = SolarVoid::Survivors::BestWeapon(*Data, R.Pack);

	// Echoes near: fight the ones they can beat with the weapon they carry, run from the rest.
	TArray<int32> Around;
	Near(R.Position, FMath::Max(S.SenseM, P.FleeRangeM) * CmPerM, Around);
	int32 Echo = INDEX_NONE;
	double EchoD = TNumericLimits<double>::Max();
	for (const int32 Other : Around)
	{
		if (Other != Index && Records[Other].IsEcho())
		{
			const double D = FVector::Dist2D(Records[Other].Position, R.Position);
			if (D < EchoD || (D == EchoD && Other < Echo))
			{
				EchoD = D;
				Echo = Other;
			}
		}
	}
	if (Echo != INDEX_NONE)
	{
		const FSVLifeRecord& E = Records[Echo];
		if (Weapon != INDEX_NONE && EchoD <= S.SenseM * CmPerM && SolarVoid::Survivors::WillFight(S, E.Stage, R.IsRecruit()))
		{
			const FSVItemDef* Item = Data->Items.Find(R.Pack[Weapon].Item);
			const FSVWeaponDef* Def = Item ? Data->Weapons.Find(Item->Weapon) : nullptr;
			const double ReachCm = Def ? SolarVoid::Survivors::FightReachM(S, *Def) * CmPerM : S.MeleeReachM * CmPerM;
			R.Mind = ESVMind::Fight;
			R.TargetId = E.Id;
			R.Goal = EchoD > ReachCm * 0.8 ? E.Position : R.Position;
			R.bHasLoot = false;
			return true;
		}
		if (EchoD <= P.FleeRangeM * CmPerM)
		{
			FVector Away = (R.Position - E.Position).GetSafeNormal2D();
			if (Away.IsNearlyZero())
			{
				Away = R.Heading;
			}
			FVector Goal;
			if (Nav->NearestPassable(R.Position + Away * P.FleeRangeM * CmPerM * 1.5, P.FleeRangeM * CmPerM * 0.75, Goal))
			{
				R.Goal = Goal;
				R.Mind = ESVMind::Flee;
				R.bHasLoot = false;
				return true;
			}
		}
	}
	if (R.Mind == ESVMind::Fight)
	{
		R.Mind = ESVMind::Idle;
		R.TargetId = 0;
	}

	// Recruits (owner ruling: go to the base, or follow).
	if (R.RecruitMode == ESVRecruitMode::Follow)
	{
		const int32 Owner = PlayerIndexOfKey(R.Owner);
		if (Owner != INDEX_NONE)
		{
			const FVector OwnerAt = Players[Owner].Position;
			R.HomeSpot = R.Position;
			if (FVector::Dist2D(OwnerAt, R.Position) > S.FollowDistanceM * CmPerM)
			{
				R.Goal = OwnerAt;
				R.Mind = ESVMind::Follow;
			}
			else
			{
				R.Goal = R.Position;
				R.Mind = ESVMind::Idle;
			}
			return true;
		}
		// The owner is away: wait near where they were left.
		Wander(R, R.HomeSpot, S.HomeRadiusM * CmPerM);
		return true;
	}
	if (R.RecruitMode == ESVRecruitMode::Home)
	{
		if (FVector::Dist2D(R.Position, R.HomeBase) > S.HomeRadiusM * 2.0 * CmPerM)
		{
			FVector Goal;
			if (Nav->NearestPassable(R.HomeBase, S.HomeRadiusM * CmPerM, Goal))
			{
				R.Goal = Goal;
				R.Mind = ESVMind::Migrate;
				return true;
			}
		}
		Wander(R, R.HomeBase, S.HomeRadiusM * CmPerM);
		return true;
	}

	// Survivors gather from loot boxes near where they live ([ASSUMPTION]: ordinary people do not, or boxes would empty).
	if (R.bResists && World.FindLoot && R.Pack.Num() < S.FullStacks && Now >= R.NextGather)
	{
		if (R.bHasLoot && Now < R.GatherUntil)
		{
			R.Goal = R.LootAt;
			R.Mind = ESVMind::Gather;
			return true;
		}
		FVector Box;
		if (World.FindLoot(R.HomeSpot, S.GatherSearchRadiusM * CmPerM, Box))
		{
			R.bHasLoot = true;
			R.LootAt = Box;
			R.GatherUntil = Now + FMath::Max(120.0, Data->Echoes.Sim.TravelIntervalS * 4.0);
			R.Goal = Box;
			R.Mind = ESVMind::Gather;
			return true;
		}
		R.bHasLoot = false;
		R.NextGather = Now + S.GatherRestS;
	}
	return false;
}

bool FSVLifeSim::ResolvePerson(int32 Index, double Now, double ReachCm, double SettleS)
{
	FSVLifeRecord& R = Records[Index];
	const FSVSurvivorData& S = Data->Survivors;
	if (R.Mind == ESVMind::Gather && R.bHasLoot)
	{
		const double Reach = FMath::Max(ReachCm, S.TakeReachM * CmPerM);
		if (Now > R.GatherUntil)
		{
			R.bHasLoot = false;
			R.NextGather = Now + S.GatherRestS;
			R.Mind = ESVMind::Idle;
			return false;
		}
		if (FVector::Dist2D(R.Position, R.LootAt) > Reach)
		{
			return false;
		}
		FSVInventory Into;
		Into.Stacks = MoveTemp(R.Pack);
		const int32 Moved = World.TakeLoot ? World.TakeLoot(R.LootAt, Reach + 100.0, Into, S.PackSlots, S.PackKg) : 0;
		R.Pack = MoveTemp(Into.Stacks);
		R.bHasLoot = false;
		R.NextGather = Now + S.GatherRestS;
		R.Mind = ESVMind::Idle;
		R.Goal = R.Position;
		Stats.ItemsGathered += Moved;
		if (Moved > 0 && OnGathered)
		{
			OnGathered(R.Id, Moved);
		}
		return true;
	}
	if (R.Mind != ESVMind::Fight)
	{
		return false;
	}
	const int32 Target = IndexOf(R.TargetId);
	if (Target == INDEX_NONE || !Records[Target].IsEcho())
	{
		R.Mind = ESVMind::Idle;
		R.TargetId = 0;
		return false;
	}
	const double D = FVector::Dist2D(Records[Target].Position, R.Position);
	if (SettleS > 0.0)
	{
		return D <= ReachCm && SettleFight(Index, Target, Now, SettleS);
	}
	const int32 Weapon = SolarVoid::Survivors::BestWeapon(*Data, R.Pack);
	const FSVItemDef* Item = Weapon != INDEX_NONE ? Data->Items.Find(R.Pack[Weapon].Item) : nullptr;
	const FSVWeaponDef* Def = Item ? Data->Weapons.Find(Item->Weapon) : nullptr;
	if (!Def || Now < R.NextAttack || D > FMath::Max(ReachCm, SolarVoid::Survivors::FightReachM(S, *Def) * CmPerM) + 60.0)
	{
		return false;
	}
	if (!SolarVoid::Survivors::UseRound(*Data, R.Pack, Weapon))
	{
		return false;
	}
	R.NextAttack = Now + 1.0 / FMath::Max(Def->RatePerS, 0.1);
	const double Damage = Def->Damage * FMath::Max(Def->Pellets, 1) * SolarVoid::Survivors::DamageMultiplier(*Data, R.DamagePoints)
		* (1.0 - Data->Echoes.StageDef(Records[Target].Stage).Armour); // armour counts against people as against players
	Stats.SurvivorHits += 1;
	if (Def->NoiseM > 0.0)
	{
		ReportNoise(R.Position, Def->NoiseM * CmPerM, Now);
	}
	const uint64 Id = R.Id;
	const FVector Pos = R.Position;
	const int32 Stage = Records[Target].Stage;
	if (DamageEcho(Target, Damage, Def->StaggerS, Now, INDEX_NONE))
	{
		Stats.SurvivorKills += 1;
		R.Mind = ESVMind::Idle;
		R.TargetId = 0;
		if (OnSurvivorKill)
		{
			OnSurvivorKill(Id, Stage);
		}
	}
	else
	{
		// It turns on whoever hurt it, unless it is eating.
		FSVLifeRecord& E = Records[Target];
		if (E.Mind != ESVMind::Feed)
		{
			E.Mind = ESVMind::Hunt;
			E.TargetId = Id;
			E.TargetPlayer = INDEX_NONE;
			E.TargetCarcass = 0;
			E.Goal = Pos;
		}
	}
	return true;
}

bool FSVLifeSim::SettleFight(int32 PersonIndex, int32 EchoIndex, double Now, double Seconds)
{
	FSVLifeRecord& P = Records[PersonIndex];
	const FSVLifeRecord& E = Records[EchoIndex];
	const int32 Weapon = SolarVoid::Survivors::BestWeapon(*Data, P.Pack);
	const FSVItemDef* Item = Weapon != INDEX_NONE ? Data->Items.Find(P.Pack[Weapon].Item) : nullptr;
	const FSVWeaponDef* Def = Item ? Data->Weapons.Find(Item->Weapon) : nullptr;
	double PersonDps = Def ? SolarVoid::Survivors::WeaponDps(*Def, SolarVoid::Survivors::DamageMultiplier(*Data, P.DamagePoints)) : 0.0;
	if (Def && Def->IsRanged() && Def->RatePerS > 0.0)
	{
		// Only as long as the rounds last.
		const double ShootS = SolarVoid::Survivors::RoundsFor(*Data, P.Pack, Weapon) / Def->RatePerS;
		PersonDps *= FMath::Clamp(ShootS / FMath::Max(Seconds, 1e-6), 0.0, 1.0);
	}
	const FSVEchoStageDef& Stage = Data->Echoes.StageDef(E.Stage);
	PersonDps *= 1.0 - Stage.Armour;
	const double EchoDps = Stage.Damage / FMath::Max(Data->Echoes.Sim.AttackIntervalS, 0.1);
	const double Health = P.Health > 0.0f ? double(P.Health) : SolarVoid::Survivors::MaxHealth(*Data, P.HealthPoints);
	const FSVFightOutcome Out = SolarVoid::Survivors::Fight(PersonDps, Health, EchoDps, E.Health, Seconds);
	if (Def && Def->IsRanged())
	{
		const int32 Shots = FMath::CeilToInt32(Out.Seconds * Def->RatePerS);
		for (int32 I = 0; I < Shots && SolarVoid::Survivors::UseRound(*Data, P.Pack, Weapon); ++I)
		{
		}
	}
	Stats.SettledFights += 1;
	const uint64 PersonId = P.Id;
	const FVector EchoAt = E.Position;
	const int32 EchoStage = E.Stage;
	P.Health = float(FMath::Max(Health - Out.PersonDamage, 0.01));
	if (Out.EchoDamage > 0.0 && DamageEcho(EchoIndex, Out.bEchoDies ? TNumericLimits<float>::Max() : Out.EchoDamage, 0.0, Now, INDEX_NONE))
	{
		Stats.SurvivorKills += 1;
		P.Mind = ESVMind::Idle;
		P.TargetId = 0;
		if (OnSurvivorKill)
		{
			OnSurvivorKill(PersonId, EchoStage);
		}
	}
	if (Out.bPersonDies)
	{
		DamagePerson(PersonIndex, TNumericLimits<float>::Max(), Now, EchoAt, true);
	}
	return true;
}

void FSVLifeSim::Wander(FSVLifeRecord& R, const FVector& Centre, double RadiusCm)
{
	const bool bArrived = R.Route.IsEmpty() || R.RouteIndex >= R.Route.Num() || FVector::Dist2D(R.Position, R.Goal) < 150.0;
	if (R.Mind == ESVMind::Wander && !bArrived)
	{
		return;
	}
	FSVRandom Rng(SolarVoid::Seed::Combine(R.Id, uint64(R.NeedsTime * 10.0)));
	FVector Goal;
	if (Nav->RandomPassableNear(Centre, RadiusCm, Rng, Goal))
	{
		R.Goal = Goal;
		R.Mind = ESVMind::Wander;
	}
	else
	{
		R.Mind = ESVMind::Idle;
		R.Goal = R.Position;
	}
}

void FSVLifeSim::Think(int32 Index, double Now, TFunctionRef<bool(const FVector& From, const FVector& To)> CanSee)
{
	if (Records[Index].IsEcho())
	{
		ThinkEcho(Index, Now, CanSee);
	}
	else
	{
		ThinkPerson(Index, Now);
	}
}

void FSVLifeSim::ThinkPerson(int32 Index, double Now)
{
	FSVLifeRecord& R = Records[Index];
	const FSVPeopleData& P = Data->Echoes.People;
	if (Now < R.ScaredUntil && R.Mind == ESVMind::Flee)
	{
		return;
	}
	if (Now < R.TalkUntil)
	{
		// M6.6: stands still while a player talks to them.
		R.Mind = ESVMind::Idle;
		R.Goal = R.Position;
		return;
	}
	if ((R.bResists || R.Exposure < P.UneasyAt) && ThinkSurvivor(Index, Now))
	{
		return;
	}
	TArray<int32> Around;
	auto NearestOf = [&](double RadiusCm, TFunctionRef<bool(const FSVLifeRecord&)> Pred) -> int32
	{
		Near(R.Position, RadiusCm, Around);
		int32 Best = INDEX_NONE;
		double BestD = TNumericLimits<double>::Max();
		for (const int32 Other : Around)
		{
			if (Other != Index && Pred(Records[Other]))
			{
				const double D = FVector::DistSquared2D(Records[Other].Position, R.Position);
				// Ties go to the lower index, so choices never depend on bucket order.
				if (D < BestD || (D == BestD && Other < Best))
				{
					BestD = D;
					Best = Other;
				}
			}
		}
		return Best;
	};
	auto MoveAwayFrom = [&](const FVector& Threat, double DistanceCm, ESVMind Mind)
	{
		FVector Away = (R.Position - Threat).GetSafeNormal2D();
		if (Away.IsNearlyZero())
		{
			Away = R.Heading;
		}
		FVector Goal;
		if (Nav->NearestPassable(R.Position + Away * DistanceCm, DistanceCm * 0.5, Goal))
		{
			R.Goal = Goal;
			R.Mind = Mind;
		}
	};
	auto IsEcho = [](const FSVLifeRecord& O) { return O.IsEcho(); };

	// As Exposure rises a person acts less and less like a person (owner ruling).
	if (R.Exposure < P.UneasyAt)
	{
		const int32 Threat = NearestOf(P.FleeRangeM * CmPerM, IsEcho);
		if (Threat != INDEX_NONE)
		{
			MoveAwayFrom(Records[Threat].Position, P.FleeRangeM * CmPerM * 1.5, ESVMind::Flee);
			return;
		}
		Wander(R, R.HomeSpot, P.WanderRadiusM * CmPerM);
	}
	else if (R.Exposure < P.NearTurningAt)
	{
		// Uneasy: only flees what is very close, and drifts further from home.
		const int32 Threat = NearestOf(Data->Echoes.Sim.SmellRangeM * CmPerM, IsEcho);
		if (Threat != INDEX_NONE)
		{
			MoveAwayFrom(Records[Threat].Position, P.FleeRangeM * CmPerM, ESVMind::Flee);
			return;
		}
		Wander(R, R.HomeSpot, P.WanderRadiusM * 2.0 * CmPerM);
	}
	else
	{
		// Near turning: drawn to sound like an Echo, avoids other people, no longer flees, moves in fits and starts.
		FVector Noise;
		if (HeardNoise(R, Now, 1.0, Noise))
		{
			R.Goal = Noise;
			R.Mind = ESVMind::Investigate;
			return;
		}
		const int32 Other = NearestOf(P.AvoidPeopleM * CmPerM, [](const FSVLifeRecord& O) { return O.Kind == ESVLifeKind::Person; });
		if (Other != INDEX_NONE)
		{
			MoveAwayFrom(Records[Other].Position, P.AvoidPeopleM * 2.0 * CmPerM, ESVMind::Wander);
			return;
		}
		if (Unit(SolarVoid::Seed::Combine(R.Id, uint64(Now))) < 0.3)
		{
			R.Mind = ESVMind::Idle;
			R.Goal = R.Position;
			return;
		}
		Wander(R, R.Position, P.WanderRadiusM * 2.0 * CmPerM);
	}
}

void FSVLifeSim::ThinkEcho(int32 Index, double Now, TFunctionRef<bool(const FVector&, const FVector&)> CanSee)
{
	FSVLifeRecord& R = Records[Index];
	const FSVEchoSimData& S = Data->Echoes.Sim;
	if (R.BusyUntil > Now)
	{
		R.Mind = ESVMind::Feed;
		return;
	}
	const bool bStarving = R.Hunger <= 0.0f;
	const bool bHungry = R.Hunger < S.HuntBelowFraction * S.HungerMax;
	const double Senses = bStarving ? S.StarvingSenseMultiplier : 1.0;
	// Each question looks only as far as it needs to (the travel logic runs this for up to 50,000 records).
	TArray<int32> Around;
	auto NearestOf = [&](double RadiusCm, TFunctionRef<bool(const FSVLifeRecord&)> Pred, double* OutD = nullptr) -> int32
	{
		Near(R.Position, RadiusCm, Around);
		int32 Best = INDEX_NONE;
		double BestD = TNumericLimits<double>::Max();
		for (const int32 Other : Around)
		{
			if (Other != Index && Pred(Records[Other]))
			{
				const double D = FVector::DistSquared2D(Records[Other].Position, R.Position);
				if (D < BestD || (D == BestD && Other < Best))
				{
					BestD = D;
					Best = Other;
				}
			}
		}
		if (OutD)
		{
			*OutD = FMath::Sqrt(BestD);
		}
		return Best;
	};

	auto SetHunt = [&](int32 Target)
	{
		R.Mind = ESVMind::Hunt;
		R.TargetId = Records[Target].Id;
		R.TargetPlayer = INDEX_NONE;
		R.Goal = Records[Target].Position;
	};

	const bool bWasRazing = R.bRazeTarget;
	R.bRazeTarget = false;
	// Owner ruling (M5): once inside an Anchor (drawn there by noise, food or a Fade), every Echo is drawn to the base Core,
	// unless a player or a living person is near: they keep it off the Core. Animals do not.
	R.bCoreTarget = false;
	{
		FVector Core;
		if (World.AnchorCore && World.AnchorCore(R.Position, Core))
		{
			const double Range = FMath::Max(S.FoodSearchRadiusM, S.SightRangeM) * Senses * CmPerM;
			bool bKeptOff = NearestOf(Range, [](const FSVLifeRecord& O) { return O.Kind == ESVLifeKind::Person; }) != INDEX_NONE;
			for (const FSVLifePlayer& P : Players)
			{
				bKeptOff |= FVector::Dist2D(P.Position, R.Position) <= Range;
			}
			if (!bKeptOff)
			{
				if (R.Mind != ESVMind::Investigate || FVector::Dist2D(R.Goal, Core) > 1.0)
				{
					Stats.CoreTargets += 1;
				}
				R.Mind = ESVMind::Investigate;
				R.Goal = Core;
				R.TargetId = 0;
				R.TargetPlayer = INDEX_NONE;
				R.bCoreTarget = true;
				return;
			}
		}
	}

	// Keep going for a body that is still there.
	if (R.Mind == ESVMind::Hunt && R.TargetCarcass != 0)
	{
		const int32 Body = CarcassIndexOf(R.TargetCarcass);
		if (Body != INDEX_NONE && FVector::Dist2D(Carcasses[Body].Position, R.Position) <= S.FoodSearchRadiusM * Senses * CmPerM)
		{
			R.Goal = Carcasses[Body].Position;
			return;
		}
	}
	R.TargetCarcass = 0;

	// Keep chasing a target that is still there.
	if (R.Mind == ESVMind::Hunt && R.TargetId != 0)
	{
		const int32 Target = IndexOf(R.TargetId);
		const bool bEcho = Target != INDEX_NONE && Records[Target].IsEcho();
		if (Target != INDEX_NONE && FVector::Dist2D(Records[Target].Position, R.Position) <= S.FoodSearchRadiusM * Senses * CmPerM && (!bEcho || bStarving))
		{
			SetHunt(Target);
			return;
		}
	}
	R.TargetId = 0;

	// Players in sight (actor level only).
	if (bHungry || bStarving)
	{
		const double Sight = S.SightRangeM * Senses * CmPerM;
		const double CosHalf = FMath::Cos(FMath::DegreesToRadians(S.SightConeDeg * 0.5));
		int32 BestPlayer = INDEX_NONE;
		double BestD = Sight;
		for (int32 P = 0; P < Players.Num(); ++P)
		{
			const FVector To = Players[P].Position - R.Position;
			const double D = To.Size2D();
			const bool bInCone = D < 1.0 || FVector::DotProduct(To.GetSafeNormal2D(), R.Heading.GetSafeNormal2D()) >= CosHalf
				|| D <= S.SmellRangeM * CmPerM;
			if (D < BestD && bInCone && CanSee(R.Position, Players[P].Position))
			{
				BestD = D;
				BestPlayer = P;
			}
		}
		if (BestPlayer != INDEX_NONE)
		{
			R.Mind = ESVMind::Hunt;
			R.TargetPlayer = BestPlayer;
			R.Goal = Players[BestPlayer].Position;
			return;
		}
	}
	R.TargetPlayer = INDEX_NONE;

	// M6 (GAME_SPEC 5.1 "commands lower stages"): a lower stage near a hunting Warden or Apex takes up its hunt, and so does
	// not shy away from it.
	{
		const bool bWasCommanded = R.bCommanded;
		R.bCommanded = false;
		const FSVEchoData& E = Data->Echoes;
		RecountHomeBosses(FPlatformTime::Seconds());
		if (E.CommandRadiusM > 0.0 && !Commanders.IsEmpty())
		{
			const double Reach = E.CommandRadiusM * CmPerM;
			int32 Leader = INDEX_NONE;
			double BestD = Reach * Reach;
			for (const int32 C : Commanders)
			{
				if (C == Index || !Records.IsValidIndex(C))
				{
					continue;
				}
				const FSVLifeRecord& O = Records[C];
				const double D = FVector::DistSquared2D(O.Position, R.Position);
				if (O.IsEcho() && O.Stage > R.Stage && E.StageDef(O.Stage).bCommands && O.Mind == ESVMind::Hunt && (O.TargetPlayer != INDEX_NONE || O.TargetId != 0) && D <= BestD)
				{
					BestD = D;
					Leader = C;
				}
			}
			if (Leader != INDEX_NONE)
			{
				const FSVLifeRecord& L = Records[Leader];
				const int32 Prey = L.TargetId != 0 ? IndexOf(L.TargetId) : INDEX_NONE;
				bool bTook = false;
				if (L.TargetPlayer != INDEX_NONE && Players.IsValidIndex(L.TargetPlayer))
				{
					R.Mind = ESVMind::Hunt;
					R.TargetId = 0;
					R.TargetPlayer = L.TargetPlayer;
					R.Goal = Players[L.TargetPlayer].Position;
					bTook = true;
				}
				else if (Prey != INDEX_NONE && Prey != Index)
				{
					SetHunt(Prey);
					bTook = true;
				}
				if (bTook)
				{
					R.bCommanded = true;
					Stats.Commanded += bWasCommanded ? 0 : 1;
					return;
				}
			}
		}
	}

	// Smaller Echoes are wary of larger ones (owner ruling), unless starving.
	if (!bStarving && AnyLargerEchoNear(R.Position, S.KeepAwayM * CmPerM, R.Stage))
	{
		const uint8 MyStage = R.Stage;
		const int32 Larger = NearestOf(S.KeepAwayM * CmPerM, [MyStage](const FSVLifeRecord& O) { return O.IsEcho() && O.Stage > MyStage; });
		if (Larger != INDEX_NONE)
		{
			const FVector Away = (R.Position - Records[Larger].Position).GetSafeNormal2D();
			FVector Goal;
			if (Nav->NearestPassable(R.Position + Away * S.KeepAwayM * 1.5 * CmPerM, S.KeepAwayM * CmPerM, Goal))
			{
				R.Goal = Goal;
				R.Mind = ESVMind::Flee;
				return;
			}
		}
	}

	// GAME_SPEC 5.5 priorities: heard noise, food, fleeing the Fade, then current heading.
	FVector Noise;
	if (HeardNoise(R, Now, Senses, Noise))
	{
		R.Goal = Noise;
		R.Mind = ESVMind::Investigate;
		return;
	}
	if (bHungry || bStarving)
	{
		const double Reach = S.FoodSearchRadiusM * Senses * CmPerM;
		const int32 Prey = NearestOf(Reach, [](const FSVLifeRecord& O) { return !O.IsEcho(); });
		const int32 EchoPrey = (Prey == INDEX_NONE && bStarving) ? NearestOf(Reach, [](const FSVLifeRecord& O) { return O.IsEcho(); }) : INDEX_NONE;
		if (Prey != INDEX_NONE)
		{
			SetHunt(Prey);
			return;
		}
		// A body lying in reach is food too, and comes before other Echoes.
		{
			int32 BestBody = INDEX_NONE;
			double BestD = Reach * Reach;
			for (int32 B = 0; B < Carcasses.Num(); ++B)
			{
				const double D = FVector::DistSquared2D(Carcasses[B].Position, R.Position);
				if (D <= BestD)
				{
					BestD = D;
					BestBody = B;
				}
			}
			if (BestBody != INDEX_NONE)
			{
				R.Mind = ESVMind::Hunt;
				R.TargetId = 0;
				R.TargetPlayer = INDEX_NONE;
				R.TargetCarcass = Carcasses[BestBody].Id;
				R.Goal = Carcasses[BestBody].Position;
				return;
			}
		}
		// Owner ruling: Echoes turn on each other only when starving with no other food in reach.
		if (bStarving && EchoPrey != INDEX_NONE)
		{
			SetHunt(EchoPrey);
			return;
		}
	}
	if (R.bLeavingFade)
	{
		const FZoneCoord Here = Nav->ZoneAt(R.Position);
		const EZoneState HereState = World.ZoneState ? World.ZoneState(Here) : EZoneState::Fresh;
		if (HereState != EZoneState::Fade)
		{
			R.bLeavingFade = false;
		}
		else
		{
			// Head for the nearest neighbouring zone that is open and not fading.
			const FZoneCoord Options[4] = { {Here.X + 1, Here.Y}, {Here.X - 1, Here.Y}, {Here.X, Here.Y + 1}, {Here.X, Here.Y - 1} };
			double BestD = TNumericLimits<double>::Max();
			FVector Best = FVector::ZeroVector;
			for (const FZoneCoord& C : Options)
			{
				const EZoneState State = World.ZoneState ? World.ZoneState(C) : EZoneState::Void;
				if (!Nav->IsZoneOpen(C) || State == EZoneState::Fade || !SolarVoid::ZoneClock::IsActive(State))
				{
					continue;
				}
				const FVector Centre = Nav->GetGrid().ZoneCentre(C);
				FVector Point;
				if (Nav->NearestPassable(Centre, Nav->GetGrid().ZoneSizeCm() * 0.4, Point) && FVector::DistSquared2D(Point, R.Position) < BestD)
				{
					BestD = FVector::DistSquared2D(Point, R.Position);
					Best = Point;
				}
			}
			if (BestD < TNumericLimits<double>::Max())
			{
				R.Goal = Best;
				R.Mind = ESVMind::Migrate;
				return;
			}
		}
	}
	// Smaller Echoes trail a larger one at a distance (owner ruling).
	if (Unit(R.Id ^ 0xf011ull) < S.FollowChance && AnyLargerEchoNear(R.Position, S.FollowDistanceM * 2.5 * CmPerM, R.Stage))
	{
		const uint8 MyStage = R.Stage;
		double LeaderD = 0.0;
		const int32 Leader = NearestOf(S.FollowDistanceM * 2.5 * CmPerM, [MyStage](const FSVLifeRecord& O) { return O.IsEcho() && O.Stage > MyStage; }, &LeaderD);
		if (Leader != INDEX_NONE)
		{
			const FSVLifeRecord& L = Records[Leader];
			if (LeaderD <= S.FollowDistanceM * CmPerM * 1.1)
			{
				R.Mind = ESVMind::Follow;
				R.Goal = R.Position;
				return;
			}
			FVector Goal;
			const FVector Behind = L.Position + (R.Position - L.Position).GetSafeNormal2D() * S.FollowDistanceM * CmPerM;
			if (Nav->NearestPassable(Behind, S.FollowDistanceM * 0.5 * CmPerM, Goal))
			{
				R.Goal = Goal;
				R.Mind = ESVMind::Follow;
				return;
			}
		}
	}
	// M6 (GAME_SPEC 5.1 "zone boss, destroys buildings"): with nothing else to do, an Apex goes for the nearest building.
	if (Data->Echoes.StageDef(R.Stage).bRazes && World.NearestStructure)
	{
		FVector Point;
		if (World.NearestStructure(R.Position, Data->Echoes.RazeSearchM * CmPerM, Point))
		{
			Stats.RazeTargets += (bWasRazing && FVector::Dist2D(R.Goal, Point) < 300.0) ? 0 : 1;
			R.Mind = ESVMind::Investigate;
			R.Goal = Point;
			R.TargetId = 0;
			R.TargetPlayer = INDEX_NONE;
			R.bRazeTarget = true;
			return;
		}
	}
	// Otherwise keep wandering roughly along the current heading.
	Wander(R, R.Position + R.Heading.GetSafeNormal2D() * S.WanderRadiusM * 0.5 * CmPerM, S.WanderRadiusM * CmPerM);
}

bool FSVLifeSim::Resolve(int32 Index, double Now, double ReachCm, double SettleS)
{
	FSVLifeRecord& R = Records[Index];
	if (R.Kind == ESVLifeKind::Person)
	{
		return ResolvePerson(Index, Now, ReachCm, SettleS);
	}
	if (!R.IsEcho() || R.Mind != ESVMind::Hunt || R.BusyUntil > Now)
	{
		return false;
	}
	if (R.TargetPlayer != INDEX_NONE)
	{
		if (Players.IsValidIndex(R.TargetPlayer) && Now >= R.NextAttack && FVector::Dist2D(Players[R.TargetPlayer].Position, R.Position) <= ReachCm)
		{
			R.NextAttack = Now + Data->Echoes.Sim.AttackIntervalS;
			R.Mind = ESVMind::Attack;
			Stats.PlayerHits += 1;
			if (OnPlayerHit)
			{
				OnPlayerHit(R.TargetPlayer, R.Id, R.Stage, Data->Echoes.StageDef(R.Stage).Damage);
			}
			return true;
		}
		return false;
	}
	if (R.TargetCarcass != 0)
	{
		const int32 Body = CarcassIndexOf(R.TargetCarcass);
		if (Body == INDEX_NONE || FVector::Dist2D(Carcasses[Body].Position, R.Position) > ReachCm)
		{
			return false;
		}
		EatCarcass(Index, Body, Now);
		return true;
	}
	const int32 Target = IndexOf(R.TargetId);
	if (Target == INDEX_NONE || FVector::Dist2D(Records[Target].Position, R.Position) > ReachCm)
	{
		return false;
	}
	if (!Records[Target].IsEcho())
	{
		FSVLifeRecord& Prey = Records[Target];
		if (Prey.Kind == ESVLifeKind::Person && SolarVoid::Survivors::BestWeapon(*Data, Prey.Pack) != INDEX_NONE)
		{
			// M6.6: an armed person is not eaten on the spot: they have health and fight back.
			if (SettleS > 0.0)
			{
				return SettleFight(Target, Index, Now, SettleS);
			}
			if (Now < R.NextAttack)
			{
				return false;
			}
			R.NextAttack = Now + Data->Echoes.Sim.AttackIntervalS;
			R.Mind = ESVMind::Attack;
			Stats.FoughtBack += 1;
			const bool bStand = SolarVoid::Survivors::WillFight(Data->Survivors, R.Stage, Prey.IsRecruit());
			if (bStand)
			{
				Prey.Mind = ESVMind::Fight;
				Prey.TargetId = R.Id;
			}
			DamagePerson(Target, Data->Echoes.StageDef(R.Stage).Damage, Now, R.Position, bStand);
			return true;
		}
		Eat(Index, Target, Now);
		return true;
	}
	// Echo against Echo: the higher Biomass wins (GAME_SPEC 5.5); ties go to the older Echo.
	const FSVLifeRecord& T = Records[Target];
	const bool bWins = R.Biomass > T.Biomass || (R.Biomass == T.Biomass && R.Id < T.Id);
	if (bWins)
	{
		Eat(Index, Target, Now);
	}
	else
	{
		Eat(Target, Index, Now);
	}
	return true;
}

void FSVLifeSim::Eat(int32 EaterIndex, int32 VictimIndex, double Now)
{
	FSVLifeRecord& E = Records[EaterIndex];
	const FSVLifeRecord& V = Records[VictimIndex];
	const bool bNight = IsNight(Now);
	const double Gain = V.IsEcho() ? SolarVoid::Life::EchoBiomass(*Data, V.Biomass, bNight) : SolarVoid::Life::PreyBiomass(*Data, V.Kind == ESVLifeKind::Animal, bNight);
	E.Biomass = float(E.Biomass + Gain);
	E.Hunger = float(SolarVoid::Life::HungerAfterFeeding(*Data, E.Hunger, Gain));
	E.BusyUntil = Now + SolarVoid::Life::FeedSeconds(*Data);
	E.Mind = ESVMind::Feed;
	E.TargetId = 0;
	UpdateStage(E);
	if (V.IsEcho())
	{
		Stats.EchoesEaten += 1;
	}
	else
	{
		Stats.Eaten += 1;
	}
	const uint64 VictimId = V.Id;
	if (!V.IsEcho())
	{
		DropPack(V);
	}
	Origins.Remove(V.IsEcho() ? V.OriginId : V.Id);
	Remove(VictimIndex);
	if (OnRemoved)
	{
		OnRemoved(VictimId);
	}
}

void FSVLifeSim::EatCarcass(int32 EaterIndex, int32 CarcassIndex, double Now)
{
	FSVLifeRecord& E = Records[EaterIndex];
	const FCarcass Body = Carcasses[CarcassIndex];
	const double Gain = Body.Biomass * (IsNight(Now) ? Data->Sun.NightBiomassMultiplier : 1.0);
	E.Biomass = float(E.Biomass + Gain);
	E.Hunger = float(SolarVoid::Life::HungerAfterFeeding(*Data, E.Hunger, Gain));
	E.BusyUntil = Now + SolarVoid::Life::FeedSeconds(*Data);
	E.Mind = ESVMind::Feed;
	E.TargetCarcass = 0;
	UpdateStage(E);
	Stats.CarcassesEaten += 1;
	Carcasses.RemoveAt(CarcassIndex);
	if (OnCarcassEaten)
	{
		OnCarcassEaten(Body.Id);
	}
}

bool FSVLifeSim::DamageEcho(int32 Index, double Damage, double StaggerS, double Now, int32 AttackerPlayer)
{
	if (!Records.IsValidIndex(Index) || !Records[Index].IsEcho() || Damage <= 0.0)
	{
		return false;
	}
	FSVLifeRecord& R = Records[Index];
	R.Health = float(R.Health - Damage);
	if (R.Health <= 0.0f)
	{
		const uint64 Id = R.Id;
		Origins.Remove(R.OriginId);
		Remove(Index);
		Stats.EchoesKilled += 1;
		if (OnRemoved)
		{
			OnRemoved(Id);
		}
		return true;
	}
	if (StaggerS > 0.0)
	{
		R.BusyUntil = FMath::Max(R.BusyUntil, Now + StaggerS);
	}
	// Whoever hurt it becomes its target, unless it is busy eating.
	if (AttackerPlayer != INDEX_NONE && Players.IsValidIndex(AttackerPlayer))
	{
		R.Mind = ESVMind::Hunt;
		R.TargetPlayer = AttackerPlayer;
		R.TargetId = 0;
		R.TargetCarcass = 0;
		R.Goal = Players[AttackerPlayer].Position;
	}
	return false;
}

bool FSVLifeSim::DamagePerson(int32 Index, double Damage, double Now, const FVector& From, bool bStand)
{
	if (!Records.IsValidIndex(Index) || Records[Index].Kind != ESVLifeKind::Person || Damage <= 0.0)
	{
		return false;
	}
	FSVLifeRecord& R = Records[Index];
	const FSVPeopleData& P = Data->Echoes.People;
	if (R.Health <= 0.0f)
	{
		R.Health = float(SolarVoid::Survivors::MaxHealth(*Data, R.HealthPoints));
	}
	R.Health = float(R.Health - Damage);
	if (R.Health <= 0.0f)
	{
		const uint64 Id = R.Id;
		const FVector Where = R.Position;
		DropPack(R);
		Origins.Remove(R.Id);
		Remove(Index);
		Stats.PeopleKilled += 1;
		// The body is food like any other (GAME_SPEC 5.2).
		AddCarcass(Where, SolarVoid::Life::PreyBiomass(*Data, false, false));
		if (OnRemoved)
		{
			OnRemoved(Id);
		}
		return true;
	}
	if (bStand)
	{
		return false; // M6.6: an armed person fighting an Echo they can beat keeps fighting
	}
	FVector Away = (R.Position - From).GetSafeNormal2D();
	if (Away.IsNearlyZero())
	{
		Away = R.Heading;
	}
	const double RangeCm = P.FleeRangeM * CmPerM;
	FVector Goal;
	if (Nav->NearestPassable(R.Position + Away * RangeCm * 2.0, RangeCm, Goal))
	{
		R.Goal = Goal;
	}
	R.Mind = ESVMind::Flee;
	R.ScaredUntil = Now + P.PersonFleeWhenHurtS;
	return false;
}

uint64 FSVLifeSim::AddCarcass(const FVector& Position, double Biomass)
{
	FCarcass& C = Carcasses.AddDefaulted_GetRef();
	C.Id = NextCarcassId++;
	C.Position = Position;
	C.Biomass = Biomass;
	return C.Id;
}

void FSVLifeSim::RemoveCarcass(uint64 Id)
{
	const int32 Index = CarcassIndexOf(Id);
	if (Index != INDEX_NONE)
	{
		Carcasses.RemoveAt(Index);
	}
}

void FSVLifeSim::MoveTo(int32 Index, const FVector& NewPosition, double AllowedCm)
{
	FSVLifeRecord& R = Records[Index];
	const double Moved = FVector::Dist2D(R.Position, NewPosition);
	if (AllowedCm >= 0.0)
	{
		Stats.MaxSpeedRatio = FMath::Max(Stats.MaxSpeedRatio, Moved / FMath::Max(AllowedCm, 1.0));
		if (Moved > AllowedCm * (1.0 + Data->Echoes.Sim.SpeedTolerance) + 5.0)
		{
			Stats.SpeedViolations += 1;
		}
	}
	if (Moved > 1.0 && Nav->IsDeepWaterAt(NewPosition))
	{
		Stats.WaterViolations += 1;
	}
	if (Moved > 1.0)
	{
		R.Heading = (NewPosition - R.Position).GetSafeNormal2D();
	}
	Rebucket(Index, R.Position, NewPosition);
	R.Position = NewPosition;
	if (R.IsEcho() && !R.bEscapedHome && Nav->ZoneAt(NewPosition) != R.Home)
	{
		// Permanent, even if it returns (GAME_SPEC 5.3).
		R.bEscapedHome = true;
		UpdateStage(R);
	}
}

bool FSVLifeSim::EnsureRoute(int32 Index)
{
	FSVLifeRecord& R = Records[Index];
	if (R.Mind == ESVMind::Idle || R.Mind == ESVMind::Feed || FVector::Dist2D(R.Position, R.Goal) < 50.0)
	{
		return false;
	}
	// A walled-in goal is searched for again only when the walkable area changes or the goal moves: the search is the
	// expensive part, and an Echo pressing a wall would otherwise run it every frame.
	if (R.bWalledIn && PressesThroughWalls(R) && R.RouteVersion == Nav->GetVersion() && FVector::Dist2D(R.RouteGoal, R.Goal) <= 400.0)
	{
		return false;
	}
	const bool bReplan = R.RouteVersion != Nav->GetVersion() || R.RouteIndex >= R.Route.Num() || FVector::Dist2D(R.RouteGoal, R.Goal) > 400.0;
	if (bReplan)
	{
		R.RouteIndex = 0;
		R.RouteGoal = R.Goal;
		R.RouteVersion = Nav->GetVersion();
		if (!Nav->FindPath(R.Position, R.Goal, Data->Echoes.Sim.PathMaxNodes, R.Route))
		{
			R.Route.Reset();
			// M5: an Echo pressing for a walled-in goal (a Core, or prey or a noise within sight) goes straight at it instead.
			// A far goal with no route (the search ran out of nodes) is given up as before, or every Echo would beeline.
			if (PressesThroughWalls(R))
			{
				R.bWalledIn = true;
				return false;
			}
			R.Mind = ESVMind::Idle;
			return false;
		}
		R.bWalledIn = false;
		// M6: a wall-breaker does not go the long way round to a goal it is pressing for; it goes through.
		if (Data->Echoes.StageDef(R.Stage).bBreaksWalls && PressesThroughWalls(R))
		{
			double Length = 0.0;
			FVector From = R.Position;
			for (const FVector& P : R.Route)
			{
				Length += FVector::Dist2D(From, P);
				From = P;
			}
			// The search ends at the nearest open cell when the goal itself is walled in: a route that stops short is a wall too.
			const bool bStopsShort = !R.Route.IsEmpty() && FVector::Dist2D(R.Route.Last(), R.Goal) > 200.0;
			if (bStopsShort || Length > Data->Echoes.DetourFactor * FMath::Max(FVector::Dist2D(R.Position, R.Goal), 100.0))
			{
				R.Route.Reset();
				R.bWalledIn = true;
				return false;
			}
		}
	}
	return R.RouteIndex < R.Route.Num();
}

bool FSVLifeSim::FollowRoute(int32 Index, double BudgetCm)
{
	if (!EnsureRoute(Index))
	{
		return false;
	}
	FSVLifeRecord& R = Records[Index];
	FVector Pos = R.Position;
	double Left = BudgetCm;
	while (Left > 0.0 && R.RouteIndex < R.Route.Num())
	{
		const FVector Next = R.Route[R.RouteIndex];
		const double D = FVector::Dist2D(Pos, Next);
		if (D <= Left)
		{
			Pos = Next;
			Left -= D;
			R.RouteIndex += 1;
		}
		else
		{
			Pos = Pos + (Next - Pos) * (Left / D);
			double Z = 0.0;
			if (Nav->GroundZ(Pos, Z))
			{
				Pos.Z = Z;
			}
			Left = 0.0;
		}
	}
	MoveTo(Index, Pos, BudgetCm);
	return true;
}

void FSVLifeSim::TravelUpdate(int32 Index, double Now)
{
	const FSVEchoSimData& S = Data->Echoes.Sim;
	double Elapsed = Now - Records[Index].LastTravel;
	Records[Index].LastTravel = Now;
	Records[Index].NextTravel = Now + S.TravelIntervalS;
	Stats.TravelUpdates += 1;

	Index = AdvanceNeeds(Index, Now);
	FSVLifeRecord& R = Records[Index];
	R.NextTravel = FMath::Max(R.NextTravel, Now + 0.001);
	if (R.IsEcho() && R.BusyUntil > Now)
	{
		return;
	}
	if (R.IsEcho() && R.BusyUntil > Now - Elapsed)
	{
		Elapsed = Now - R.BusyUntil; // fed for part of the interval
	}
	Think(Index, Now, [](const FVector&, const FVector&) { return false; });
	// GAME_SPEC 5.5 step 4: Distance = StageSpeed x 0.5 x ElapsedSeconds.
	const double Budget = SpeedMps(Records[Index]) * CmPerM * S.TravelSpeedFactor * Elapsed;
	const bool bRouted = FollowRoute(Index, Budget);

	{
		// Walled in: no route at all, or the route ends at the nearest open ground short of the goal and the Echo is there.
		const FSVLifeRecord& M = Records[Index];
		const bool bShortRoute = M.Route.Num() > 0 && M.RouteIndex >= M.Route.Num() && FVector::Dist2D(M.Route.Last(), M.Goal) > 150.0;
		if (PressesThroughWalls(M) && ((!bRouted && (M.bWalledIn || M.bCoreTarget || M.bRazeTarget)) || bShortRoute))
		{
			PushThrough(Index, Now, Budget, Elapsed);
		}
	}
	// Step 6: resolve what it met on the way (M6.6: a person's fight is settled over the time that passed).
	Resolve(Index, Now, S.EncounterRadiusM * CmPerM, FMath::Max(Elapsed, 0.001));

	if (Records.IsValidIndex(Index))
	{
		ScheduleTurn(Records[Index], Now);
	}
}


bool FSVLifeSim::PressesThroughWalls(const FSVLifeRecord& R) const
{
	if (!R.IsEcho() || (R.Mind != ESVMind::Hunt && R.Mind != ESVMind::Investigate))
	{
		return false;
	}
	// A player with no route to them is given up as before (M2-M4 balance): pressing through made Echoes swarm players.
	// M6: a wall-breaker (Brute and up, GAME_SPEC 5.1) comes through the walls for a player too.
	const bool bBreaker = Data->Echoes.StageDef(R.Stage).bBreaksWalls;
	if (R.TargetPlayer != INDEX_NONE && !bBreaker)
	{
		return false;
	}
	return R.bCoreTarget || R.bRazeTarget || FVector::Dist2D(R.Position, R.Goal) <= Data->Echoes.Sim.SightRangeM * CmPerM;
}

void FSVLifeSim::PushThrough(int32 Index, double Now, double BudgetCm, double ElapsedS)
{
	const FSVEchoSimData& S = Data->Echoes.Sim;
	FSVLifeRecord& R = Records[Index];
	const FVector Toward = (R.Goal - R.Position).GetSafeNormal2D();
	if (Toward.IsNearlyZero())
	{
		return;
	}
	// Straight at the goal, as far as the ground is open.
	const double Want = FMath::Min(BudgetCm, FVector::Dist2D(R.Goal, R.Position));
	double Open = Want;
	if (!Nav->LineClear(R.Position, R.Position + Toward * Want))
	{
		double Lo = 0.0;
		double Hi = Want;
		for (int32 I = 0; I < 8; ++I)
		{
			const double Mid = (Lo + Hi) * 0.5;
			(Nav->LineClear(R.Position, R.Position + Toward * Mid) ? Lo : Hi) = Mid;
		}
		Open = Lo;
	}
	if (Open > 1.0)
	{
		FVector To = R.Position + Toward * Open;
		double Z = 0.0;
		if (Nav->GroundZ(To, Z))
		{
			To.Z = Z;
		}
		MoveTo(Index, To, BudgetCm);
	}
	// Then hit what is in the way (GAME_SPEC 5.5 step 6), as often as its attack rate allows over the time since the last update.
	FSVLifeRecord& M = Records[Index];
	if (!World.AttackStructure || S.AttackIntervalS <= 0.0)
	{
		return;
	}
	const int32 Blows = FMath::Max(1, FMath::FloorToInt(ElapsedS / S.AttackIntervalS));
	const FSVEchoStageDef& Def = Data->Echoes.StageDef(M.Stage);
	if (World.AttackStructure(M.Position, Toward, S.AttackRangeM * CmPerM + 80.0 + Def.CapsuleRadiusCm, Def.Damage * Def.StructureMultiplier * Blows))
	{
		Stats.SimStructureHits += Blows;
	}
	M.NextAttack = Now + S.AttackIntervalS;
}

void FSVLifeSim::ScheduleTurn(FSVLifeRecord& R, double Now) const
{
	// A person about to turn is updated at that moment, not up to one interval later.
	if (R.IsEcho() || R.bResists)
	{
		return;
	}
	const double Rate = SolarVoid::Life::ExposurePerSecond(*Data, !World.IsDay || World.IsDay(Now), false, R.RateScale);
	if (Rate > 0.0)
	{
		R.NextTravel = FMath::Min(R.NextTravel, Now + (Data->Sun.ExposureMax - R.Exposure) / Rate + 0.01);
	}
}

void FSVLifeSim::Tick(double Now)
{
	const double Start = FPlatformTime::Seconds();
	const double Memory = Data->Echoes.Sim.NoiseMemoryS;
	Noises.RemoveAll([Now, Memory](const FNoise& N) { return Now - N.Time > Memory; });

	const int32 MaxIndex = Records.GetMaxIndex();
	int32 Budget = Data->Echoes.Sim.TravelUpdatesPerFrame;
	const double StopAt = Start + Data->Echoes.Sim.TravelBudgetMs / 1000.0;
	for (int32 Scanned = 0; Scanned < MaxIndex && Budget > 0; ++Scanned)
	{
		// The time budget is checked every 8 updates (the clock read is not free); the rest wait for the next frame.
		if ((Budget & 7) == 0 && FPlatformTime::Seconds() >= StopAt)
		{
			break;
		}
		Cursor = Cursor >= Records.GetMaxIndex() ? 0 : Cursor;
		const int32 Index = Cursor++;
		if (!Records.IsValidIndex(Index))
		{
			continue;
		}
		const FSVLifeRecord& R = Records[Index];
		if (!R.bHasActor && Now >= R.NextTravel)
		{
			TravelUpdate(Index, Now);
			--Budget;
		}
	}
	Stats.LongestTickMs = FMath::Max(Stats.LongestTickMs, (FPlatformTime::Seconds() - Start) * 1000.0);
}

bool FSVLifeSim::AuditOrigins(FString& OutProblem) const
{
	for (const FSVLifeRecord& R : Records)
	{
		if (!R.IsEcho())
		{
			continue;
		}
		const FOrigin* Origin = Origins.Find(R.OriginId);
		if (!Origin)
		{
			OutProblem = FString::Printf(TEXT("Echo %llu has no recorded origin (claimed %llu)"), R.Id, R.OriginId);
			return false;
		}
		if (Origin->Kind == ESVLifeKind::Echo || Origin->Kind != R.OriginKind)
		{
			OutProblem = FString::Printf(TEXT("Echo %llu origin %llu is not a person or animal"), R.Id, R.OriginId);
			return false;
		}
		if (Origin->Zone != R.Home || Origin->Generation != R.HomeGeneration)
		{
			OutProblem = FString::Printf(TEXT("Echo %llu home %s gen %d does not match where %llu turned (%s gen %d)"),
				R.Id, *R.Home.ToString(), R.HomeGeneration, R.OriginId, *Origin->Zone.ToString(), Origin->Generation);
			return false;
		}
	}
	return true;
}

TMap<FZoneCoord, int32> FSVLifeSim::GatherZoneGenerations() const
{
	TMap<FZoneCoord, int32> Out;
	for (const FSVLifeRecord& R : Records)
	{
		const FZoneCoord Here = Nav->ZoneAt(R.Position);
		if (!Out.Contains(Here))
		{
			Out.Add(Here, World.ZoneGeneration ? World.ZoneGeneration(Here) : 0);
		}
	}
	return Out;
}

TSharedRef<FJsonObject> FSVLifeSim::Save(const FDateTime& NowUtc, double NowServer, const TMap<FZoneCoord, int32>* ZoneGenerations) const
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);
	Root->SetStringField(TEXT("saved_utc_ticks"), LexToString(NowUtc.GetTicks()));
	Root->SetStringField(TEXT("next_id"), LexToString(NextId));
	TArray<TSharedPtr<FJsonValue>> List;
	for (const FSVLifeRecord& R : Records)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("id"), LexToString(R.Id));
		O->SetNumberField(TEXT("kind"), int32(R.Kind));
		O->SetArrayField(TEXT("pos"), VecJson(R.Position));
		O->SetArrayField(TEXT("home_spot"), VecJson(R.HomeSpot));
		O->SetNumberField(TEXT("home_x"), R.Home.X);
		O->SetNumberField(TEXT("home_y"), R.Home.Y);
		O->SetNumberField(TEXT("home_gen"), R.HomeGeneration);
		const FZoneCoord Here = Nav->ZoneAt(R.Position);
		const int32* Known = ZoneGenerations ? ZoneGenerations->Find(Here) : nullptr;
		O->SetNumberField(TEXT("zone_gen"), Known ? *Known : ZoneGenerations ? 0 : World.ZoneGeneration ? World.ZoneGeneration(Here) : 0);
		O->SetNumberField(TEXT("exposure"), R.Exposure);
		O->SetNumberField(TEXT("rate"), R.RateScale);
		O->SetBoolField(TEXT("resists"), R.bResists);
		O->SetStringField(TEXT("origin"), LexToString(R.OriginId));
		O->SetNumberField(TEXT("origin_kind"), int32(R.OriginKind));
		O->SetBoolField(TEXT("escaped"), R.bEscapedHome);
		O->SetNumberField(TEXT("stage"), R.Stage);
		O->SetNumberField(TEXT("biomass"), R.Biomass);
		O->SetNumberField(TEXT("health"), R.Health);
		O->SetNumberField(TEXT("hunger"), R.Hunger);
		O->SetBoolField(TEXT("leaving_fade"), R.bLeavingFade);
		if (R.Kind == ESVLifeKind::Person)
		{
			// M6.6: name, items, owner and training.
			O->SetStringField(TEXT("name"), R.Name);
			TArray<TSharedPtr<FJsonValue>> Pack;
			for (const FSVItemStack& S : R.Pack)
			{
				TSharedRef<FJsonObject> I = MakeShared<FJsonObject>();
				I->SetStringField(TEXT("item"), S.Item.ToString());
				I->SetNumberField(TEXT("count"), S.Count);
				I->SetNumberField(TEXT("loaded"), S.Loaded);
				I->SetNumberField(TEXT("wear"), S.Wear);
				I->SetNumberField(TEXT("repairs"), S.Repairs);
				I->SetNumberField(TEXT("reinforced"), S.Reinforced);
				I->SetNumberField(TEXT("honed"), S.Honed);
				Pack.Add(MakeShared<FJsonValueObject>(I));
			}
			O->SetArrayField(TEXT("pack"), Pack);
			if (R.IsRecruit())
			{
				O->SetStringField(TEXT("owner"), R.Owner);
				O->SetStringField(TEXT("owner_name"), R.OwnerName);
				O->SetNumberField(TEXT("recruit_mode"), int32(R.RecruitMode));
				O->SetArrayField(TEXT("home_base"), VecJson(R.HomeBase));
			}
			O->SetNumberField(TEXT("health_points"), R.HealthPoints);
			O->SetNumberField(TEXT("damage_points"), R.DamagePoints);
		}
		List.Add(MakeShared<FJsonValueObject>(O));
	}
	Root->SetArrayField(TEXT("records"), List);
	TArray<TSharedPtr<FJsonValue>> OriginList;
	for (const TPair<uint64, FOrigin>& Pair : Origins)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("id"), LexToString(Pair.Key));
		O->SetNumberField(TEXT("kind"), int32(Pair.Value.Kind));
		O->SetNumberField(TEXT("x"), Pair.Value.Zone.X);
		O->SetNumberField(TEXT("y"), Pair.Value.Zone.Y);
		O->SetNumberField(TEXT("gen"), Pair.Value.Generation);
		OriginList.Add(MakeShared<FJsonValueObject>(O));
	}
	Root->SetArrayField(TEXT("origins"), OriginList);
	return Root;
}

void FSVLifeSim::Load(const FJsonObject& Json, const FDateTime& NowUtc, double NowServer)
{
	uint64 SavedNext = 1;
	LexFromString(SavedNext, *Json.GetStringField(TEXT("next_id")));
	const TArray<TSharedPtr<FJsonValue>>* OriginList = nullptr;
	if (Json.TryGetArrayField(TEXT("origins"), OriginList))
	{
		for (const TSharedPtr<FJsonValue>& V : *OriginList)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			uint64 Id = 0;
			LexFromString(Id, *O->GetStringField(TEXT("id")));
			Origins.Add(Id, { ESVLifeKind(O->GetIntegerField(TEXT("kind"))), FZoneCoord(O->GetIntegerField(TEXT("x")), O->GetIntegerField(TEXT("y"))), int32(O->GetIntegerField(TEXT("gen"))) });
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	int32 Dropped = 0;
	if (Json.TryGetArrayField(TEXT("records"), List))
	{
		for (const TSharedPtr<FJsonValue>& V : *List)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FSVLifeRecord R;
			R.Kind = ESVLifeKind(O->GetIntegerField(TEXT("kind")));
			R.Position = JsonVec(*O, TEXT("pos"));
			R.HomeSpot = JsonVec(*O, TEXT("home_spot"));
			R.Home = FZoneCoord(O->GetIntegerField(TEXT("home_x")), O->GetIntegerField(TEXT("home_y")));
			R.HomeGeneration = O->GetIntegerField(TEXT("home_gen"));
			R.Exposure = float(O->GetNumberField(TEXT("exposure")));
			R.RateScale = float(O->GetNumberField(TEXT("rate")));
			R.bResists = O->GetBoolField(TEXT("resists"));
			LexFromString(R.OriginId, *O->GetStringField(TEXT("origin")));
			R.OriginKind = ESVLifeKind(O->GetIntegerField(TEXT("origin_kind")));
			R.bEscapedHome = O->GetBoolField(TEXT("escaped"));
			R.Stage = uint8(O->GetIntegerField(TEXT("stage")));
			R.Biomass = float(O->GetNumberField(TEXT("biomass")));
			R.Health = float(O->GetNumberField(TEXT("health")));
			R.Hunger = float(O->GetNumberField(TEXT("hunger")));
			R.bLeavingFade = O->GetBoolField(TEXT("leaving_fade"));
			if (R.Kind == ESVLifeKind::Person)
			{
				O->TryGetStringField(TEXT("name"), R.Name);
				const TArray<TSharedPtr<FJsonValue>>* Pack = nullptr;
				if (O->TryGetArrayField(TEXT("pack"), Pack))
				{
					for (const TSharedPtr<FJsonValue>& IV : *Pack)
					{
						const TSharedPtr<FJsonObject> I = IV->AsObject();
						FSVItemStack S;
						S.Item = FName(*I->GetStringField(TEXT("item")));
						S.Count = int32(I->GetIntegerField(TEXT("count")));
						S.Loaded = int32(I->GetIntegerField(TEXT("loaded")));
						S.Wear = int32(I->GetIntegerField(TEXT("wear")));
						S.Repairs = int32(I->GetIntegerField(TEXT("repairs")));
						S.Reinforced = int32(I->GetIntegerField(TEXT("reinforced")));
						S.Honed = int32(I->GetIntegerField(TEXT("honed")));
						if (Data->Items.Find(S.Item) && S.Count > 0)
						{
							R.Pack.Add(S);
						}
					}
				}
				int32 Mode = 0;
				if (O->TryGetNumberField(TEXT("recruit_mode"), Mode))
				{
					R.RecruitMode = ESVRecruitMode(FMath::Clamp(Mode, 0, 2));
					O->TryGetStringField(TEXT("owner"), R.Owner);
					O->TryGetStringField(TEXT("owner_name"), R.OwnerName);
					R.HomeBase = JsonVec(*O, TEXT("home_base"));
				}
				O->TryGetNumberField(TEXT("health_points"), R.HealthPoints);
				O->TryGetNumberField(TEXT("damage_points"), R.DamagePoints);
			}
			uint64 SavedId = 0;
			LexFromString(SavedId, *O->GetStringField(TEXT("id")));
			// A record inside a zone that has collapsed or reset since the save is gone (GAME_SPEC 5.5).
			const FZoneCoord Here = Nav->ZoneAt(R.Position);
			const int32 GenNow = World.ZoneGeneration ? World.ZoneGeneration(Here) : 0;
			if (!Nav->IsZoneOpen(Here) || GenNow != int32(O->GetIntegerField(TEXT("zone_gen"))))
			{
				Origins.Remove(R.IsEcho() ? R.OriginId : SavedId);
				++Dropped;
				continue;
			}
			R.NeedsTime = NowServer;
			R.LastTravel = NowServer;
			R.NextTravel = NowServer + Data->Echoes.Sim.TravelIntervalS * Unit(SavedId);
			ScheduleTurn(R, NowServer);
			// Keep saved ids so origins still match.
			NextId = SavedId;
			const int32 Index = Add(MoveTemp(R));
			check(Records[Index].Id == SavedId);
		}
	}
	NextId = FMath::Max(SavedNext, NextId + 1);
	Stats.LostToCollapse += Dropped;
}
