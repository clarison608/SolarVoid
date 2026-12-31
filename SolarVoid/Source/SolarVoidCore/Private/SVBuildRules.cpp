#include "SVBuildRules.h"

namespace SolarVoid::BuildRules
{
	namespace
	{
		constexpr double Cm = 100.0;
		constexpr double SecondsPerHour = 3600.0;
		constexpr double SecondsPerDay = 86400.0;

		double Scale(const FSVGameData& Data)
		{
			return Data.Server.TimeScale > 0.0 ? Data.Server.TimeScale : 1.0;
		}
	}

	FTransform ShapeTransform(const FSVPieceShape& Shape, const FTransform& PieceCm)
	{
		const FTransform Local(FRotator(Shape.PitchDeg, 0.0, 0.0), Shape.OffsetM * Cm, Shape.SizeM);
		return Local * FTransform(PieceCm.GetRotation(), PieceCm.GetLocation());
	}

	FBox PieceBoundsCm(const FSVPieceDef& Def, const FTransform& PieceCm)
	{
		FBox Box(ForceInit);
		for (const FSVPieceShape& S : Def.Shapes)
		{
			const FTransform T = ShapeTransform(S, PieceCm);
			// A 1 m cube centred on the origin, scaled to the shape.
			Box += FBox(FVector(-50.0), FVector(50.0)).TransformBy(T);
		}
		return Box;
	}

	FSVStructPiece PieceFor(const FSVBuildingData& Data, const FSVPieceDef& Def, const FTransform& PieceCm, bool bGrounded)
	{
		FSVStructPiece P;
		P.BoundsCm = PieceBoundsCm(Def, PieceCm);
		const FSVMaterialDef* M = Data.FindMaterial(Def.Material);
		P.MaxHealth = (M ? M->Health : 1.0) * Def.HealthMultiplier;
		P.Health = P.MaxHealth;
		P.Weight = (M ? M->Weight : 0.0) * Def.WeightMultiplier;
		P.Capacity = M ? M->Capacity : 0.0;
		P.Span = M ? M->Span : 0;
		P.bGrounded = bGrounded;
		return P;
	}

	FSVStructPiece CellFor(const FSVBuildingData& Data, FName Material, const FBox& BoundsCm, bool bGrounded)
	{
		FSVStructPiece P;
		P.BoundsCm = BoundsCm;
		const FSVMaterialDef* M = Data.FindMaterial(Material);
		P.MaxHealth = (M ? M->Health : 1.0) * Data.CellHealthMultiplier;
		P.Health = P.MaxHealth;
		P.Weight = (M ? M->Weight : 0.0) * Data.CellWeightMultiplier;
		P.Capacity = (M ? M->Capacity : 0.0) * Data.CellCapacityMultiplier;
		P.Span = M ? M->Span : 0;
		P.bGrounded = bGrounded;
		return P;
	}

	FTransform Snap(const FSVBuildingData& Data, const FSVPieceDef& Def, const FVector& WorldCm, double YawDeg)
	{
		const double Yaw = FMath::RoundToDouble(YawDeg / 90.0) * 90.0;
		FVector L = WorldCm;
		if (!Def.bFree && Data.GridM > 0.0)
		{
			const double G = Data.GridM * Cm;
			L.X = FMath::RoundToDouble(L.X / G) * G;
			L.Y = FMath::RoundToDouble(L.Y / G) * G;
		}
		return FTransform(FRotator(0.0, FRotator::NormalizeAxis(Yaw), 0.0), L);
	}

	bool CanDamage(bool bInAnchor, const FString& AttackerKey, const FString& PlotOwner)
	{
		if (AttackerKey.IsEmpty() || !bInAnchor)
		{
			return true;
		}
		return PlotOwner.IsEmpty() || PlotOwner == AttackerKey;
	}

	double StructureDamage(const FSVBuildingData& Data, FName Source, double Raw, bool bInAnchor)
	{
		return FMath::Max(0.0, Raw) * Data.DamageMultiplier(Source) * (bInAnchor ? Data.AnchorDamageMultiplier : 1.0);
	}

	double DecayPerSecond(const FSVGameData& Data, bool bInAnchor, double MaxHealth)
	{
		const double Percent = bInAnchor ? Data.Building.AnchorDecayPercentPerDay / SecondsPerDay : Data.Building.DecayPercentPerHour / SecondsPerHour;
		return MaxHealth * Percent / 100.0 * Scale(Data);
	}

