#pragma once

#include "CoreMinimal.h"

namespace HanbitRoad
{
struct FLane
{
    int32 From, To, Half, Street;
    FVector Origin, Forward, Right;
    double Length;
    int32 Approach = INDEX_NONE;
    double ToJunction = 0.;
    bool bDeadEnd = false;
    double Project(const FVector& P) const
    {
        return FVector::DotProduct(P-Origin,Forward);
    }
    FLane(int32 A, int32 B, int32 Width, int32 Road);
    double CornerSpan(const FLane& Exit) const
    {
        return FMath::Min(1150.,FMath::Min(Length,Exit.Length));
    }
    FVector Sample(double Distance, bool bWalk) const
    {
        const double Offset = bWalk ? Half + 171. : (Half >= 700 ? 0.75 : 0.5) * Half;
        return Origin + Forward * Distance + Right * Offset;
    }
};

/** Immutable road topology shared by civilian traffic and police. Lane Id ^ 1 reverses an edge. */
struct FNetwork
{
    static const FNetwork& Get();
    TArray<FLane> Lanes;
    TArray<TArray<int32>> Exits;
    TArray<int32> JunctionWidths;
    double MaxMidpointReach = 0.;

    // Each directed lane belongs to exactly one cell. Callers retain their
    // own distance, direction and reachability checks on this small superset.
    template<typename Visitor>
    void VisitOrigins(const FVector& Point, double Radius, Visitor&& Visit) const
    {
        const FIntPoint Min = Cell(Point.X - Radius, Point.Y - Radius);
        const FIntPoint Max = Cell(Point.X + Radius, Point.Y + Radius);
        for (int32 X = Min.X; X <= Max.X; ++X)
            for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
                if (const auto* Ids = Origins.Find(FIntPoint(X, Y)))
                    for (int32 Id : *Ids) Visit(Id);
    }

private:
    static FIntPoint Cell(double X, double Y)
    {
        constexpr double Size = 5000.;
        return FIntPoint(FMath::FloorToInt(X / Size), FMath::FloorToInt(Y / Size));
    }
    TMap<FIntPoint, TArray<int32>> Origins;
    FNetwork();
    void BuildApproaches();
};
}
