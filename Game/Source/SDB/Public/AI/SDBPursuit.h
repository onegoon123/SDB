#pragma once

#include "CoreMinimal.h"

// Only observations enter this record. Movement code has no need for a target pawn.
struct FSDBPursuit
{
    enum class EPhase : uint8 { Idle, Dispatch, Chase, Search, Return };
    EPhase Phase = EPhase::Idle;
    FVector Lead = FVector::ZeroVector;
    double LastObservation = -1.;
    double SearchStarted = -1.;
    double Dispatched = -1.;
    bool bVehicle = false;
    FVector ObservedVelocity = FVector::ZeroVector;
    bool IsSearching() const { return Phase==EPhase::Search; }
    bool InProgress() const { return Phase!=EPhase::Idle && Phase!=EPhase::Return; }
    void Report(FVector Location, double Time)
    {
        if (Time < LastObservation) return;
        Lead = Location;
        LastObservation = Dispatched = Time;
        Phase = EPhase::Dispatch;
        SearchStarted = -1.;
        bVehicle = false;
        ObservedVelocity = FVector::ZeroVector;
    }
    void See(FVector Position, bool InCar, double Time, FVector Velocity = FVector::ZeroVector)
    {
        Lead = Position;
        bVehicle = InCar;
        ObservedVelocity = InCar ? FVector(Velocity.X, Velocity.Y, 0.) : FVector::ZeroVector;
        LastObservation = Time;
        Phase = EPhase::Chase;
        SearchStarted = -1.;
    }
    void Arrive(double Now)
    {
        if (Phase!=EPhase::Dispatch) return;
        SearchStarted = Now;
        Phase = EPhase::Search;
    }
    bool Advance(double Now, double Duration)
    {
        if (Phase==EPhase::Chase && Now-LastObservation >= .35)
        {
            Phase = EPhase::Search;
            SearchStarted = LastObservation;
        }
        return IsSearching() && Now-SearchStarted >= Duration;
    }
    // Support units lead the car only while in contact. Fade the intercept
    // near the suspect so a stopped or turning car does not get overshot.
    FVector Intercept(const FVector& From, int32 Unit) const
    {
        if (Phase != EPhase::Chase || !bVehicle || Unit == 0) return Lead;
        const double Weight = FMath::SmoothStep(1300., 5500., FVector::Dist2D(From, Lead));
        return Lead + (ObservedVelocity * (Unit == 1 ? 1.25 : 2.5)).GetClampedToMaxSize(5200.) * Weight;
    }
    FVector SearchPoint(double Now, int32 Unit, bool Driving, int32 Sectors = 2) const
    {
        if (!IsSearching() || Now-SearchStarted < 3.) return Lead;
        const int32 Step = FMath::FloorToInt((Now-SearchStarted)/8.);
        const double Radius = Driving ? 3100.+Step%3*1200. : 650.+Step%3*340.;
        return Lead + FVector(Radius,0,0).RotateAngleAxis(137.*Step+360.*Unit/Sectors,FVector::UpVector);
    }
};
