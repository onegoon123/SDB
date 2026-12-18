#include "SDBEnemyCover.h"

#include "AI/SDBEnemyComponent.h"
#include "SDBPawnNavigation.h"
#include "AI/SDBWantedComponent.h"
#include "AIController.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDamageComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"

namespace
{
bool IsCoverSurface(const AActor* Actor)
{
    return IsValid(Actor) && (!Actor->IsA<APawn>() || Actor->IsA<ASDBDrivableVehicle>()) &&
        Actor->GetVelocity().SizeSquared() < FMath::Square(15.);
}
}

bool USDBEnemyComponent::TryTakeCover(const APawn& Player, double Now, float Range)
{
    NextCoverScan = Now + .5;
    const FVector Origin = GetOwner()->GetActorLocation();
    const FVector ToTarget = LastSeenPosition - Origin;
    const double StandOff = IsRifleEnemy() ? 110. : 90.;
    constexpr double Depth = 480.;
    if (ToTarget.Size2D() < 280. || ToTarget.Size2D() > Range + Depth - StandOff ||
        !GetDefault<USDBWeaponOverlayAnimInstance>()->PistolCover) return false;

    const FVector Front = ToTarget.GetSafeNormal2D();
    const FVector Right = FVector::CrossProduct(FVector::UpVector, Front);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBFindCover), false, GetOwner());
    Query.AddIgnoredActor(&Player);
    const FVector Waist(0, 0, -22);
    // A thin box encloses all 53 waist rays, including the outermost ends.
    // Reject empty space in one query. A positive result still requires the
    // exact cover, floor, peek and movement tests below.
    if (bPolice && !GetWorld()->OverlapBlockingTestByChannel(Origin + Waist + Front * (Depth * .5),
        Front.Rotation().Quaternion(), ECC_Visibility,
        FCollisionShape::MakeBox(FVector(Depth * .5 + 1., 261., 2.)), Query)) return false;
    double Best = TNumericLimits<double>::Max();
    // Work outwards from the centre. Lateral distance alone bounds the
    // remaining candidates, so nearby cover keeps the scan inexpensive.
    for (int32 Index = 0; Index <= 52; ++Index)
    {
        const double Offset = ((Index + 1) / 2) * 10.;
        if (Offset * Offset >= Best) break;
        const FVector Start = Origin + Right * (Index % 2 ? Offset : -Offset) + Waist;
        FHitResult Hit;
        if (!GetWorld()->LineTraceSingleByChannel(Hit, Start, Start + Front * Depth, ECC_Visibility, Query) ||
            Hit.Distance < 55. || !IsCoverSurface(Hit.GetActor()) || FMath::Abs(Hit.ImpactNormal.Z) > .7) continue;
        const FVector Point = Hit.ImpactPoint - Waist - Front * StandOff;
        const double Cost = FVector::DistSquared2D(Point, Origin);
        const FVector Delta = LastSeenPosition - Point;
        if (Cost >= Best || Delta.Size2D() < 235. || Delta.Size() > Range) continue;
        const FVector Facing = Delta.GetSafeNormal2D();
        const FVector Side = FVector::CrossProduct(FVector::UpVector, Facing);
        const auto Block = USDBVehicleDamageComponent::TraceWeapon(this, Point + Waist, LastSeenAimPoint, GetOwner(), &Player);
        if (Block.GetActor() != Hit.GetActor() || Block.Distance > 155.) continue;
        const FVector Eye = Point + FVector(0, 0, 48);
        const bool bLow = !USDBVehicleDamageComponent::TraceWeapon(this, Eye, LastSeenAimPoint, GetOwner(), &Player).bBlockingHit;
        // The capture steps out to the character's right. Reject the opposite edge.
        if (!bLow && (USDBVehicleDamageComponent::TraceWeapon(this, Eye + Side * 32., LastSeenAimPoint,
            GetOwner(), &Player).bBlockingHit || USDBVehicleDamageComponent::TraceWeapon(this,
            Eye + Side * 12., LastSeenAimPoint, GetOwner(), &Player).GetActor() != Hit.GetActor())) continue;
        FHitResult Floor;
        if (!GetWorld()->LineTraceSingleByChannel(Floor, Point, Point - FVector(0, 0, 112), ECC_Pawn, Query) ||
            Floor.ImpactNormal.Z < .8 || Floor.Distance < 75.) continue;
        if (GetWorld()->SweepTestByChannel(Origin, Point, FQuat::Identity, ECC_Pawn,
            FCollisionShape::MakeCapsule(33.f, 70.f), Query)) continue;
        if (!bLow && GetWorld()->SweepTestByChannel(Point, Point + Side * 52., FQuat::Identity,
            ECC_Pawn, FCollisionShape::MakeCapsule(22.f, 70.f), Query)) continue;
        Best = Cost;
        CoverGoal = Point;
        CoverActor = Hit.GetActor();
        bLowCover = bLow;
    }
    if (!CoverActor.IsValid()) return false;
    AI->StopMovement();
    ClearAttackFocus();
    DirectVelocity = FVector::ZeroVector;
    if (Best > FMath::Square(9.) && !SDBPawnNavigation::RequestMove(*AI, CoverGoal, 6.f))
    {
        // Streamed patrols can use the checked short segment without Recast.
        if (!bPolice && !bGang)
        {
            CoverActor.Reset();
            return false;
        }
        DirectVelocity = (CoverGoal - Origin).GetSafeNormal2D() * 210.;
    }
    CoverStarted = Now;
    State = ESDBEnemyState::TakingCover;
    return true;
}

