// M5: building and destruction (GAME_SPEC 9). The Build module owns the structure rules; the game mode pays for pieces,
// hands out salvage, keeps the Bank and chest actors that stand for built pieces, drops chest contents on the ground,
// sets off explosives, warns plot owners and lets Echoes attack structures that are in their way.

#include "SVGameMode.h"

#include "EngineUtils.h"
#include "Engine/OverlapResult.h"
#include "SVBuildSubsystem.h"
#include "SVCharacter.h"
#include "SVCharge.h"
#include "SVGameData.h"
#include "SVLifeCharacter.h"
#include "SVLifeSubsystem.h"
#include "SVLootContainer.h"
#include "SVLootSubsystem.h"
#include "SVNoiseSubsystem.h"
#include "SVPlayerController.h"
#include "SVPlayerTypes.h"
#include "SVVehicle.h"
#include "SVVehicleSubsystem.h"
#include "SVZoneActor.h"
#include "SVZoneLayout.h"
#include "SVZoneManagerSubsystem.h"
#include "SolarVoidNetLog.h"

namespace
{
	constexpr double Cm = 100.0;

	FString Describe(const TArray<FSVItemCost>& Items)
	{
		TArray<FString> Parts;
		for (const FSVItemCost& C : Items)
		{
			const FSVItemDef* Def = FSVGameData::Get().Items.Find(C.Item);
			Parts.Add(FString::Printf(TEXT("%d %s"), C.Count, Def ? *Def->Name : *C.Item.ToString()));
		}
		return Parts.IsEmpty() ? FString(TEXT("nothing")) : FString::Join(Parts, TEXT(", "));
	}

	FString Duration(double Seconds)
	{
		return Seconds >= 5400.0 ? FString::Printf(TEXT("%.1f h"), Seconds / 3600.0) : Seconds >= 90.0 ? FString::Printf(TEXT("%.0f min"), Seconds / 60.0)
			: FString::Printf(TEXT("%.0f s"), FMath::Max(0.0, Seconds));
	}

	/** What a piece costs to place: a Claim Marker costs the claim (building.json claim_cost). */
	TArray<FSVItemCost> CostOf(const FSVGameData& Data, const FSVPieceDef& Def, const ASVCharacter& Body)
	{
		if (Def.Kind == ESVPieceKind::ClaimMarker)
		{
			return Data.Building.ClaimCost;
		}
		// M6.3: the Building skill makes pieces cheaper (rounded up, never below 1). Salvage stays a share of the full cost,
		// and the data keeps building_cost <= 1 - salvage_fraction, so salvaging never pays back more than was paid.
		TArray<FSVItemCost> Cost = Def.Cost;
		const double Reduction = Body.SkillReduction(TEXT("building"), TEXT("building_cost"));
		for (FSVItemCost& C : Cost)
		{
			C.Count = SolarVoid::SkillRules::ReducedCost(C.Count, Reduction);
		}
		return Cost;
	}
}

void ASVGameMode::BindBuild()
{
	UWorld* World = GetWorld();
	USVBuildSubsystem* Build = World->GetSubsystem<USVBuildSubsystem>();
	if (!Build || !Build->IsRunning())
	{
		return;
	}
	Build->OnPieceAdded.AddUObject(this, &ASVGameMode::HandlePieceAdded);
	Build->OnPieceRemoved.AddUObject(this, &ASVGameMode::HandlePieceRemoved);
	Build->OnPlotTimerStarted.AddUObject(this, &ASVGameMode::HandlePlotTimer);
	Build->OnPlotLost.AddUObject(this, &ASVGameMode::HandlePlotLost);
	Build->OnCoreLost.AddUObject(this, &ASVGameMode::HandleCoreLost);
	Build->OnCoreRestored.AddUObject(this, &ASVGameMode::HandleCoreRestored);
	TWeakObjectPtr<USVBuildSubsystem> WeakBuild(Build);
	if (USVLifeSubsystem* Life = World->GetSubsystem<USVLifeSubsystem>())
	{
		TWeakObjectPtr<USVLifeSubsystem> WeakLife(Life);
		Build->OnObstaclesChanged.AddWeakLambda(Life, [WeakLife](const FZoneCoord& Coord, const TArray<FBox2D>& Blocked, const TArray<FBox2D>& Cleared)
		{
			if (WeakLife.IsValid())
			{
				WeakLife->SetZoneObstacles(Coord, Blocked, Cleared);
			}
		});
		// GAME_SPEC 9.3: Echoes attack structures only when something in them draws them (noise, food) and a wall is in the way.
		Life->AttackStructure = [WeakBuild](const FVector& Feet, const FVector& Toward, double ReachCm, double Damage)
		{
			return WeakBuild.IsValid() && WeakBuild->EchoAttack(Feet + Toward * ReachCm * 0.5 + FVector(0.0, 0.0, 100.0), ReachCm, Damage);
		};
		Life->FindAnchorCore = [WeakBuild](const FVector& At, FVector& OutCore)
		{
			return WeakBuild.IsValid() && WeakBuild->IsRunning() && WeakBuild->NearestAnchorCore(At, OutCore);
		};
		// M6: an Apex goes for buildings (generated ones and built pieces alike).
		Life->FindNearestStructure = [WeakBuild](const FVector& At, double RadiusCm, FVector& OutPoint)
		{
			return WeakBuild.IsValid() && WeakBuild->IsRunning() && WeakBuild->FindStructureNear(At + FVector(0.0, 0.0, 100.0), RadiusCm, OutPoint);
		};
	}
	TWeakObjectPtr<ASVGameMode> WeakThis(this);
	Services->BuildPiece = [WeakThis](ASVCharacter& Body, FName Piece, const FVector& Aim, double Yaw)
	{
		if (ASVGameMode* Self = WeakThis.Get()) { Self->HandleBuildPiece(Body, Piece, Aim, Yaw); }
	};
	Services->StructureOp = [WeakThis](ASVCharacter& Body, ESVStructureOp Op, const FVector& Eye, const FVector& Dir)
	{
		if (ASVGameMode* Self = WeakThis.Get()) { Self->HandleStructureOp(Body, Op, Eye, Dir); }
	};
	Services->MoveCore = [WeakThis](ASVCharacter& Body, const FVector& Aim, double Yaw, FString& OutWhy)
	{
		ASVGameMode* Self = WeakThis.Get();
		return Self && Self->HandleMoveCore(Body, Aim, Yaw, OutWhy);
	};
	Services->CheckPlacement = [WeakThis](ASVCharacter& Body, FName Piece, const FVector& Aim, double Yaw, bool bMoveCore, FString& OutWhy)
	{
		const ASVGameMode* Self = WeakThis.Get();
		return Self && Self->HandleCheckPlacement(Body, Piece, Aim, Yaw, bMoveCore, OutWhy);
	};
	Services->PlaceExplosive = [WeakThis](ASVCharacter& Body, const FSVItemDef& Item, const FVector& Eye, const FVector& Dir)
	{
		ASVGameMode* Self = WeakThis.Get();
		return Self && Self->HandlePlaceExplosive(Body, Item, Eye, Dir);
	};
	Services->CanOpenChest = [WeakThis](ASVCharacter& Body, AActor& Chest)
	{
		const ASVGameMode* Self = WeakThis.Get();
		return Self && Self->CanOpenChest(Body, Chest);
	};
	Services->GainLife = [WeakThis](ASVCharacter& Body, FString& OutWhy)
	{
		ASVGameMode* Self = WeakThis.Get();
		return Self && Self->HandleGainLife(Body, OutWhy);
	};
	// M6.3 Pulse: Echo records near a point, at every simulation level (a body or not).
	Services->EchoesNear = [WeakThis](const FVector& At, double RadiusCm, TArray<FVector>& Out)
	{
		const ASVGameMode* Self = WeakThis.Get();
		const USVLifeSubsystem* Life = Self ? Self->GetWorld()->GetSubsystem<USVLifeSubsystem>() : nullptr;
		if (!Life || !Life->IsRunning())
		{
			return;
		}
		TArray<int32> Near;
		Life->GetSim().Near(At, RadiusCm, Near);
		for (const int32 Index : Near)
		{
			const FSVLifeRecord& R = Life->GetSim().At(Index);
			if (R.IsEcho())
			{
				const ASVLifeCharacter* Actor = Life->FindActor(R.Id);
				Out.Add(Actor ? Actor->GetActorLocation() : R.Position);
			}
		}
	};
	// M6.3 Scavenging: one more single roll from the box's own table.
	Services->ExtraLootRoll = [](ASVLootContainer& Box)
	{
		const FSVGameData& Data = FSVGameData::Get();
		const FSVLootTable* Table = Data.FindLootTable(Box.ExtraRollTable);
		if (!Table)
		{
			return false;
		}
		FSVLootTable One = *Table;
		One.Rolls.Min = 1;
		One.Rolls.Max = 1;
		const TArray<FSVItemStack> More = SolarVoid::Loot::Roll(Data, One, Box.ExtraRollSeed ^ 0x9e3779b97f4a7c15ull);
		for (const FSVItemStack& S : More)
		{
			{ FSVItemStack Copy = S; Copy.Loaded = 0; Box.GetContents().AddStack(Data, Copy, S.Count, -1, -1.0); }
		}
		Box.ServerContentsChanged();
		return !More.IsEmpty();
	};
	// M6.4: crafting stations within reach on a plot the player owns.
	Services->StationNear = [WeakThis](const ASVCharacter& Body)
	{
		const ASVGameMode* Self = WeakThis.Get();
		const USVBuildSubsystem* Build = Self ? Self->GetWorld()->GetSubsystem<USVBuildSubsystem>() : nullptr;
		return Build && Build->IsRunning() ? Build->StationNear(Body.GetPlayerKey(), Body.GetActorLocation(), FSVGameData::Get().Recipes.StationReachM * 100.0) : ESVStation::Hand;
	};
	// M6.5: gas stations, items dropped by the drone, vehicle noise and running people over.
	Services->FuelStationLitres = [WeakThis](const FVector& At)
	{
		const ASVGameMode* Self = WeakThis.Get();
		const USVVehicleSubsystem* Vehicles = Self ? Self->GetWorld()->GetSubsystem<USVVehicleSubsystem>() : nullptr;
		return Vehicles ? Vehicles->StationLitres(At) : -1.0;
	};
	Services->DrawStationFuel = [WeakThis](const FVector& At, double Litres)
	{
		const ASVGameMode* Self = WeakThis.Get();
		USVVehicleSubsystem* Vehicles = Self ? Self->GetWorld()->GetSubsystem<USVVehicleSubsystem>() : nullptr;
		return Vehicles ? Vehicles->DrawStationFuel(At, Litres) : 0.0;
	};
	Services->DropItems = [WeakThis](const FVector& Feet, const TArray<FSVItemStack>& Items)
	{
		const ASVGameMode* Self = WeakThis.Get();
		if (USVLootSubsystem* Loot = Self ? Self->GetWorld()->GetSubsystem<USVLootSubsystem>() : nullptr)
		{
			Loot->DropLooseItems(Feet, Items);
		}
	};
	ASVVehicle::OnNoise = [WeakThis](const FVector& Location, double RadiusCm, AActor* Source)
	{
		const ASVGameMode* Self = WeakThis.Get();
		if (USVNoiseSubsystem* Noise = Self ? Self->GetWorld()->GetSubsystem<USVNoiseSubsystem>() : nullptr)
		{
			Noise->ReportNoise(Location, float(RadiusCm), Source, TEXT("vehicle"));
		}
	};
	ASVVehicle::CanRunOver = [WeakThis](ASVCharacter& Driver, ASVCharacter& Victim)
	{
		ASVGameMode* Self = WeakThis.Get();
		return Self && Self->HandlePlayerHit(Driver, Victim, false);
	};
}

