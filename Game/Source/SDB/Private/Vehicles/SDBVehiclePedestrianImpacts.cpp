#include "Vehicles/SDBDrivableVehicle.h"

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "MoverComponent.h"
#include "PhysicsEngine/BodySetup.h"
#include "World/SDBTrafficCitizen.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"

namespace
{
constexpr double MinimumVehicleApproach = 180.0;
constexpr double CmPerSecondToKmh = 0.036;
constexpr double ContactTolerance = 2.0;

// A swept query has no Chaos contact impulse. Estimate the impulse for an
// inelastic normal contact, in N s, using the relative speed at the bumper.
// A common pedestrian mass keeps clothes and physics LOD out of damage tuning.
constexpr double PedestrianKg = 75.;
constexpr double ReferenceCarKg = 1650.;
constexpr double ReducedMass(double CarKg)
{
    return CarKg * PedestrianKg / (CarKg + PedestrianKg);
}

FVector GetImpactDirection(const FHitResult& Hit, const FTransform& Guard, const FVector& Extent, const FVector& Victim)
{
    if (!Hit.bStartPenetrating)
    {
        const FVector Direction = (-Hit.ImpactNormal).GetSafeNormal2D();
        if (!Direction.IsNearlyZero() && FVector::DotProduct(Direction, Victim - Guard.GetLocation()) > 0.0)
            return Direction;
    }

    const FVector Local = Guard.InverseTransformPositionNoScale(Victim);
    const bool bFrontOrRear = Extent.X - FMath::Abs(Local.X) <= Extent.Y - FMath::Abs(Local.Y);
    const FVector Face = bFrontOrRear ? FVector(FMath::Sign(Local.X), 0, 0) : FVector(0, FMath::Sign(Local.Y), 0);
    return Guard.TransformVectorNoScale(Face).GetSafeNormal2D();
}
}

void ASDBDrivableVehicle::InitializePedestrianImpacts()
{
    static const FName HullName(TEXT("WalkingHull"));
    for (UStaticMeshComponent* Part : TInlineComponentArray<UStaticMeshComponent*>(this))
    {
        if (Part->GetFName() == HullName && Part->GetStaticMesh())
        {
            WalkingHull = Part;
            break;
        }
    }
    static const FName GuardName(TEXT("PedestrianCollision"));
    for (UBoxComponent* Box : TInlineComponentArray<UBoxComponent*>(this))
    {
        if (Box->GetFName() != GuardName) continue;
        if (UStaticMeshComponent* Hull = WalkingHull.Get())
        {
            // Both are direct children of VehicleMesh. Keep the swept box conservative.
            const UBodySetup* Setup = Hull->GetBodySetup();
            const FBox Bounds = Setup ? Setup->AggGeom.CalcAABB(FTransform::Identity) : FBox(ForceInit);
            if (Bounds.IsValid)
            {
                Box->SetRelativeLocation(Bounds.GetCenter());
                Box->SetBoxExtent(Bounds.GetExtent(), false);
            }
            else
            {
                WalkingHull.Reset();
            }
        }
        ImpactGuard = Box;
        PreviousImpactTransform = Box->GetComponentTransform();
        PreviousImpactVelocity = GetMesh()->GetPhysicsLinearVelocity();
        break;
    }
}

