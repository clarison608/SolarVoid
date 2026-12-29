#include "SVZoneLayout.h"

FVector FSVBuilding::Center() const
{
	return FVector(Origin.X, Origin.Y, BaseM);
}

int32 FSVBuilding::NumFallen() const
{
	int32 Count = 0;
	for (const FSVBuildingCell& Cell : Cells)
	{
		Count += Cell.bStanding ? 0 : 1;
	}
	return Count;
}

FTransform FSVRubblePiece::FinalPose() const
{
	return FTransform(FinalRotation, FinalCenter, HalfExtent * 2.0);
}

FTransform FSVRubblePiece::PoseAt(double Seconds) const
{
	const double Elapsed = Seconds - DelayS;
	if (Elapsed <= 0.0)
	{
		return FTransform(FRotator::ZeroRotator, StartCenter, HalfExtent * 2.0);
	}
	if (DurationS <= 0.0 || Elapsed >= DurationS)
	{
		return FinalPose();
	}
	const double T = Elapsed / DurationS;
	// Falls with growing speed; drifts sideways and tumbles towards its resting pose.
	FVector Location = FMath::Lerp(StartCenter, FinalCenter, T);
	Location.Z = StartCenter.Z + (FinalCenter.Z - StartCenter.Z) * T * T;
	const FQuat Rotation = FQuat::Slerp(FQuat::Identity, FinalRotation.Quaternion(), T);
	return FTransform(Rotation, Location, HalfExtent * 2.0);
}

double FSVZoneLayout::HeightAt(double X, double Y) const
{
	if (N < 2 || CellM <= 0.0)
	{
		return 0.0;
	}
	const double FX = FMath::Clamp(X / CellM, 0.0, double(N - 1));
	const double FY = FMath::Clamp(Y / CellM, 0.0, double(N - 1));
	const int32 I = FMath::Min(int32(FX), N - 2);
	const int32 J = FMath::Min(int32(FY), N - 2);
	const double TX = FX - I;
	const double TY = FY - J;
	const double A = FMath::Lerp(HeightAtVertex(I, J), HeightAtVertex(I + 1, J), TX);
	const double B = FMath::Lerp(HeightAtVertex(I, J + 1), HeightAtVertex(I + 1, J + 1), TX);
	return FMath::Lerp(A, B, TY);
}

double FSVZoneLayout::CollapseDurationS() const
{
	double Longest = 0.0;
	for (const FSVRubblePiece& Piece : Rubble)
	{
		Longest = FMath::Max(Longest, Piece.DelayS + Piece.DurationS);
	}
	return Longest;
}

int64 FSVZoneLayout::ApproxBytes() const
{
	int64 Bytes = sizeof(FSVZoneLayout);
	Bytes += Heights.GetAllocatedSize() + Road.GetAllocatedSize() + Reachable.GetAllocatedSize();
	Bytes += Crossings.GetAllocatedSize() + Buildings.GetAllocatedSize() + Rubble.GetAllocatedSize() + Props.GetAllocatedSize();
	Bytes += LootContainers.GetAllocatedSize() + SpawnPoints.GetAllocatedSize();
	for (const FSVBuilding& Building : Buildings)
	{
		Bytes += Building.Cells.GetAllocatedSize();
	}
	return Bytes;
}