bool ASVGameMode::HandleGainLife(ASVCharacter& Body, FString& OutWhy)
{
	FSVCharacterRecord* Record = FindRecord(Body.GetPlayerKey());
	if (!Record)
	{
		OutWhy = TEXT("No record");
		return false;
	}
	const int32 Max = FSVGameData::Get().Progression.LivesMaxRemaining;
	if (Record->LivesRemaining >= Max)
	{
		// GAME_SPEC 6.3: never above the maximum; the life stays in the drop for someone else.
		OutWhy = FString::Printf(TEXT("You already have the most lives anyone can (%d)"), Max);
		++Stats.LivesRefused;
		return false;
	}
	Record->LivesRemaining += 1;
	++Stats.LivesGained;
	UpdatePlayerState(Cast<APlayerController>(Body.GetController()));
	SaveAccount(Body.GetPlayerKey().Left(Body.GetPlayerKey().Find(TEXT("/"))));
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVLifeGained: %s now has %d remaining"), *Record->Name, Record->LivesRemaining);
	return true;
}

void ASVGameMode::HandleBuildPiece(ASVCharacter& Body, FName Piece, const FVector& Aim, double Yaw)
{
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	const FSVGameData& Data = FSVGameData::Get();
	const FSVPieceDef* Def = Data.Building.FindPiece(Piece);
	if (!Build || !Build->IsRunning() || !Def || Body.IsDead())
	{
		return;
	}
	const TArray<FSVItemCost> Cost = CostOf(Data, *Def, Body);
	for (const FSVItemCost& C : Cost)
	{
		if (Body.GetServerInventory().Count(C.Item) < C.Count)
		{
			Body.ClientNotice(FString::Printf(TEXT("%s needs %s"), *Def->Name, *Describe(Cost)));
			return;
		}
	}
	FString Why;
	int32 Id = INDEX_NONE;
	FZoneCoord Zone;
	if (!Build->PlacePiece(Body.GetPlayerKey(), Body.GetCharacterName(), Piece, Aim, Yaw, Body.GetActorLocation(), Why, Id, Zone))
	{
		Body.ClientNotice(Why);
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVBuildRefused: %s %s: %s"), *Body.GetPlayerKey(), *Piece.ToString(), *Why);
		return;
	}
	// The cost was there a moment ago and nothing ran in between, so this cannot fail; check anyway and undo if it does.
	if (!Body.ServerTakeItems(Cost))
	{
		TArray<FSVItemCost> Ignored;
		Build->SalvagePiece(Body.GetPlayerKey(), Zone, Id, Body.GetActorLocation(), Why, Ignored);
		Body.ClientNotice(TEXT("Missing materials"));
		return;
	}
	// Building trains the Building skill; a piece put up again and again in the same spot counts less each time.
	Body.ServerSkillGain(TEXT("building"), TEXT("building_piece"),
		HashCombine(GetTypeHash(FIntVector(FMath::RoundToInt32(Aim.X / 100.0), FMath::RoundToInt32(Aim.Y / 100.0), FMath::RoundToInt32(Aim.Z / 100.0))), GetTypeHash(Piece)));
	if (Def->Kind == ESVPieceKind::ClaimMarker)
	{
		Body.ClientAlert(TEXT("Plot claimed. Build on it within 3 days or it is lost."), false);
	}
	else
	{
		Body.ClientNotice(FString::Printf(TEXT("Built %s"), *Def->Name));
	}
}

void ASVGameMode::GiveOrDrop(ASVCharacter& Body, const TArray<FSVItemCost>& Items)
{
	TArray<FSVItemStack> Left;
	for (const FSVItemCost& C : Items)
	{
		const int32 Given = Body.ServerGiveItem(C.Item, C.Count);
		if (Given < C.Count)
		{
			FSVItemStack S;
			S.Item = C.Item;
			S.Count = C.Count - Given;
			Left.Add(S);
		}
	}
	if (!Left.IsEmpty())
	{
		if (USVLootSubsystem* Loot = GetWorld()->GetSubsystem<USVLootSubsystem>())
		{
			Loot->DropLooseItems(Body.GetActorLocation() - FVector(0.0, 0.0, Body.GetSimpleCollisionHalfHeight()), Left);
		}
		Body.ClientNotice(TEXT("Your hands are full: the rest is on the ground"));
	}
}

