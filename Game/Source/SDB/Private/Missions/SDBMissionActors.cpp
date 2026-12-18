#include "Missions/SDBMissionComponent.h"
#include "Animation/AnimSequence.h"
#include "Components/ChildActorComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDamageComponent.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Weapons/SDBWeaponActor.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#include "Weapons/SDBWeaponEffectsSubsystem.h"

namespace
{
FActorSpawnParameters MissionParams(UWorld* World)
{
    FActorSpawnParameters Params;
    Params.ObjectFlags |= RF_Transient;
    Params.OverrideLevel = World->PersistentLevel;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;
    return Params;
}

UChildActorComponent* PassengerProp(USkeletalMeshComponent& Body)
{
    for (USceneComponent* Child : Body.GetAttachChildren())
        if (auto* Prop = Cast<UChildActorComponent>(Child); Prop && Prop->GetChildActorClass() == ASDBWeaponActor::StaticClass())
            return Prop;
    return nullptr;
}

void ClearPassengerPose(USkeletalMeshComponent& Body, USDBMissionComponent& Mission)
{
    if (auto* Prop = PassengerProp(Body))
    {
        Prop->DestroyComponent();
        Body.RemoveTickPrerequisiteComponent(&Mission);
        Body.SetOverridePostProcessAnimBP(nullptr);
        if (auto* Vehicle = Cast<ASDBDrivableVehicle>(Body.GetOwner()->GetAttachParentActor()))
        {
            if (auto* Damage = Vehicle->FindComponentByClass<USDBVehicleDamageComponent>())
                Damage->SetPassengerWindowOpen(false);
            if (Vehicle->PassengerIdleAnimation) Body.PlayAnimation(Vehicle->PassengerIdleAnimation, true);
        }
    }
}

ASDBWeaponActor* PreparePassengerPose(USkeletalMeshComponent& Body, USDBMissionComponent& Mission,
        ASDBDrivableVehicle& Vehicle, const USDBWeaponComponent& Weapons, const USDBWeaponDefinition& Pistol)
{
    if (auto* Prop = PassengerProp(Body)) return Cast<ASDBWeaponActor>(Prop->GetChildActor());
    if (!Weapons.OverlayClass || !Body.DoesSocketExist(Pistol.HandBone)) return nullptr;
    auto* Prop = NewObject<UChildActorComponent>(Body.GetOwner(), NAME_None, RF_Transient);
    Prop->SetChildActorClass(ASDBWeaponActor::StaticClass());
    Prop->SetupAttachment(&Body, Pistol.HandBone);
    Prop->SetRelativeTransform(Pistol.GripTransform);
    Prop->RegisterComponent();
    auto* Model = Cast<ASDBWeaponActor>(Prop->GetChildActor());
    if (!Model)
    {
        Prop->DestroyComponent();
        return nullptr;
    }
    Model->Configure(&Pistol);
    Body.SetOverridePostProcessAnimBP(Weapons.OverlayClass);
    // Changing the override reinitializes the single-node player with the BP's standing idle.
    // Restore the fitted passenger base before evaluating the first upper-body frame.
    if (Vehicle.PassengerIdleAnimation) Body.PlayAnimation(Vehicle.PassengerIdleAnimation, true);
    Body.AddTickPrerequisiteComponent(&Mission);
    return Model;
}
}

AActor* USDBMissionComponent::SpawnPartner(const FTransform& Transform)
{
    UClass* Class = LoadClass<AActor>(nullptr, *Script.Partner);
    if (!Class) return nullptr;
    auto Params = MissionParams(GetWorld());
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    auto* Actor = GetWorld()->SpawnActor<AActor>(Class, Transform, Params);
    if (Actor) Actor->SetActorEnableCollision(false);
    return Actor;
}

bool USDBMissionComponent::PrepareCar(const FString& Key)
{
    if (Key == CarPoint && IsValid(Car) && !Car->IsDriveDisabled()) return true;
    UClass* Type = LoadClass<ASDBDrivableVehicle>(nullptr, *Script.Vehicle);
    if (!Type) return false;
    ASDBDrivableVehicle* Next = nullptr;
    for (double Offset : {0., 550., -550., 1100., -1100.})
    {
        FTransform Parking = Point(Key);
        Parking.AddToTranslation(Parking.GetRotation().GetForwardVector() * Offset);
        Next = GetWorld()->SpawnActor<ASDBDrivableVehicle>(Type, Parking, MissionParams(GetWorld()));
        if (Next) break;
    }
    if (!Next) return false;
    if (IsValid(Car)) FirstCar = Car;
    Car = Next;
    CarPoint = Key;
    Car->Park();
    return true;
}

