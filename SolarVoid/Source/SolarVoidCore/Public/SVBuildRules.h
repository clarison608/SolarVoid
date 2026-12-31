#pragma once

#include "CoreMinimal.h"
#include "SVGameData.h"
#include "SVStructure.h"

/** An Anchor plot (GAME_SPEC 9.3). Times are UTC ticks; 0 means not set. */
struct SOLARVOIDCORE_API FSVPlotState
{
	/** Player key of the owner; empty = unowned. */
	FString Owner;
	FString OwnerName;
	int64 ClaimedTicks = 0;
	/** When the plot became empty (nothing built but the Claim Marker); 0 while something stands. */
	int64 EmptySinceTicks = 0;
	/** Owner ruling (M5): when the plot's Core broke; 0 while a Core stands (or none was ever built). While set, the base falls apart. */
	int64 CoreLostTicks = 0;

	bool IsOwned() const { return !Owner.IsEmpty(); }
	bool IsFallingApart() const { return CoreLostTicks != 0; }
};

/** How a loose item looks under sun damage (GAME_SPEC 9.4). */
enum class ESVSunLook : uint8
{
	Fresh,
	Fading,
	Cracking,
};

namespace SolarVoid::BuildRules
{
	/** World transform of one shape of a piece placed at PieceCm (location cm, yaw), for a 1 m cube mesh (scale = size in m). */
	SOLARVOIDCORE_API FTransform ShapeTransform(const FSVPieceShape& Shape, const FTransform& PieceCm);
	/** World bounds of a placed piece, cm. */
	SOLARVOIDCORE_API FBox PieceBoundsCm(const FSVPieceDef& Def, const FTransform& PieceCm);

	/** The structure piece of a placed building piece. */
	SOLARVOIDCORE_API FSVStructPiece PieceFor(const FSVBuildingData& Data, const FSVPieceDef& Def, const FTransform& PieceCm, bool bGrounded);
	/** The structure piece of a generated 4 m support cell. */
	SOLARVOIDCORE_API FSVStructPiece CellFor(const FSVBuildingData& Data, FName Material, const FBox& BoundsCm, bool bGrounded);

	/** Snaps a placement to the build grid (furniture is free) and the yaw to 90 degree steps. */
	SOLARVOIDCORE_API FTransform Snap(const FSVBuildingData& Data, const FSVPieceDef& Def, const FVector& WorldCm, double YawDeg);

	/**
	 * Owner ruling (M5): Echoes damage anything. Outside Anchors players damage anything. In an Anchor a player damages an
	 * unowned structure, or one on a plot they own; never one on someone else's plot (group members included).
	 * AttackerKey empty = an Echo.
	 */
	SOLARVOIDCORE_API bool CanDamage(bool bInAnchor, const FString& AttackerKey, const FString& PlotOwner);
	/** Structure damage from a raw hit: x damage_multipliers[source], x anchor_damage_multiplier in Anchors. */
	SOLARVOIDCORE_API double StructureDamage(const FSVBuildingData& Data, FName Source, double Raw, bool bInAnchor);

	/** Health lost per real second to decay (GAME_SPEC 9.1), time_scale applied. */
	SOLARVOIDCORE_API double DecayPerSecond(const FSVGameData& Data, bool bInAnchor, double MaxHealth);
	/** Materials back from salvaging a piece at HealthFraction: floor(cost x salvage_fraction x health). */
	SOLARVOIDCORE_API TArray<FSVItemCost> Salvage(const FSVBuildingData& Data, const FSVPieceDef& Def, double HealthFraction);
	/** Materials to repair a piece from HealthFraction to full: ceil(cost x missing). */
	SOLARVOIDCORE_API TArray<FSVItemCost> RepairCost(const FSVPieceDef& Def, double HealthFraction);