void ASVGameMode::HandleStructureOp(ASVCharacter& Body, ESVStructureOp Op, const FVector& Eye, const FVector& Dir)
{
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	const FSVGameData& Data = FSVGameData::Get();
	if (!Build || !Build->IsRunning() || Body.IsDead())
	{
		return;
	}
	FZoneCoord Zone;
	int32 Id = INDEX_NONE;
	if (!Build->PieceInFront(Eye, Dir, Data.Building.BuildReachM * Cm, Zone, Id))
	{
		FHitResult Hit;
		FCollisionObjectQueryParams Objects(ECC_WorldStatic);
		const bool bHit = GetWorld()->LineTraceSingleByObjectType(Hit, Eye, Eye + Dir * Data.Building.BuildReachM * Cm, Objects);
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVBuildAim: %s found no piece in view (eye %s, dir %s; hit %s / %s at %.0f cm)"), *Body.GetPlayerKey(), *Eye.ToCompactString(), *Dir.ToCompactString(),
			bHit && Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("nothing"), bHit && Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("-"), bHit ? Hit.Distance : 0.0f);
		Body.ClientNotice(TEXT("No built piece in view"));
		return;
	}
	FString Why;
	if (Op == ESVStructureOp::MoveCore)
	{
		// Owner ruling: the plot owner may move the Core around the base. Here the move only starts; nothing changes yet.
		const FSVPlacedPiece* Piece = Build->FindPiece(Zone, Id);
		const FSVPieceDef* Def = Piece ? Data.Building.FindPiece(Piece->Piece) : nullptr;
		const FSVPlotState* Plot = Piece ? Build->FindPlot(Zone, Piece->Plot) : nullptr;
		if (!Def || Def->Kind != ESVPieceKind::Core)
		{
			Body.ClientNotice(TEXT("Aim at your Core to move it"));
			return;
		}
		if (!Plot || Plot->Owner != Body.GetPlayerKey())
		{
			Body.ClientNotice(TEXT("Not your Core"));
			return;
		}
		CoreMoves.Add(Body.GetPlayerKey(), TPair<FZoneCoord, int32>(Zone, Id));
		Body.ClientCoreMove(true, float(Piece->Transform.Rotator().Yaw));
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVCoreMove: %s started moving Core #%d in %s"), *Body.GetPlayerKey(), Id, *Zone.ToString());
		return;
	}
	if (Op == ESVStructureOp::Salvage)
	{
		TArray<FSVItemCost> Items;
		if (!Build->SalvagePiece(Body.GetPlayerKey(), Zone, Id, Body.GetActorLocation(), Why, Items))
		{
			Body.ClientNotice(Why);
			return;
		}
		GiveOrDrop(Body, Items);
		Body.ClientNotice(FString::Printf(TEXT("Salvaged %s"), *Describe(Items)));
		return;
	}
	TArray<FSVItemCost> Cost;
	if (!Build->RepairCost(Body.GetPlayerKey(), Zone, Id, Body.GetActorLocation(), Why, Cost))
	{
		Body.ClientNotice(Why);
		return;
	}
	if (!Body.ServerTakeItems(Cost))
	{
		Body.ClientNotice(FString::Printf(TEXT("Repair needs %s"), *Describe(Cost)));
		return;
	}
	Build->Repair(Zone, Id);
	Body.ClientNotice(FString::Printf(TEXT("Repaired for %s"), *Describe(Cost)));
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVBuildRepair: %s repaired #%d in %s for %s"), *Body.GetPlayerKey(), Id, *Zone.ToString(), *Describe(Cost));
}

bool ASVGameMode::HandleMoveCore(ASVCharacter& Body, const FVector& Aim, double Yaw, FString& OutWhy)
{
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	const TPair<FZoneCoord, int32>* Move = CoreMoves.Find(Body.GetPlayerKey());
	if (!Build || !Build->IsRunning() || !Move)
	{
		OutWhy = TEXT("Aim at your Core and press H first");
		return false;
	}
	if (!Build->MoveCore(Body.GetPlayerKey(), Move->Key, Move->Value, Aim, Yaw, Body.GetActorLocation(), OutWhy))
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVCoreMoveRefused: %s: %s (the Core stays where it was)"), *Body.GetPlayerKey(), *OutWhy);
		return false;
	}
	CoreMoves.Remove(Body.GetPlayerKey());
	return true;
}

bool ASVGameMode::HandleCheckPlacement(ASVCharacter& Body, FName Piece, const FVector& Aim, double Yaw, bool bMoveCore, FString& OutWhy) const
{
	const USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	const FSVGameData& Data = FSVGameData::Get();
	if (!Build || !Build->IsRunning())
	{
		return false;
	}
	FTransform T;
	if (bMoveCore)
	{
		const TPair<FZoneCoord, int32>* Move = CoreMoves.Find(Body.GetPlayerKey());
		return Move && Build->CanMoveCore(Body.GetPlayerKey(), Move->Key, Move->Value, Aim, Yaw, Body.GetActorLocation(), OutWhy, T);
	}
	const FSVPieceDef* Def = Data.Building.FindPiece(Piece);
	if (!Def)
	{
		return false;
	}
	const TArray<FSVItemCost> Cost = CostOf(Data, *Def, Body);
	for (const FSVItemCost& C : Cost)
	{
		if (Body.GetServerInventory().Count(C.Item) < C.Count)
		{
			OutWhy = FString::Printf(TEXT("Needs %s"), *Describe(Cost));
			return false;
		}
	}
	return Build->CanPlace(Body.GetPlayerKey(), Piece, Aim, Yaw, Body.GetActorLocation(), OutWhy, T);
}

int32 ASVGameMode::ExplodeOnBodies(const FVector& Center, const FVector& Normal, const FSVExplosiveDef& Def, const FString& OwnerKey)
{
	const double RadiusCm = Def.RadiusM * Cm;
	// The blast starts a little off the surface the charge sits on, so that surface does not shield everything behind the charge.
	const FVector From = Center + Normal.GetSafeNormal() * 20.0;
	FCollisionObjectQueryParams Pawns;
	Pawns.AddObjectTypesToQuery(ECC_Pawn);
	TArray<FOverlapResult> Overlaps;
	GetWorld()->OverlapMultiByObjectType(Overlaps, Center, FQuat::Identity, Pawns, FCollisionShape::MakeSphere(float(RadiusCm)), FCollisionQueryParams(SCENE_QUERY_STAT(SVBlastBodies), false));
	TSet<AActor*> Done;
	ASVCharacter* Setter = FindBody(OwnerKey);
	int32 Hits = 0;
	for (const FOverlapResult& O : Overlaps)
	{
		AActor* Actor = O.GetActor();
		ISVHittable* Target = Cast<ISVHittable>(Actor);
		if (!Actor || !Target || Done.Contains(Actor) || !Target->SVIsAlive() || Cast<APawn>(Actor) == nullptr)
		{
			continue;
		}
		Done.Add(Actor);
		// Cover: walls, buildings and the ground between the blast and the body stop it (any of feet, middle or head in sight is enough).
		const FVector Mid = Actor->GetActorLocation();
		const double Half = Actor->GetSimpleCollisionHalfHeight();
		bool bInSight = false;
		for (const double Up : { -0.7, 0.0, 0.8 })
		{
			FHitResult Block;
			FCollisionObjectQueryParams Solid;
			Solid.AddObjectTypesToQuery(ECC_WorldStatic);
			if (!GetWorld()->LineTraceSingleByObjectType(Block, From, Mid + FVector(0.0, 0.0, Half * Up), Solid, FCollisionQueryParams(SCENE_QUERY_STAT(SVBlastCover), false)))
			{
				bInSight = true;
				break;
			}
		}
		const double Distance = FMath::Max(0.0, FVector::Dist(Center, Mid) - Actor->GetSimpleCollisionRadius());
		const double Damage = SolarVoid::BuildRules::ExplosionDamageAt(Def.Damage, RadiusCm, Distance);
		const ASVLifeCharacter* LifeBody = Cast<ASVLifeCharacter>(Actor);
		const FString Name = Cast<ASVCharacter>(Actor) ? Cast<ASVCharacter>(Actor)->GetPlayerKey()
			: LifeBody ? FString::Printf(TEXT("life %llu"), LifeBody->GetRecordId()) : Actor->GetName();
		if (!bInSight || Damage <= 0.0)
		{
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVBlastBody: %s at %.1f m: %s"), *Name, Distance / Cm, bInSight ? TEXT("out of range") : TEXT("behind cover, no damage"));
			continue;
		}
		// Players: the PvP rules decide (area damage: always outside Anchors, inside only within a fight). The owner is hurt too.
		if (ASVCharacter* Victim = Cast<ASVCharacter>(Actor))
		{
			const FString VictimKey = Victim->GetPlayerKey();
			if (!Victim->IsLoaded())
			{
				continue;
			}
			if (VictimKey != OwnerKey)
			{
				const bool bInAnchor = IsInAnchor(Center) || IsInAnchor(Victim->GetActorLocation());
				const ESVPvpOutcome Outcome = Pvp.ResolveHit(FSVGameData::Get(), OwnerKey, VictimKey, bInAnchor, false);
				UE_LOG(LogSolarVoidNet, Log, TEXT("SVPvpHit: %s -> %s %s anchor=%d direct=0 (explosion)"), *OwnerKey, *VictimKey, SolarVoid::Pvp::OutcomeName(Outcome), bInAnchor ? 1 : 0);
				if (Outcome != ESVPvpOutcome::Damage)
				{
					UE_LOG(LogSolarVoidNet, Log, TEXT("SVBlastBody: %s at %.1f m: no damage (PvP rules)"), *VictimKey, Distance / Cm);
					continue;
				}
			}
		}
		FSVHit Hit;
		Hit.Damage = Damage;
		Hit.Method = ESVHitMethod::ExplosiveTrap;
		Hit.Location = Mid;
		Hit.Instigator = Setter ? Setter->GetController() : nullptr;
		Hit.InstigatorKey = OwnerKey;
		Hit.Cause = Setter ? FString::Printf(TEXT("Killed by an explosion set by %s"), *Setter->GetCharacterName()) : FString(TEXT("Killed by an explosion"));
		Hit.StructureSource = TEXT("explosive");
		Target->SVApplyHit(Hit);
		++Hits;
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVBlastBody: %s at %.1f m took %.0f%s"), *Name, Distance / Cm, Damage, Target->SVIsAlive() ? TEXT("") : TEXT(" (killed)"));
	}
	return Hits;
}