void USDBMissionComponent::Follow(float Delta)
{
    auto* Body = Companion->FindComponentByClass<USkeletalMeshComponent>();
    if (!Body) return;
    using D = ESDBVehicleDriverState;
    const auto State = PC->VehicleDriver->State;
    const bool bDrives = Step().Action == ESDBMissionAction::Ride;
    // Wait outside during a solo transfer. Never place two bodies on the right.
    if (IsValid(Car) && PC->VehicleDriver->Vehicle.Get() == Car &&
        (bDrives || !PC->VehicleDriver->bPassengerSide) &&
        (State == D::Entering || State == D::Driving || State == D::Riding || State == D::Exiting))
    {
        const uint8 PhaseId = static_cast<uint8>(State);
        if (!bSeated)
        {
            Trail.Reset();
            if (!Companion->AttachToComponent(Car->GetMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale))
                return;
            Companion->SetActorRelativeTransform(Body->GetRelativeTransform().Inverse() *
                (bDrives ? Car->DriverAnimationOrigin : Car->PassengerAnimationOrigin));
            bSeated = true;
        }
        if (SeatPhase != PhaseId)
        {
            SeatPhase = PhaseId;
            if (!PC->VehicleDriver->IsSeated()) ClearPassengerPose(*Body, *this);
            UAnimSequence* Clip = bDrives ? Car->DriveAnimation.Get() : Car->PassengerIdleAnimation.Get();
            if (State == D::Entering)
                Clip = bDrives ? Car->EnterAnimation.Get() : Car->PassengerEnterAnimation.Get();
            if (State == D::Exiting)
                Clip = bDrives ? Car->ExitAnimation.Get() : Car->PassengerExitAnimation.Get();
            if (!Clip) Clip = Car->DriveAnimation;
            if (Clip)
            {
                Body->PlayAnimation(Clip, PC->VehicleDriver->IsSeated());
                Body->SetPlayRate(State == D::Entering ? 1.2f : 1.f);
            }
        }
        return;
    }
    if (bSeated)
    {
        ClearPassengerPose(*Body, *this);
        Companion->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
        if (IsValid(Car))
        {
            const FTransform Frame = Car->GetActorTransform();
            const FVector Door = bDrives ? Car->DriverDoor : Car->PassengerDoor;
            Companion->SetActorLocation(Frame.TransformPosition(Door));
            // The first follow target is across the cabin. Seed the trail around the nearer bumper.
            const FVector Other = bDrives ? Car->PassengerDoor : Car->DriverDoor;
            if (Door.Y * Other.Y < 0.)
            {
                // The skeletal chassis alone can be only a rig. Include the body and walking hull.
                const FBox Box = Car->CalculateComponentsBoundingBoxInLocalSpace();
                const double EndX = Door.X < Box.GetCenter().X ? Box.Min.X - 85. : Box.Max.X + 85.;
                Trail.Add(Frame.TransformPosition(FVector(EndX, Door.Y, Door.Z)));
                Trail.Add(Frame.TransformPosition(FVector(EndX, Other.Y, Door.Z)));
            }
        }
        if (Idle) Body->PlayAnimation(Idle, true);
        bSeated = bWalking = false;
        SeatPhase = 0;
    }

    // Retrace the player's actual turns through the narrow hall, without using a baked navmesh.
    const FVector Player = PC->GetPawn()->GetActorLocation() - FVector(0,0,88);
    const FVector From = Companion->GetActorLocation();
    const bool bFollow = Step().PartnerPoint.IsEmpty() && !IsScene() && State == D::OnFoot;
    if (bFollow && (Trail.IsEmpty() || FVector::DistSquared2D(Trail.Last(), Player) > FMath::Square(47.)))
    {
        Trail.Add(Player);
        if (Trail.Num() > 85) Trail.RemoveAt(0);
    }
    while (!Trail.IsEmpty() && FVector::DistSquared2D(Trail[0], From) < FMath::Square(23.)) Trail.RemoveAt(0);
    const bool bMove = bFollow && !Trail.IsEmpty() && FVector::Dist2D(From, Player) > 136.;
    if (bMove)
    {
        const FVector To = Trail[0] - From;
        FVector Position = From + To.GetSafeNormal() * FMath::Min(To.Size(), double(Delta) * 440.);
        FHitResult Hit;
        FCollisionQueryParams Query(SCENE_QUERY_STAT(MissionPartner), false, Companion);
        Query.AddIgnoredActor(PC->GetPawn());
        if (IsValid(Car)) Query.AddIgnoredActor(Car);
        if (GetWorld()->LineTraceSingleByChannel(Hit, Position + FVector(0,0,42), Position - FVector(0,0,110), ECC_WorldStatic, Query))
            Position.Z = Hit.ImpactPoint.Z;
        Companion->SetActorLocationAndRotation(Position, To.GetSafeNormal2D().Rotation());
    }
    else if (bFollow) Companion->SetActorRotation((Player-From).GetSafeNormal2D().Rotation());
    if (bWalking != bMove)
    {
        bWalking = bMove;
        if (auto* Clip = bMove ? Walk.Get() : Idle.Get()) Body->PlayAnimation(Clip, true);
    }
}