	TArray<FSVItemCost> Salvage(const FSVBuildingData& Data, const FSVPieceDef& Def, double HealthFraction)
	{
		TArray<FSVItemCost> Out;
		if (Def.IsCrafted())
		{
			// M6.4: a crafted piece in good enough condition comes back as its item; a badly damaged one gives nothing.
			if (HealthFraction + KINDA_SMALL_NUMBER >= Data.CraftedSalvageMinHealth)
			{
				Out.Add({ Def.Item, 1 });
			}
			return Out;
		}
		for (const FSVItemCost& C : Def.Cost)
		{
			const int32 Back = FMath::FloorToInt(C.Count * Data.SalvageFraction * FMath::Clamp(HealthFraction, 0.0, 1.0) + KINDA_SMALL_NUMBER);
			if (Back > 0)
			{
				Out.Add({ C.Item, Back });
			}
		}
		return Out;
	}

	TArray<FSVItemCost> RepairCost(const FSVPieceDef& Def, double HealthFraction)
	{
		TArray<FSVItemCost> Out;
		const double Missing = 1.0 - FMath::Clamp(HealthFraction, 0.0, 1.0);
		if (Missing <= KINDA_SMALL_NUMBER)
		{
			return Out;
		}
		for (const FSVItemCost& C : Def.FullRepairCost()) // M6.4: crafted pieces repair with materials, not with their item
		{
			Out.Add({ C.Item, FMath::Max(1, static_cast<int32>(FMath::CeilToInt(C.Count * Missing - KINDA_SMALL_NUMBER))) });
		}
		return Out;
	}

	int32 PlotsPerSide(const FSVBuildingData& Data, double ZoneSizeM)
	{
		const double Usable = ZoneSizeM - 2.0 * Data.PlotMarginM + Data.PlotGapM;
		const double Step = Data.PlotSizeM + Data.PlotGapM;
		return Step > 0.0 ? FMath::Max(0, FMath::FloorToInt(Usable / Step)) : 0;
	}

	FBox2D PlotBoundsM(const FSVBuildingData& Data, double ZoneSizeM, int32 Index)
	{
		const int32 N = PlotsPerSide(Data, ZoneSizeM);
		if (N <= 0 || Index < 0 || Index >= N * N)
		{
			return FBox2D(ForceInit);
		}
		const double Step = Data.PlotSizeM + Data.PlotGapM;
		const FVector2D Min(Data.PlotMarginM + (Index % N) * Step, Data.PlotMarginM + (Index / N) * Step);
		return FBox2D(Min, Min + FVector2D(Data.PlotSizeM));
	}

	int32 PlotAt(const FSVBuildingData& Data, double ZoneSizeM, const FVector2D& LocalM)
	{
		const int32 N = PlotsPerSide(Data, ZoneSizeM);
		const double Step = Data.PlotSizeM + Data.PlotGapM;
		if (N <= 0)
		{
			return INDEX_NONE;
		}
		const int32 IX = FMath::FloorToInt((LocalM.X - Data.PlotMarginM) / Step);
		const int32 IY = FMath::FloorToInt((LocalM.Y - Data.PlotMarginM) / Step);
		if (IX < 0 || IY < 0 || IX >= N || IY >= N)
		{
			return INDEX_NONE;
		}
		const int32 Index = IX + IY * N;
		return PlotBoundsM(Data, ZoneSizeM, Index).IsInside(LocalM) ? Index : INDEX_NONE;
	}

	bool BoxInPlot(const FSVBuildingData& Data, double ZoneSizeM, int32 Index, const FBox2D& LocalM)
	{
		const FBox2D Plot = PlotBoundsM(Data, ZoneSizeM, Index);
		return Plot.bIsValid && Plot.IsInside(LocalM.Min + FVector2D(0.01)) && Plot.IsInside(LocalM.Max - FVector2D(0.01));
	}

	double PlotExpirySeconds(const FSVGameData& Data)
	{
		return Data.Server.PlotExpiryDays * SecondsPerDay / Scale(Data);
	}

	double PlotSecondsLeft(const FSVGameData& Data, const FSVPlotState& Plot, int64 NowTicks)
	{
		if (!Plot.IsOwned() || Plot.EmptySinceTicks == 0)
		{
			return TNumericLimits<double>::Max();
		}
		const double Elapsed = double(NowTicks - Plot.EmptySinceTicks) / ETimespan::TicksPerSecond;
		return PlotExpirySeconds(Data) - Elapsed;
	}