bool ASVGameMode::HandlePlaceExplosive(ASVCharacter& Body, const FSVItemDef& Item, const FVector& Eye, const FVector& Dir)
{
	const FSVGameData& Data = FSVGameData::Get();
	const FSVExplosiveDef* Def = Data.Weapons.FindExplosive(Item.Explosive);
	if (!Def || Body.IsDead())
	{
		return false;
	}
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVPlaceCharge), false, &Body);
	if (!GetWorld()->LineTraceSingleByChannel(Hit, Eye, Eye + Dir.GetSafeNormal() * Def->PlaceReachM * Cm, ECC_Visibility, Params))
	{
		Body.ClientNotice(TEXT("Place the charge against something"));
		return false;
	}
	TArray<FSVItemCost> One;
	One.Add({ Item.Id, 1 });
	if (!Body.ServerTakeItems(One))
	{
		return false;
	}
	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ASVCharge* Charge = GetWorld()->SpawnActor<ASVCharge>(ASVCharge::StaticClass(), FTransform(Hit.ImpactNormal.Rotation(), Hit.ImpactPoint), SpawnParams);
	if (!Charge)
	{
		return false;
	}
	TWeakObjectPtr<ASVGameMode> WeakThis(this);
	Charge->OnExploded = [WeakThis](ASVCharge& C)
	{
		ASVGameMode* Self = WeakThis.Get();
		const FSVExplosiveDef* E = FSVGameData::Get().Weapons.FindExplosive(C.GetExplosive());
		if (!Self || !E)
		{
			return;
		}
		if (USVBuildSubsystem* Build = Self->GetWorld()->GetSubsystem<USVBuildSubsystem>(); Build && Build->IsRunning())
		{
			Build->Explode(C.GetActorLocation(), E->RadiusM * Cm, E->Damage, C.GetOwnerKey());
		}
		Self->ExplodeOnBodies(C.GetActorLocation(), C.GetActorForwardVector(), *E, C.GetOwnerKey());
		if (USVNoiseSubsystem* Noise = Self->GetWorld()->GetSubsystem<USVNoiseSubsystem>())
		{
			Noise->ReportNoise(C.GetActorLocation(), float(E->NoiseM * Cm), &C, TEXT("explosion"));
		}
	};
	Charge->ServerArm(Def->Id, Body.GetPlayerKey());
	Body.ClientNotice(FString::Printf(TEXT("Charge set: %.0f s"), Def->FuseS));
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVCharge: %s set a %s at %s"), *Body.GetPlayerKey(), *Def->Id.ToString(), *Hit.ImpactPoint.ToCompactString());
	return true;
}

bool ASVGameMode::CanOpenChest(ASVCharacter& Body, AActor& Actor) const
{
	const ASVLootContainer* Chest = Cast<ASVLootContainer>(&Actor);
	const USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	if (!Chest || !Build || Chest->ChestPieceId == INDEX_NONE)
	{
		return false;
	}
	const FSVPlacedPiece* Piece = Build->FindPiece(Chest->ChestZone, Chest->ChestPieceId);
	if (!Piece)
	{
		return false;
	}
	// Owner ruling (damage) carried to chests: in an Anchor only the plot owner opens a chest on an owned plot; elsewhere anyone.
	if (!Build->IsAnchor(Chest->ChestZone) || Piece->Plot == INDEX_NONE)
	{
		return true;
	}
	const FSVPlotState* Plot = Build->FindPlot(Chest->ChestZone, Piece->Plot);
	return !Plot || !Plot->IsOwned() || Plot->Owner == Body.GetPlayerKey();
}

void ASVGameMode::HandlePieceAdded(const FZoneCoord& Zone, const FSVPlacedPiece& Piece, const FSVPieceDef& Def, ESVPieceGone)
{
	if (Def.Kind != ESVPieceKind::Bank && Def.Kind != ESVPieceKind::Chest)
	{
		return;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* Spawned = nullptr;
	if (Def.Kind == ESVPieceKind::Bank)
	{
		// Owner ruling: Banks exist only where players build them. Banked items are each player's own and never stored here.
		Spawned = GetWorld()->SpawnActor<ASVBank>(ASVBank::StaticClass(), Piece.Transform, Params);
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVBank: built #%d in zone %s at %s by %s"), Piece.Id, *Zone.ToString(), *Piece.Transform.GetLocation().ToCompactString(), *Piece.Builder);
	}
	else if (ASVLootContainer* Chest = GetWorld()->SpawnActor<ASVLootContainer>(ASVLootContainer::StaticClass(), Piece.Transform, Params))
	{
		TArray<FSVItemStack> Contents;
		const USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
		const FSVZoneRuntimeState* State = Zones ? Zones->GetZoneState(Zone) : nullptr;
		if (USVLootSubsystem* Loot = GetWorld()->GetSubsystem<USVLootSubsystem>(); Loot && State)
		{
			Loot->TakeSavedChest(Zone, State->Generation, Piece.Id, Contents);
		}
		Chest->ChestZone = Zone;
		Chest->ChestPieceId = Piece.Id;
		Chest->ServerSetup(ASVLootContainer::ChestKind, Contents, false);
		Spawned = Chest;
	}
	if (Spawned)
	{
		PieceActors.Add(TPair<FZoneCoord, int32>(Zone, Piece.Id), Spawned);
	}
}

void ASVGameMode::HandlePieceRemoved(const FZoneCoord& Zone, const FSVPlacedPiece& Piece, const FSVPieceDef& Def, ESVPieceGone Why)
{
	TWeakObjectPtr<AActor> Actor;
	PieceActors.RemoveAndCopyValue(TPair<FZoneCoord, int32>(Zone, Piece.Id), Actor);
	if (!Actor.IsValid())
	{
		return;
	}
	if (ASVLootContainer* Chest = Cast<ASVLootContainer>(Actor.Get()))
	{
		// GAME_SPEC M5: a broken (or taken down) chest leaves its contents on the ground. A collapsing zone takes everything.
		if (Why != ESVPieceGone::ZoneCollapsed && !Chest->GetContents().IsEmpty())
		{
			if (USVLootSubsystem* Loot = GetWorld()->GetSubsystem<USVLootSubsystem>())
			{
				Loot->DropLooseItems(Chest->GetActorLocation(), Chest->GetContents().Stacks);
			}
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVChestDropped: chest #%d in %s (%s) left %d stack(s) on the ground"), Piece.Id, *Zone.ToString(),
				Why == ESVPieceGone::Salvaged ? TEXT("salvaged") : Why == ESVPieceGone::Expired ? TEXT("plot expired") : TEXT("destroyed"), Chest->GetContents().Stacks.Num());
		}
	}
	else
	{
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVBank: #%d in zone %s is gone; banked items stay with their owners"), Piece.Id, *Zone.ToString());
	}
	Actor->Destroy();
}

void ASVGameMode::HandlePlotTimer(const FZoneCoord& Zone, int32 Plot, const FString& PlotOwner, double SecondsLeft)
{
	Notify(PlotOwner, FString::Printf(TEXT("Your plot is empty. Build on it within %s or it is lost."), *Duration(SecondsLeft)), true, true);
}

void ASVGameMode::HandlePlotLost(const FZoneCoord& Zone, int32 Plot, const FString& PlotOwner, double How)
{
	Notify(PlotOwner, How < 0.0 ? TEXT("Your base fell apart and the plot is lost.") : TEXT("Your plot stood empty too long and is lost."), true, true);
}

void ASVGameMode::HandleCoreLost(const FZoneCoord& Zone, int32 Plot, const FString& PlotOwner, double SecondsLeft)
{
	Notify(PlotOwner, FString::Printf(TEXT("Your Core was destroyed! Your base falls apart within %s unless you build a new Core."), *Duration(SecondsLeft)), true, true);
}