	/** Plots per side of a zone. */
	SOLARVOIDCORE_API int32 PlotsPerSide(const FSVBuildingData& Data, double ZoneSizeM);
	/** Zone-local bounds of plot Index (metres). */
	SOLARVOIDCORE_API FBox2D PlotBoundsM(const FSVBuildingData& Data, double ZoneSizeM, int32 Index);
	/** The plot holding a zone-local point (metres), or INDEX_NONE. */
	SOLARVOIDCORE_API int32 PlotAt(const FSVBuildingData& Data, double ZoneSizeM, const FVector2D& LocalM);
	/** True if a whole zone-local box (metres) lies inside plot Index. */
	SOLARVOIDCORE_API bool BoxInPlot(const FSVBuildingData& Data, double ZoneSizeM, int32 Index, const FBox2D& LocalM);

	/** Real seconds an empty owned plot lasts (plot_expiry_days, time_scale applied). */
	SOLARVOIDCORE_API double PlotExpirySeconds(const FSVGameData& Data);
	/** Seconds until an empty plot is lost; a large number while something stands on it. */
	SOLARVOIDCORE_API double PlotSecondsLeft(const FSVGameData& Data, const FSVPlotState& Plot, int64 NowTicks);
	/**
	 * After pieces on a plot changed: anything built (not the Claim Marker) stops and resets the timer; an empty plot
	 * starts it if it was not running. Returns true if the timer just started (warn the owner).
	 */
	SOLARVOIDCORE_API bool UpdatePlotTimer(FSVPlotState& Plot, int32 BuiltPieces, int64 NowTicks);
	/** True when an empty plot's time is up: ownership is lost. */
	SOLARVOIDCORE_API bool PlotExpired(const FSVGameData& Data, const FSVPlotState& Plot, int64 NowTicks);

	// ---- Core (owner ruling M5) ----

	/** Real seconds a base takes to fall apart once its Core breaks (core_fall_apart_hours, time_scale applied). */
	SOLARVOIDCORE_API double CoreFallApartSeconds(const FSVGameData& Data);
	/** Health a piece of a falling base loses per real second: full health over CoreFallApartSeconds, so all of it is gone in time. */
	SOLARVOIDCORE_API double FallApartPerSecond(const FSVGameData& Data, double MaxHealth);
	/**
	 * May a piece of this kind go on an owned plot (Anchors)? A plot holds one Core, built first: nothing but the Core (and the
	 * Claim Marker that claims the plot) can be built while the plot has no standing Core.
	 */
	SOLARVOIDCORE_API bool CoreAllows(ESVPieceKind Kind, bool bPlotHasCore, FString& OutWhy);
	/** The Core broke on an owned plot: the base starts falling apart. */
	SOLARVOIDCORE_API void OnCoreLost(FSVPlotState& Plot, int64 NowTicks);
	/** A Core was built on the plot: falling apart stops. Returns true if the base was falling apart. */
	SOLARVOIDCORE_API bool OnCoreBuilt(FSVPlotState& Plot);
	/** A falling base with nothing left on the plot is lost at once. */
	SOLARVOIDCORE_API bool LostToFallingApart(const FSVPlotState& Plot, int32 PiecesLeft);
	/** Seconds until a falling base is gone, if nothing is rebuilt (0 when not falling). */
	SOLARVOIDCORE_API double FallApartSecondsLeft(const FSVGameData& Data, const FSVPlotState& Plot, int64 NowTicks);

	// ---- Explosives (owner ruling M5) ----

	/** Explosives never damage structures in Anchors; elsewhere they do. */
	SOLARVOIDCORE_API bool ExplosiveDamagesStructure(bool bInAnchor);
	/** Damage at DistanceCm from the blast: full at the centre, half at the edge of the radius, nothing beyond it. */
	SOLARVOIDCORE_API double ExplosionDamageAt(double Damage, double RadiusCm, double DistanceCm);

	/** Real seconds a loose item survives in the open (GAME_SPEC 9.4 formula, time_scale applied). Durability fraction 1 = full. */
	SOLARVOIDCORE_API double SunSurvivalSeconds(const FSVGameData& Data, FName Tier, double DurabilityFraction);
	SOLARVOIDCORE_API ESVSunLook SunLook(const FSVSunDamageData& Data, double ExposedFraction);
}