bool USDBMissionComponent::StartChase()
{
    RetryAt = Elapsed + .8;
    bChaseStarted = Chase.SpawnRival(*PC, Car->GetClass());
    if (bChaseStarted) NextBurst = Elapsed + .5;
    return bChaseStarted;
}

bool USDBMissionComponent::TickChase(float Delta)
{
    if (!bChaseStarted)
    {
        if (Elapsed > 14.) { Fail(TEXT("추격 차량이 진입하지 못했습니다")); return false; }
        if (Elapsed >= RetryAt) StartChase();
        return false;
    }
    auto* Rival = Chase.Car.Get();
    const FVector Position = Car->GetActorLocation();
    if (Driving())
    {
        if (FVector::Dist2D(Position, Point(Step().Point).GetLocation()) < Step().Radius) bPassedGoal = true;
        if (Car->GetVelocity().Size2D() > 150. || bPassedGoal) ChaseTime += Delta;
    }
    auto* Body = bSeated ? Companion->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
    if (!Rival || Rival->IsDriveDisabled())
    {
        if (Body) ClearPassengerPose(*Body, *this);
        return Driving() && bPassedGoal;
    }
    const FVector Target = Rival->GetActorLocation() + FVector(0,0,86);
    const double Distance = FVector::Dist2D(Position, Target);
    Chase.FollowRivalTarget(Position, GetWorld()->GetTimeSeconds(), Elapsed < SuppressedUntil ? 1050. : 2700.);
    const USDBWeaponDefinition* Pistol = nullptr;
    if (Body && Driving() && PC->Weapons)
    {
        for (const USDBWeaponDefinition* Definition : PC->Weapons->WeaponDefinitions)
            if (Definition && Definition->WeaponType == ESDBWeaponType::Pistol)
            {
                Pistol = Definition;
                break;
            }
    }
    auto* Model = Pistol ? PreparePassengerPose(*Body, *this, *Car, *PC->Weapons, *Pistol) : nullptr;
    auto* Overlay = Model ? Cast<USDBWeaponOverlayAnimInstance>(Body->GetPostProcessInstance()) : nullptr;
    constexpr double SupportDuration = .78;
    const bool bRaise = Distance < 9000. && (NextBurst - Elapsed <= .5 || Elapsed < SuppressedUntil);
    if (Driving() && bSeated && Elapsed >= NextBurst && Distance < 9000. && (!Overlay || Overlay->IsFirePoseReady()))
    {
        NextBurst = Elapsed + .38;
        const FVector Window = Car->GetActorTransform().TransformPosition(FVector(-45, 104, 117));
        FCollisionQueryParams Query(SCENE_QUERY_STAT(MissionSupport), false, Car);
        Query.AddIgnoredActor(Rival);
        Query.AddIgnoredActor(Companion);
        if (!GetWorld()->LineTraceTestByChannel(Window, Target, ECC_Visibility, Query))
        {
            // Authored support beat: hold back this mission's pursuer, never damage ambient traffic.
            if (auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>())
            {
                const FVector Origin = Model ? Model->GetMuzzleLocation() : Window;
                if (Model) Model->Flash();
                Effects->PlayGunshot(ESDBWeaponType::Pistol, Origin);
                Effects->PlayTracer(Origin, Target);
            }
            SuppressedUntil = Elapsed + SupportDuration;
            NextBurst = Elapsed + 2.15;
        }
    }
    if (Overlay)
    {
        const float Age = SuppressedUntil > 0. ? FMath::Max(0., Elapsed - SuppressedUntil + SupportDuration) : -1.;
        auto* Damage = Car->FindComponentByClass<USDBVehicleDamageComponent>();
        const FBox Opening = Damage ? Damage->SetPassengerWindowOpen(true) : FBox(ForceInit);
        const FVector Center = Opening.IsValid ? Opening.GetCenter() :
            Car->PassengerAnimationOrigin.GetLocation() + FVector(60., 28., 133.);
        Overlay->UpdateSeatedPassenger(Pistol->GripTransform, Car->GetActorTransform(), Center, Target, bRaise, Age, Delta);
    }
    return Driving() && bPassedGoal && ChaseTime >= Step().Duration;
}

void USDBMissionComponent::EndChase()
{
    if (IsValid(Companion))
        if (auto* Body = Companion->FindComponentByClass<USkeletalMeshComponent>())
            ClearPassengerPose(*Body, *this);
    if (Chase.Car.IsValid() || Chase.Driver.IsValid()) Chase.Retire();
    Chase = FSDBPolicePatrol();
    bChaseStarted = bPassedGoal = false;
}