void ASVGameMode::HandleCoreRestored(const FZoneCoord& Zone, int32 Plot, const FString& PlotOwner, double)
{
	Notify(PlotOwner, TEXT("New Core built: your base has stopped falling apart."), true);
}

void ASVGameMode::WarnPlots(const FString& Key)
{
	const USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	if (!Build || !Build->IsRunning())
	{
		return;
	}
	const double Expiry = SolarVoid::BuildRules::PlotExpirySeconds(FSVGameData::Get());
	for (const TTuple<FZoneCoord, int32, double>& P : Build->PlotsOf(Key))
	{
		const FSVPlotState* State = Build->FindPlot(P.Get<0>(), P.Get<1>());
		if (State && State->IsFallingApart())
		{
			const double Left = SolarVoid::BuildRules::FallApartSecondsLeft(FSVGameData::Get(), *State, FDateTime::UtcNow().GetTicks());
			Notify(Key, FString::Printf(TEXT("Your Core is gone! Your base falls apart within %s unless you build a new Core."), *Duration(Left)), true, true);
			continue;
		}
		// Owner warning on login (GAME_SPEC 9.3) for a plot whose timer runs.
		if (P.Get<2>() < Expiry * 2.0)
		{
			Notify(Key, FString::Printf(TEXT("Your plot is empty. Build on it within %s or it is lost."), *Duration(P.Get<2>())), true, true);
		}
	}
}

FString ASVGameMode::AdminPlace(const FString& Target, FName Piece, double ForwardM, bool bOnce)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	const FSVPieceDef* Def = FSVGameData::Get().Building.FindPiece(Piece);
	if (!Body)
	{
		return Error;
	}
	if (!Build || !Build->IsRunning() || !Def)
	{
		return FString::Printf(TEXT("Cannot place %s here"), *Piece.ToString());
	}
	const FVector Feet = Body->GetActorLocation() - FVector(0.0, 0.0, Body->GetSimpleCollisionHalfHeight());
	if (bOnce)
	{
		const FZoneCoord Zone = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>()->ZoneAt(Feet);
		for (const FSVPlacedPiece& P : Build->PiecesIn(Zone))
		{
			if (P.Piece == Piece && FVector::Dist2D(P.Transform.GetLocation(), Feet) < 50.0 * Cm)
			{
				return FString::Printf(TEXT("A %s already stands %.0f m away (#%d)"), *Def->Name, FVector::Dist2D(P.Transform.GetLocation(), Feet) / Cm, P.Id);
			}
		}
	}
	const FVector Forward = FRotator(0.0, Body->GetActorRotation().Yaw, 0.0).Vector();
	// Try a few distances further out if something is in the way.
	FString Why;
	for (int32 Try = 0; Try < 6; ++Try)
	{
		FVector Aim = Feet + Forward * (ForwardM + Try * 1.5) * Cm;
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SVAdminPlace), false, Body);
		if (GetWorld()->LineTraceSingleByChannel(Hit, Aim + FVector(0.0, 0.0, 300.0), Aim - FVector(0.0, 0.0, 600.0), ECC_Visibility, Params))
		{
			Aim = Hit.ImpactPoint;
		}
		int32 Id = INDEX_NONE;
		FZoneCoord Zone;
		if (Build->PlacePiece(Body->GetPlayerKey(), Body->GetCharacterName(), Piece, Aim, Body->GetActorRotation().Yaw, Body->GetActorLocation(), Why, Id, Zone, true))
		{
			return FString::Printf(TEXT("Placed %s #%d in %s at %s"), *Def->Name, Id, *Zone.ToString(), *Aim.ToCompactString());
		}
	}
	return FString::Printf(TEXT("Could not place %s: %s"), *Def->Name, *Why);
}

FString ASVGameMode::AdminBuildInfo() const
{
	const USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	if (!Build || !Build->IsRunning())
	{
		return TEXT("Building is not running");
	}
	const USVBuildSubsystem::FStats& S = Build->GetStats();
	FString Out = FString::Printf(TEXT("placed=%d refused=%d cells_broken=%d pieces_broken=%d waves=%d salvaged=%d repaired=%d decayed=%d claims=%d plots_lost=%d echo_hits=%d denied_hits=%d peak_queue=%d cores_lost=%d cores_restored=%d cores_moved=%d fell_apart=%d anchor_blasts_blocked=%d"),
		S.Placed, S.Refused, S.CellsBroken, S.PiecesBroken, S.Waves, S.Salvaged, S.Repaired, S.Decayed, S.Claims, S.PlotsLost, S.EchoHits, S.DeniedHits, Build->GetPeakQueue(),
		S.CoresLost, S.CoresRestored, S.CoresMoved, S.FellApart, S.AnchorBlastsBlocked);
	for (const FString& Line : Build->DebugLines())
	{
		Out += TEXT("\n") + Line;
	}
	return Out;
}