void ASDBDrivableVehicle::CheckPedestrianImpacts(float DeltaSeconds)
{
    const UBoxComponent* Guard = ImpactGuard.Get();
    if (!Guard || !HasAuthority() || DeltaSeconds <= 0.0f) return;
    const USkeletalMeshComponent* Body = GetMesh();
    const FTransform Previous = PreviousImpactTransform;
    const FVector PreviousVelocity = PreviousImpactVelocity;
    const FTransform Current = Guard->GetComponentTransform();
    PreviousImpactTransform = Current;
    PreviousImpactVelocity = Body->GetPhysicsLinearVelocity();

    const FVector Travel = Current.GetLocation() - Previous.GetLocation();
    const double MaxSpeed = FMath::Max(PreviousVelocity.Size(), PreviousImpactVelocity.Size());
    // A teleport or editor placement must never become an impact along the skipped path.
    if (Travel.Size() > 100.0 + MaxSpeed * DeltaSeconds * 2.0) return;

    const double TurnDegrees = FMath::RadiansToDegrees(Previous.GetRotation().AngularDistance(Current.GetRotation()));
    if (MaxSpeed < MinimumVehicleApproach && TurnDegrees < 0.2) return;

    const int32 Segments = FMath::Clamp(FMath::CeilToInt(TurnDegrees / 5.0), 1, 8);
    const FVector Extent = Guard->GetScaledBoxExtent();
    const FCollisionShape Shape = FCollisionShape::MakeBox(Extent + FVector(ContactTolerance, ContactTolerance, 0.0));
    FCollisionQueryParams Query(SCENE_QUERY_STAT(VehiclePedestrianImpact), false, this);
    const FCollisionObjectQueryParams Objects(ECC_Pawn);
    TSet<APawn*> Processed;
    TArray<FHitResult> Hits;
    UStaticMeshComponent* Hull = WalkingHull.Get();
    for (int32 Index = 0; Index < Segments; ++Index)
    {
        const double StartAlpha = static_cast<double>(Index) / Segments;
        const double EndAlpha = static_cast<double>(Index + 1) / Segments;
        FTransform SegmentEnd;
        SegmentEnd.Blend(Previous, Current, EndAlpha);
        Hits.Reset();
        GetWorld()->SweepMultiByObjectType(Hits, Previous.GetLocation() + Travel * StartAlpha,
                                           SegmentEnd.GetLocation(), SegmentEnd.GetRotation(), Objects, Shape, Query);
        for (const FHitResult& Hit : Hits)
        {
            APawn* Victim = Cast<APawn>(Hit.GetActor());
            const UCapsuleComponent* Capsule = Cast<UCapsuleComponent>(Hit.GetComponent());
            if (!Victim || !Capsule || Processed.Contains(Victim) || Victim->GetAttachParentActor()) continue;
            const UMoverComponent* VictimMover = Victim->FindComponentByClass<UMoverComponent>();
            auto* Citizen = Cast<ASDBTrafficCitizen>(Victim);
            if (Citizen && (Citizen->IsDriving() || Citizen->IsDown() || Citizen->IsInImpact() ||
                Citizen->GetRootComponent() != Capsule)) continue;
            if (!Citizen && (!VictimMover || VictimMover->GetUpdatedComponent<UCapsuleComponent>() != Capsule)) continue;

            // Only test candidate capsules. Express their relative motion in the hull's
            // current world frame, including the turn between the two segment poses.
            if (Hull)
            {
                FTransform SegmentStart;
                SegmentStart.Blend(Previous, Current, StartAlpha);
                const FVector Center = Capsule->GetComponentLocation();
                const FVector From = Current.TransformPosition(SegmentStart.InverseTransformPosition(Center));
                const FVector To = Current.TransformPosition(SegmentEnd.InverseTransformPosition(Center));
                const FCollisionShape PawnShape = Capsule->GetCollisionShape(ContactTolerance);
                const FQuat Orientation = Current.GetRotation() * SegmentEnd.GetRotation().Inverse() * Capsule->GetComponentQuat();
                FHitResult HullHit;
                const bool bTouchesHull = From.Equals(To, KINDA_SMALL_NUMBER)
                    ? Hull->OverlapComponent(To, Orientation, PawnShape)
                    : Hull->SweepComponent(HullHit, From, To, Orientation, PawnShape);
                if (!bTouchesHull) continue;
            }

            FTransform ContactGuard = SegmentEnd;
            ContactGuard.SetLocation(Previous.GetLocation() + Travel * FMath::Lerp(StartAlpha, EndAlpha, static_cast<double>(Hit.Time)));
            const FVector Direction = GetImpactDirection(Hit, ContactGuard, Extent, Capsule->GetComponentLocation());
            const FVector Contact = Hit.bStartPenetrating
                ? Capsule->GetComponentLocation() - Direction * Capsule->GetScaledCapsuleRadius()
                : FVector(Hit.ImpactPoint);
            const FVector PointVelocity = Body->GetPhysicsLinearVelocityAtPoint(Contact);
            const double Approach = FMath::Max(FVector::DotProduct(PointVelocity, Direction),
                                               FVector::DotProduct(Travel / DeltaSeconds, Direction));
            const double Closing = Approach - FVector::DotProduct(Citizen ? Citizen->GetVelocity() : VictimMover->GetVelocity(), Direction);
            const double SpeedKmh = Closing * CmPerSecondToKmh;
            if (Approach < MinimumVehicleApproach || SpeedKmh < MinimumImpactSpeedKmh) continue;

            const double Mass = Body->GetMass();
            const double Impulse = ReducedMass(Mass > 0. ? Mass : ReferenceCarKg) * Closing * .01;
            constexpr double ImpulsePerKmh = ReducedMass(ReferenceCarKg) / 3.6;
            const double DamageFraction = FMath::Clamp((Impulse - MinimumImpactSpeedKmh * ImpulsePerKmh) /
                (FMath::Max(1., double(FullDamageImpactSpeedKmh - MinimumImpactSpeedKmh)) * ImpulsePerKmh), 0., 1.);
            const float Damage = FMath::Lerp(MinimumImpactDamage, FMath::Max(MinimumImpactDamage, MaximumImpactDamage),
                                             static_cast<float>(DamageFraction));
            // Keep part of the impulse for the physical contact that follows the sweep.
            const double LaunchSpeed = Impulse / PedestrianKg * 100. * .75;
            const FVector ApproachVelocity = Direction * FMath::Clamp(LaunchSpeed, 230., 1400.);
            const FVector TangentVelocity = FVector::VectorPlaneProject(PointVelocity, Direction).GetClampedToMaxSize2D(650.0);
            const FVector Launch = ApproachVelocity + FVector(TangentVelocity.X, TangentVelocity.Y, 0.0) * 0.3
                                   + FVector::UpVector * FMath::Lerp(125.0, 290.0, DamageFraction);
            if (Damage <= 0.0f) continue;
            Processed.Add(Victim);
            USDBVehicleImpactRecoveryComponent::ApplyImpact(*Victim, *this, Damage, Launch, Direction);
        }
    }
}