void USDBEnemyComponent::LeaveCover()
{
    if (State != ESDBEnemyState::TakingCover && State != ESDBEnemyState::InCover) return;
    CoverActor.Reset();
    BurstShotsRemaining = 0;
    DirectVelocity = FVector::ZeroVector;
    AI->StopMovement();
    ClearAttackFocus();
    NextMoveAt = 0.;
    NextCoverScan = GetWorld()->GetTimeSeconds() + .6;
    State = ESDBEnemyState::Idle;
}

bool USDBEnemyComponent::UpdateCover(APawn& Player, double Now, float Range, int32 ShotsPerAttack)
{
    if (!IsCoverSurface(CoverActor.Get()) || !CanUseRangedWeapon()) return false;
    const bool bRifle = IsRifleEnemy();
    const bool bReloading = bRifle && RangedWeapon->WeaponState == ESDBWeaponState::Reloading;
    const bool bDrawing = State == ESDBEnemyState::TakingCover &&
        RangedWeapon->WeaponState == ESDBWeaponState::Equipping;
    if (!bDrawing && !bReloading && RangedWeapon->WeaponState != ESDBWeaponState::Ready) return false;
    const FVector Position = GetOwner()->GetActorLocation();
    const FVector ToGoal = CoverGoal - Position;
    if (State == ESDBEnemyState::TakingCover)
    {
        if (Now - CoverStarted > 3.6) return false;
        if (ToGoal.Size2D() > (DirectVelocity.IsNearlyZero() ? 10. : 18.))
        {
            if (!DirectVelocity.IsNearlyZero()) DirectVelocity = ToGoal.GetSafeNormal2D() * 210.;
            return true;
        }
        AI->StopMovement();
        DirectVelocity = FVector::ZeroVector;
        if (bDrawing) return true;
        State = ESDBEnemyState::InCover;
        CoverStarted = NextCoverAttack = Now;
        AimAtLocation(LastSeenAimPoint);
    }
    // Leave after a missed firing window instead of looping indefinitely if
    // another animation or an invalid attachment prevents a shot.
    if (ToGoal.Size2D() > 42. || Now > NextCoverAttack + 4.) return false;
    const auto Block = USDBVehicleDamageComponent::TraceWeapon(this, Position + FVector(0, 0, -22),
        LastSeenAimPoint, GetOwner(), &Player);
    if (Block.GetActor() != CoverActor.Get() || Block.Distance > 160. || Block.Distance < 46.) return false;

    const FSDBCoverSample Sample(bLowCover, CoverElapsed(Now), bRifle);
    if (bReloading || RangedWeapon->GetAmmo() <= 0)
    {
        if (!bRifle) return false;
        // Finish the step back before starting the reload. Hold the concealed
        // lower body until the weapon is ready for a new cycle.
        if (!bReloading && !Sample.bAtRest) return true;
        if (!bReloading) RangedWeapon->Reload();
        CoverStarted = NextCoverAttack = Now;
        return RangedWeapon->WeaponState == ESDBWeaponState::Reloading;
    }

    // While concealed, keep the last observation. Reacquire only through the
    // animated head position, and check the actual wrist attachment separately.
    if (!Sample.bExposed)
    {
        // Each peek gets a fresh budget. Never carry an unfinished burst into the next one.
        BurstShotsRemaining = ShotsPerAttack;
        return true;
    }
    const auto* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*GetOwner());
    if (!Mesh) return false;
    const FRangedExposure Sight = SampleRangedExposure(Player, Mesh->GetSocketLocation(TEXT("head")), true);
    if (Sight.Fraction <= 0.) return Now - CoverStarted < 1.65;
    const double Distance = FVector::Dist(Position, Player.GetActorLocation());
    if (Distance > Range || Distance < 210.) return false;
    LastSeenAt = Now;
    LastSeenPosition = Player.GetActorLocation();
    LastSeenAimPoint = Sight.AimPoint;
    bool bAimOnly = false;
    if (auto* PC = Cast<ASDBPlayerController>(Player.GetController()); bPolice && PC && PC->Wanted)
    {
        PC->Wanted->Sighted(Player);
        bAimOnly = BurstShotsRemaining <= 0 || Now < NextCoverAttack || !PC->Wanted->CanFirePoliceShot(Now);
    }
    const auto Muzzle = RangedWeapon->GetAIMuzzleLocation();
    const auto Shot = SampleRangedExposure(Player, Muzzle, bAimOnly);
    if (Shot.Fraction <= 0. || USDBVehicleDamageComponent::TraceWeapon(this,
        Mesh->GetSocketLocation(TEXT("spine_03")), Muzzle, GetOwner(), &Player).bBlockingHit) return false;
    AimAtLocation(Shot.AimPoint);
    if (!bAimOnly) AimErrorRadius = GetRangedAimError(Player, Shot);
    if (BurstShotsRemaining > 0 && Now >= NextCoverAttack)
    {
        RangedWeapon->SetAITarget(&Player, Shot.AimPoint);
        if (FireRangedShot(Player, Now))
        {
            --BurstShotsRemaining;
            NextCoverAttack = Now + RangedWeapon->GetDefinition()->FireInterval;
        }
        AimAtLocation(Shot.AimPoint);
    }
    return true;
}