FString ASVGameMode::AdminBuildBox(const FString& Target, FName Material, int32 Storeys, int32 Width, double ForwardM, const FString& Options)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Body)
	{
		return Error;
	}
	if (!Build || !Build->IsRunning() || !Zones)
	{
		return TEXT("Building is not running");
	}
	const FSVBuildingData& B = FSVGameData::Get().Building;
	auto PieceOf = [&B, Material](const TCHAR* Kind, const TCHAR* Fallback) -> FName
	{
		const FName Wanted(*FString::Printf(TEXT("%s_%s"), *Material.ToString(), Kind));
		return B.FindPiece(Wanted) ? Wanted : FName(Fallback);
	};
	const FName Foundation = PieceOf(TEXT("foundation"), TEXT("wood_foundation"));
	const FName Wall = PieceOf(TEXT("wall"), TEXT("wood_wall"));
	const FName Floor = PieceOf(TEXT("floor"), TEXT("wood_floor"));
	const FName Roof = PieceOf(TEXT("roof"), *Floor.ToString());
	const bool bRoof = Options.Contains(TEXT("roof"));
	const bool bChests = Options.Contains(TEXT("chests"));
	const bool bOpenEast = Options.Contains(TEXT("open_east"));
	Storeys = FMath::Clamp(Storeys, 1, 8);
	Width = FMath::Clamp(Width, 1, 3);

	// Axis-aligned, on whole metres, ForwardM ahead along the axis the player faces most.
	const FVector Feet = Body->GetActorLocation() - FVector(0.0, 0.0, Body->GetSimpleCollisionHalfHeight());
	FVector Facing = Body->GetActorForwardVector();
	Facing = FMath::Abs(Facing.X) >= FMath::Abs(Facing.Y) ? FVector(FMath::Sign(Facing.X), 0.0, 0.0) : FVector(0.0, FMath::Sign(Facing.Y), 0.0);
	const FZoneCoord Zone = Zones->ZoneAt(Feet);
	const ASVZoneActor* ZoneActor = Zones->FindZoneActor(Zone);
	TSharedPtr<const FSVZoneLayout> Layout = ZoneActor ? ZoneActor->GetLayout() : nullptr;
	if (!Layout.IsValid())
	{
		return TEXT("No zone here");
	}
	const FVector O = ZoneActor->GetActorLocation();
	auto GroundAt = [&](double X, double Y) { return O.Z + Layout->HeightAt((X - O.X) / Cm, (Y - O.Y) / Cm) * Cm; };
	const double Half = 2.0 * Width * Cm;
	const double Margin = bChests ? 2.0 * Cm : 0.5 * Cm;
	auto TopGround = [&](const FVector& C)
	{
		double Z = TNumericLimits<double>::Lowest();
		for (int32 I = 0; I <= 4; ++I)
		{
			for (int32 J = 0; J <= 4; ++J)
			{
				Z = FMath::Max(Z, GroundAt(C.X - Half - Margin + I * (Half + Margin) * 0.5, C.Y - Half - Margin + J * (Half + Margin) * 0.5));
			}
		}
		return Z;
	};
	// The first clear spot: ForwardM ahead, then further out and around. Clear = inside this zone, flat enough, and nothing
	// static or alive in the box the building will fill (trees, props, generated buildings, players, life).
	FCollisionObjectQueryParams Blockers;
	Blockers.AddObjectTypesToQuery(ECC_WorldStatic);
	Blockers.AddObjectTypesToQuery(ECC_WorldDynamic);
	Blockers.AddObjectTypesToQuery(ECC_Pawn);
	FVector Centre = FVector::ZeroVector;
	double Z0 = 0.0;
	bool bFound = false;
	for (int32 Ring = 0; Ring < 6 && !bFound; ++Ring)
	{
		for (int32 Turn = 0; Turn < 8 && !bFound; ++Turn)
		{
			const FVector Dir = Facing.RotateAngleAxis(45.0 * Turn, FVector::UpVector);
			FVector C = Feet + Dir * (ForwardM + Ring * 6.0) * Cm;
			C.X = FMath::RoundToDouble(C.X / Cm) * Cm;
			C.Y = FMath::RoundToDouble(C.Y / Cm) * Cm;
			if (Zones->ZoneAt(C) != Zone || Zones->ZoneAt(C + FVector(Half + Margin + 300.0, Half + Margin + 300.0, 0.0)) != Zone
				|| Zones->ZoneAt(C - FVector(Half + Margin + 300.0, Half + Margin + 300.0, 0.0)) != Zone)
			{
				continue;
			}
			const double Top = TopGround(C);
			const double Low = GroundAt(C.X, C.Y);
			const double Height = Storeys * 3.3 * Cm + 1.0 * Cm;
			const FVector BoxHalf(Half + Margin, Half + Margin, Height * 0.5);
			FCollisionQueryParams Q(SCENE_QUERY_STAT(SVAdminBuildBox), false);
			if (Top - Low < 1.0 * Cm && !GetWorld()->OverlapAnyTestByObjectType(FVector(C.X, C.Y, Top + 0.6 * Cm + BoxHalf.Z), FQuat::Identity, Blockers,
				FCollisionShape::MakeBox(BoxHalf), Q))
			{
				Centre = C;
				Z0 = Top;
				bFound = true;
			}
		}
	}
	if (!bFound)
	{
		return FString::Printf(TEXT("No clear spot for a %dx%d box near %s"), Width, Width, *Feet.ToCompactString());
	}

	int32 Placed = 0;
	int32 Tried = 0;
	FString FirstFailure;
	auto Place = [&](FName Piece, const FVector& At, double Yaw)
	{
		++Tried;
		FString Why;
		int32 Id = INDEX_NONE;
		FZoneCoord Where;
		if (Build->PlacePiece(Body->GetPlayerKey(), Body->GetCharacterName(), Piece, At, Yaw, Body->GetActorLocation(), Why, Id, Where, true))
		{
			++Placed;
		}
		else if (FirstFailure.IsEmpty())
		{
			FirstFailure = FString::Printf(TEXT("%s at %s: %s"), *Piece.ToString(), *At.ToCompactString(), *Why);
		}
	};
	auto Tile = [&](int32 I) { return -Half + 2.0 * Cm + I * 4.0 * Cm; };
	for (int32 I = 0; I < Width; ++I)
	{
		for (int32 J = 0; J < Width; ++J)
		{
			Place(Foundation, FVector(Centre.X + Tile(I), Centre.Y + Tile(J), Z0), 0.0);
		}
	}
	for (int32 S = 0; S < Storeys; ++S)
	{
		const double WallZ = Z0 + 0.5 * Cm + S * 3.3 * Cm;
		for (int32 I = 0; I < Width; ++I)
		{
			Place(Wall, FVector(Centre.X + Tile(I), Centre.Y - Half, WallZ), 0.0);
			Place(Wall, FVector(Centre.X + Tile(I), Centre.Y + Half, WallZ), 0.0);
			Place(Wall, FVector(Centre.X - Half, Centre.Y + Tile(I), WallZ), 90.0);
			if (!(bOpenEast && S == 0))
			{
				Place(Wall, FVector(Centre.X + Half, Centre.Y + Tile(I), WallZ), 90.0);
			}
		}
		if (S < Storeys - 1 || bRoof)
		{
			for (int32 I = 0; I < Width; ++I)
			{
				for (int32 J = 0; J < Width; ++J)
				{
					Place(S == Storeys - 1 ? Roof : Floor, FVector(Centre.X + Tile(I), Centre.Y + Tile(J), WallZ + 3.0 * Cm), 0.0);
				}
			}
		}
	}
	int32 Chests = 0;
	if (bChests)
	{
		// Three chests side by side against the outside of every wall but the east one, on the ground.
		const double Off = Half + 0.52 * Cm;
		for (int32 I = 0; I < Width; ++I)
		{
			for (const double Along : { -1.3, 0.0, 1.3 })
			{
				const double T = Tile(I) + Along * Cm;
				const FVector West(Centre.X - Off, Centre.Y + T, 0.0);
				const FVector North(Centre.X + T, Centre.Y + Off, 0.0);
				const FVector South(Centre.X + T, Centre.Y - Off, 0.0);
				const int32 Before = Placed;
				Place(TEXT("chest"), FVector(West.X, West.Y, GroundAt(West.X, West.Y)), 90.0);
				Place(TEXT("chest"), FVector(North.X, North.Y, GroundAt(North.X, North.Y)), 0.0);
				Place(TEXT("chest"), FVector(South.X, South.Y, GroundAt(South.X, South.Y)), 0.0);
				Chests += Placed - Before;
			}
		}
	}
	FString Piles;
	USVLootSubsystem* Loot = GetWorld()->GetSubsystem<USVLootSubsystem>();
	if (Options.Contains(TEXT("piles")) && Loot)
	{
		// One pile of wood on the floor in the middle (under the roof) and one 6 m outside the south wall (open sky).
		TArray<FSVItemStack> Items;
		FSVItemStack S;
		S.Item = TEXT("wood");
		S.Count = 10;
		Items.Add(S);
		const FVector Inside(Centre.X, Centre.Y, Z0);
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(SVAdminPiles), false);
		const FVector OnFloor = GetWorld()->LineTraceSingleByChannel(Hit, Inside + FVector(0.0, 0.0, 200.0), Inside - FVector(0.0, 0.0, 300.0), ECC_Visibility, Q) ? Hit.ImpactPoint : Inside;
		const FVector Out(Centre.X, Centre.Y - Half - 6.0 * Cm, GroundAt(Centre.X, Centre.Y - Half - 6.0 * Cm));
		Loot->DropLooseItems(OnFloor, Items);
		Loot->DropLooseItems(Out, Items);
		Piles = FString::Printf(TEXT("; piles under the roof at %s and in the open at %s"), *OnFloor.ToCompactString(), *Out.ToCompactString());
		UE_LOG(LogSolarVoidNet, Log, TEXT("SVSunPiles: roofed %s open %s"), *OnFloor.ToCompactString(), *Out.ToCompactString());
	}
	return Piles + FString::Printf(TEXT("Box %s %dx%d, %d storey(s) at %s in %s: placed %d of %d piece(s) (%d chest(s))%s%s"), *Material.ToString(), Width, Width, Storeys,
		*FVector(Centre.X, Centre.Y, Z0).ToCompactString(), *Zone.ToString(), Placed, Tried, Chests, FirstFailure.IsEmpty() ? TEXT("") : TEXT("; first failure: "), *FirstFailure);
}

FString ASVGameMode::AdminFillChests(const FString& Target, FName Item, int32 Count, double RadiusM)
{
	FString Error;
	const ASVCharacter* Body = ResolveTarget(Target, Error);
	if (!Body)
	{
		return Error;
	}
	const FSVGameData& Data = FSVGameData::Get();
	if (!Data.Items.Find(Item))
	{
		return FString::Printf(TEXT("Unknown item %s"), *Item.ToString());
	}
	int32 Filled = 0;
	for (TActorIterator<ASVLootContainer> It(GetWorld()); It; ++It)
	{
		if (IsValid(*It) && It->GetObjectKind() == ASVLootContainer::ChestKind && FVector::Dist(It->GetActorLocation(), Body->GetActorLocation()) <= RadiusM * Cm)
		{
			It->GetContents().Add(Data, Item, Count + Filled, -1, -1.0);
			It->ServerContentsChanged();
			UE_LOG(LogSolarVoidNet, Log, TEXT("SVChestFilled: chest #%d in %s holds %d %s"), It->ChestPieceId, *It->ChestZone.ToString(), Count + Filled, *Item.ToString());
			++Filled;
		}
	}
	return FString::Printf(TEXT("Filled %d chest(s) with %s (%d, %d, ...)"), Filled, *Item.ToString(), Count, Count + 1);
}