	bool UpdatePlotTimer(FSVPlotState& Plot, int32 BuiltPieces, int64 NowTicks)
	{
		if (!Plot.IsOwned())
		{
			Plot.EmptySinceTicks = 0;
			return false;
		}
		if (BuiltPieces > 0)
		{
			Plot.EmptySinceTicks = 0;
			return false;
		}
		if (Plot.EmptySinceTicks == 0)
		{
			Plot.EmptySinceTicks = NowTicks;
			return true;
		}
		return false;
	}

	bool PlotExpired(const FSVGameData& Data, const FSVPlotState& Plot, int64 NowTicks)
	{
		return Plot.IsOwned() && Plot.EmptySinceTicks != 0 && PlotSecondsLeft(Data, Plot, NowTicks) <= 0.0;
	}

	double CoreFallApartSeconds(const FSVGameData& Data)
	{
		return Data.Building.CoreFallApartHours * SecondsPerHour / Scale(Data);
	}

	double FallApartPerSecond(const FSVGameData& Data, double MaxHealth)
	{
		const double Seconds = CoreFallApartSeconds(Data);
		return Seconds > 0.0 ? MaxHealth / Seconds : MaxHealth;
	}

	bool CoreAllows(ESVPieceKind Kind, bool bPlotHasCore, FString& OutWhy)
	{
		if (Kind == ESVPieceKind::ClaimMarker)
		{
			return true;
		}
		if (Kind == ESVPieceKind::Core)
		{
			if (bPlotHasCore)
			{
				OutWhy = TEXT("This plot already has a Core (aim at it and press H to move it)");
				return false;
			}
			return true;
		}
		if (!bPlotHasCore)
		{
			OutWhy = TEXT("Build a Core on this plot first");
			return false;
		}
		return true;
	}

	void OnCoreLost(FSVPlotState& Plot, int64 NowTicks)
	{
		if (Plot.IsOwned() && Plot.CoreLostTicks == 0)
		{
			Plot.CoreLostTicks = NowTicks;
		}
	}

	bool OnCoreBuilt(FSVPlotState& Plot)
	{
		const bool bWas = Plot.CoreLostTicks != 0;
		Plot.CoreLostTicks = 0;
		return bWas;
	}

	bool LostToFallingApart(const FSVPlotState& Plot, int32 PiecesLeft)
	{
		return Plot.IsOwned() && Plot.IsFallingApart() && PiecesLeft <= 0;
	}

	double FallApartSecondsLeft(const FSVGameData& Data, const FSVPlotState& Plot, int64 NowTicks)
	{
		if (!Plot.IsFallingApart())
		{
			return 0.0;
		}
		return FMath::Max(0.0, CoreFallApartSeconds(Data) - double(NowTicks - Plot.CoreLostTicks) / ETimespan::TicksPerSecond);
	}

	bool ExplosiveDamagesStructure(bool bInAnchor)
	{
		return !bInAnchor;
	}

	double ExplosionDamageAt(double Damage, double RadiusCm, double DistanceCm)
	{
		if (RadiusCm <= 0.0 || DistanceCm > RadiusCm)
		{
			return 0.0;
		}
		return Damage * FMath::Lerp(1.0, 0.5, FMath::Clamp(DistanceCm / RadiusCm, 0.0, 1.0));
	}

	double SunSurvivalSeconds(const FSVGameData& Data, FName Tier, double DurabilityFraction)
	{
		const FSVSunDamageData& S = Data.SunDamage;
		const int32* T = S.Tiers.Find(Tier);
		const double TierFraction = (T && S.MaxTier > 0) ? double(*T) / S.MaxTier : 0.0;
		const double Hours = S.BaseHours + S.TierHours * TierFraction + S.DurabilityHours * FMath::Clamp(DurabilityFraction, 0.0, 1.0);
		return Hours * SecondsPerHour / Scale(Data);
	}

	ESVSunLook SunLook(const FSVSunDamageData& Data, double ExposedFraction)
	{
		return ExposedFraction >= Data.CrackAt ? ESVSunLook::Cracking : ExposedFraction >= Data.FadeAt ? ESVSunLook::Fading : ESVSunLook::Fresh;
	}
}