FString ASVGameMode::AdminDropAt(const FString& Target, double ForwardM, FName Item, int32 Count)
{
	FString Error;
	const ASVCharacter* Body = ResolveTarget(Target, Error);
	USVLootSubsystem* Loot = GetWorld()->GetSubsystem<USVLootSubsystem>();
	if (!Body || !Loot)
	{
		return Body ? FString(TEXT("No loot system")) : Error;
	}
	if (!FSVGameData::Get().Items.Find(Item) || Count <= 0)
	{
		return FString::Printf(TEXT("Unknown item %s"), *Item.ToString());
	}
	FVector Facing = Body->GetActorForwardVector();
	Facing = FMath::Abs(Facing.X) >= FMath::Abs(Facing.Y) ? FVector(FMath::Sign(Facing.X), 0.0, 0.0) : FVector(0.0, FMath::Sign(Facing.Y), 0.0);
	const FVector Feet = Body->GetActorLocation() - FVector(0.0, 0.0, Body->GetSimpleCollisionHalfHeight());
	const FVector At = Feet + Facing * ForwardM * Cm;
	// Down from a metre and a half up, so a pile under a roof lands on the floor and not on the roof.
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SVAdminDrop), false, Body);
	const FVector Ground = GetWorld()->LineTraceSingleByChannel(Hit, At + FVector(0.0, 0.0, 150.0), At - FVector(0.0, 0.0, 800.0), ECC_Visibility, Params) ? Hit.ImpactPoint : At;
	TArray<FSVItemStack> Items;
	FSVItemStack S;
	S.Item = Item;
	S.Count = Count;
	Items.Add(S);
	const ASVLootContainer* Pile = Loot->DropLooseItems(Ground, Items);
	return Pile ? FString::Printf(TEXT("Dropped %d %s at %s"), Count, *Item.ToString(), *Ground.ToCompactString()) : FString(TEXT("Nothing dropped"));
}

FString ASVGameMode::AdminBlastBuilding(const FString& Target, int32 Passes)
{
	FString Error;
	const ASVCharacter* Body = ResolveTarget(Target, Error);
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Body || !Build || !Zones)
	{
		return Body ? FString(TEXT("Building is not running")) : Error;
	}
	const FSVExplosiveDef* Charge = FSVGameData::Get().Weapons.FindExplosive(TEXT("charge"));
	const FZoneCoord Zone = Zones->ZoneAt(Body->GetActorLocation());
	const ASVZoneActor* ZoneActor = Zones->FindZoneActor(Zone);
	TSharedPtr<const FSVZoneLayout> Layout = ZoneActor ? ZoneActor->GetLayout() : nullptr;
	if (!Charge || !Layout.IsValid())
	{
		return TEXT("No zone or no charge definition");
	}
	// The tallest generated building inside the zone (nearest of those); every ground-floor cell gets a charge, Passes times.
	const FVector O = ZoneActor->GetActorLocation();
	int32 Best = INDEX_NONE;
	double BestD = TNumericLimits<double>::Max();
	for (int32 B = 0; B < Layout->Buildings.Num(); ++B)
	{
		const FSVBuilding& Bd = Layout->Buildings[B];
		if (Bd.bCut || Bd.Cells.IsEmpty())
		{
			continue;
		}
		const double D = FVector::Dist2D(O + Bd.Cells[0].Center * Cm, Body->GetActorLocation()) - Bd.Floors * 1.0e7;
		if (D < BestD)
		{
			BestD = D;
			Best = B;
		}
	}
	if (Best == INDEX_NONE)
	{
		return TEXT("No generated building in this zone");
	}
	const FSVBuilding& Bd = Layout->Buildings[Best];
	int32 Hit = 0;
	int32 Blasts = 0;
	for (int32 P = 0; P < FMath::Max(1, Passes); ++P)
	{
		for (const FSVBuildingCell& Cell : Bd.Cells)
		{
			if (Cell.Cell.Z == 0)
			{
				Hit += Build->Explode(O + Cell.Center * Cm, Charge->RadiusM * Cm, Charge->Damage, Body->GetPlayerKey());
				++Blasts;
			}
		}
	}
	return FString::Printf(TEXT("Blasted building %d (%s, %d floor(s), %d cell(s)) in %s with %d charge(s): %d hit(s)"), Best, *Bd.Material.ToString(), Bd.Floors,
		Bd.Cells.Num(), *Zone.ToString(), Blasts, Hit);
}

FString ASVGameMode::AdminGoToPlot(const FString& Target, double OffsetXM)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Body || !Build || !Zones)
	{
		return Body ? FString(TEXT("Building is not running")) : Error;
	}
	const FSVGameData& Data = FSVGameData::Get();
	const double SizeM = Data.Server.ZoneSizeMeters;
	const FZoneCoord Zone = Zones->ZoneAt(Body->GetActorLocation());
	const ASVZoneActor* ZoneActor = Zones->FindZoneActor(Zone);
	if (!Build->IsAnchor(Zone) || !ZoneActor)
	{
		return FString::Printf(TEXT("%s is not in an Anchor"), *Body->GetCharacterName());
	}
	// Plots by distance from the middle of the zone's east edge (the same order every time, so two players find the same one);
	// the first with 6 x 6 m clear of trees, props and buildings around its centre (plus the offset) wins.
	const int32 N = SolarVoid::BuildRules::PlotsPerSide(Data.Building, SizeM);
	TArray<int32> Order;
	for (int32 I = 0; I < N * N; ++I)
	{
		Order.Add(I);
	}
	const FVector2D EastMid(SizeM, SizeM * 0.5);
	Order.Sort([&](int32 L, int32 R)
	{
		return FVector2D::DistSquared(SolarVoid::BuildRules::PlotBoundsM(Data.Building, SizeM, L).GetCenter(), EastMid)
			< FVector2D::DistSquared(SolarVoid::BuildRules::PlotBoundsM(Data.Building, SizeM, R).GetCenter(), EastMid);
	});
	FCollisionObjectQueryParams Blockers;
	Blockers.AddObjectTypesToQuery(ECC_WorldStatic);
	Blockers.AddObjectTypesToQuery(ECC_WorldDynamic);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(SVAdminGoToPlot), false, Body);
	// M6.7: the clear-spot checks need the zone's shapes, which exist only near players.
	Zones->BuildZoneNow(Zone);
	for (const int32 Plot : Order)
	{
		const FVector2D Centre = SolarVoid::BuildRules::PlotBoundsM(Data.Building, SizeM, Plot).GetCenter();
		FVector Ground;
		if (!Zones->FindGroundNear(Zone, Centre, Ground))
		{
			continue;
		}
		bool bClear = true;
		for (int32 I = 0; I < 3 && bClear; ++I)
		{
			const FVector At = Ground + FVector((I - 1) * 4.0 * Cm, 0.0, 150.0);
			bClear = !GetWorld()->OverlapAnyTestByObjectType(At, FQuat::Identity, Blockers, FCollisionShape::MakeBox(FVector(300.0, 300.0, 120.0)), Q);
		}
		if (!bClear)
		{
			continue;
		}
		FVector Spot;
		if (!Zones->FindGroundNear(Zone, Centre + FVector2D(OffsetXM, 0.0), Spot))
		{
			continue;
		}
		Body->TeleportTo(Spot + FVector(0.0, 0.0, Data.Player.CapsuleHalfHeightCm + 20.0), FRotator::ZeroRotator);
		if (AController* C = Body->GetController())
		{
			C->ClientSetRotation(FRotator::ZeroRotator);
		}
		return FString::Printf(TEXT("Moved %s to plot %d in %s at %s"), *Body->GetCharacterName(), Plot, *Zone.ToString(), *Body->GetActorLocation().ToCompactString());
	}
	return TEXT("No clear plot");
}

FString ASVGameMode::AdminBuildRing(const FString& Target, bool bCore)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Body || !Build || !Zones)
	{
		return Body ? FString(TEXT("Building is not running")) : Error;
	}
	const FZoneCoord Zone = Zones->ZoneAt(Body->GetActorLocation());
	const ASVZoneActor* ZoneActor = Zones->FindZoneActor(Zone);
	TSharedPtr<const FSVZoneLayout> Layout = ZoneActor ? ZoneActor->GetLayout() : nullptr;
	if (!Layout.IsValid())
	{
		return TEXT("No zone here");
	}
	const FVector O = ZoneActor->GetActorLocation();
	const FVector Feet = Body->GetActorLocation() - FVector(0.0, 0.0, Body->GetSimpleCollisionHalfHeight());
	// A closed ring (a pinwheel 4.3 m across) of chests with the Bank in its west side, around the player: chests 1.2 x 0.7 m,
	// the Bank 1.4 x 0.9 m. Gaps are under an Echo's width, so the only way to the middle is through the furniture.
	struct FSpot { const TCHAR* Piece; double X; double Y; double Yaw; };
	const FSpot Spots[] = {
		{ TEXT("chest"), -1.55,  1.80,  0.0 }, { TEXT("chest"), -0.35,  1.80,  0.0 }, { TEXT("chest"),  0.85,  1.80,  0.0 },
		{ TEXT("chest"),  1.80,  1.55, 90.0 }, { TEXT("chest"),  1.80,  0.35, 90.0 }, { TEXT("chest"),  1.80, -0.85, 90.0 },
		{ TEXT("chest"),  1.55, -1.80,  0.0 }, { TEXT("chest"),  0.35, -1.80,  0.0 }, { TEXT("chest"), -0.85, -1.80,  0.0 },
		{ TEXT("bank"),  -1.70,  0.75, 90.0 }, { TEXT("chest"), -1.80, -0.55, 90.0 },
	};
	int32 Placed = 0;
	FString FirstFailure;
	for (FSpot S : Spots)
	{
		// With the Core: it takes the middle of the east side (where Echoes from the east arrive), its inner face where the chest's was.
		if (bCore && S.X == 1.80 && S.Y == 0.35)
		{
			S = { TEXT("core"), 2.05, 0.35, 0.0 };
		}
		const double X = Feet.X + S.X * Cm;
		const double Y = Feet.Y + S.Y * Cm;
		const FVector At(X, Y, O.Z + Layout->HeightAt((X - O.X) / Cm, (Y - O.Y) / Cm) * Cm);
		FString Why;
		int32 Id = INDEX_NONE;
		FZoneCoord Where;
		if (Build->PlacePiece(Body->GetPlayerKey(), Body->GetCharacterName(), S.Piece, At, S.Yaw, Body->GetActorLocation(), Why, Id, Where, true))
		{
			++Placed;
		}
		else if (FirstFailure.IsEmpty())
		{
			FirstFailure = FString::Printf(TEXT("%s at (%.2f, %.2f): %s"), S.Piece, S.X, S.Y, *Why);
		}
	}
	return FString::Printf(TEXT("Ring around %s: placed %d of %d%s%s"), *Body->GetCharacterName(), Placed, int32(UE_ARRAY_COUNT(Spots)),
		FirstFailure.IsEmpty() ? TEXT("") : TEXT("; first failure: "), *FirstFailure);
}

FString ASVGameMode::AdminBlastSetup(const FString& Target, const FString& OtherName)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	ASVCharacter* Other = ResolveTarget(OtherName, Error);
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	USVLifeSubsystem* Life = GetWorld()->GetSubsystem<USVLifeSubsystem>();
	if (!Body || !Other || !Build || !Life)
	{
		return Error.IsEmpty() ? FString(TEXT("Building or life is not running")) : Error;
	}
	// The charge this player set last, within 5 m.
	const ASVCharge* Charge = nullptr;
	for (TActorIterator<ASVCharge> It(GetWorld()); It; ++It)
	{
		if (It->GetOwnerKey() == Body->GetPlayerKey() && FVector::Dist(It->GetActorLocation(), Body->GetActorLocation()) < 500.0)
		{
			Charge = *It;
		}
	}
	if (!Charge)
	{
		return TEXT("No charge of yours within 5 m");
	}
	const FVector C = Charge->GetActorLocation();
	const double Yaw = Body->GetActorRotation().Yaw;
	const FVector F = FRotator(0.0, Yaw, 0.0).Vector();
	const FVector R = FRotator(0.0, Yaw + 90.0, 0.0).Vector();
	auto Ground = [this](const FVector& P)
	{
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SVBlastSetup), false);
		return GetWorld()->LineTraceSingleByChannel(Hit, P + FVector(0.0, 0.0, 400.0), P - FVector(0.0, 0.0, 800.0), ECC_Visibility, Params) ? Hit.ImpactPoint : P;
	};
	TArray<FString> Notes;
	// Cover: a concrete wall across the line 2.2 m beyond the charge.
	FString Why;
	int32 WallId = INDEX_NONE;
	FZoneCoord Zone;
	if (Build->PlacePiece(Body->GetPlayerKey(), Body->GetCharacterName(), TEXT("concrete_wall"), Ground(C + F * 220.0), Yaw + 90.0, Body->GetActorLocation(), Why, WallId, Zone, true))
	{
		Notes.Add(FString::Printf(TEXT("wall #%d"), WallId));
	}
	else
	{
		Notes.Add(FString::Printf(TEXT("no wall (%s)"), *Why));
	}
	// Everyone else is put in place just before it goes off (0.15 s): people flee and Echoes chase, so placed earlier they
	// would no longer be where the check expects them.
	const float Delay = FMath::Max(0.01f, Charge->GetFuseLeft() - 0.15f);
	// Bring a person and two Echoes to wait 20 m off now, outside the blast: one fetched from far away has no body yet, and
	// a blast only reaches bodies. In the seconds before the placement they get one (the placement takes bodies first).
	{
		TSet<uint64> Staged;
		for (const bool bEcho : { false, true, true })
		{
			FString Note;
			const uint64 Id = Life->DebugBringNearest(Ground(C - F * 2000.0 + R * (Staged.Num() * 300.0)), bEcho, Staged, Note);
			if (Id != 0)
			{
				Staged.Add(Id);
			}
		}
		Notes.Add(FString::Printf(TEXT("%d waiting 20 m off"), Staged.Num()));
	}
	TWeakObjectPtr<ASVCharacter> WeakOther = Other;
	auto Arrange = [this, WeakOther, Life, C, F, R, Ground, Notes]() mutable
	{
	ASVCharacter* Other = WeakOther.Get();
	if (!Other)
	{
		return;
	}
	// The other player in the open, 2.5 m to the right of the charge.
	const FVector OtherAt = Ground(C + R * 250.0);
	Other->TeleportTo(OtherAt + FVector(0.0, 0.0, Other->GetSimpleCollisionHalfHeight() + 5.0), Other->GetActorRotation(), false, true);
	Notes.Add(FString::Printf(TEXT("%s at %s"), *Other->GetPlayerKey(), *OtherAt.ToCompactString()));
	// Life: an Echo in the open (left), a person in the open (front right), and an Echo behind the wall.
	TSet<uint64> Used;
	struct FSpot { const TCHAR* Label; FVector At; bool bEcho; };
	const FSpot Spots[] = {
		{ TEXT("open Echo"), Ground(C - R * 250.0), true },
		{ TEXT("open person"), Ground(C + F * 100.0 + R * 150.0), false },
		{ TEXT("covered Echo"), Ground(C + F * 360.0), true },
	};
	for (const FSpot& S : Spots)
	{
		FString Note;
		const uint64 Id = Life->DebugBringNearest(S.At, S.bEcho, Used, Note);
		if (Id != 0)
		{
			Used.Add(Id);
		}
		Notes.Add(FString::Printf(TEXT("%s: %s at %s"), S.Label, *Note, *S.At.ToCompactString()));
	}
	UE_LOG(LogSolarVoidNet, Log, TEXT("SVBlastSetup: Blast setup around the charge at %s: %s"), *C.ToCompactString(), *FString::Join(Notes, TEXT("; ")));
	};
	FTimerHandle Handle;
	GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, MoveTemp(Arrange)), Delay, false);
	return FString::Printf(TEXT("Blast setup: %s; the others are put in place in %.2f s, just before the charge goes off"), *FString::Join(Notes, TEXT("; ")), Delay);
}

FString ASVGameMode::AdminBreakPiece(const FString& Target, FName Piece, bool bAnywhereInZone)
{
	FString Error;
	ASVCharacter* Body = ResolveTarget(Target, Error);
	USVBuildSubsystem* Build = GetWorld()->GetSubsystem<USVBuildSubsystem>();
	USVZoneManagerSubsystem* Zones = GetWorld()->GetSubsystem<USVZoneManagerSubsystem>();
	if (!Body || !Build || !Zones)
	{
		return Body ? FString(TEXT("Building is not running")) : Error;
	}
	const FZoneCoord Zone = Zones->ZoneAt(Body->GetActorLocation());
	const FSVPlacedPiece* Best = nullptr;
	double BestD = bAnywhereInZone ? TNumericLimits<double>::Max() : 30.0 * Cm;
	for (const FSVPlacedPiece& P : Build->PiecesIn(Zone))
	{
		const double D = FVector::Dist(P.Transform.GetLocation(), Body->GetActorLocation());
		if (P.Piece == Piece && D < BestD)
		{
			BestD = D;
			Best = Build->FindPiece(Zone, P.Id);
		}
	}
	if (!Best)
	{
		return FString::Printf(TEXT("No %s %s"), *Piece.ToString(), bAnywhereInZone ? TEXT("in this zone") : TEXT("within 30 m"));
	}
	const int32 Id = Best->Id;
	// As an Echo would: no attacking player, Echo damage, enough to break it in one blow.
	Build->DamagePiece(Zone, Id, 1.0e9, TEXT("echo"), FString());
	return FString::Printf(TEXT("Broke %s #%d in %s"), *Piece.ToString(), Id, *Zone.ToString());
}