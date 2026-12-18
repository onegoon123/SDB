#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Missions/SDBMissionComponent.h"
#include "Vehicles/SDBVehiclePose.h"
#include "UObject/ConstructorHelpers.h"

#include "Animation/AnimSequence.h"
#include "AI/SDBWantedComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "ChaosVehicleMovementComponent.h"
#include "Combat/SDBHealthComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "InputCoreTypes.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "World/SDBTrafficCitizen.h"
#include "Weapons/SDBWeaponComponent.h"

namespace
{
constexpr float EnterRange = 185.0f;
constexpr float JumpExitSideSpeed = 300.0f;
constexpr float JumpExitUpSpeed = 125.0f;
constexpr float ReverseHoldSeconds = 0.35f;
constexpr float StopSpeed = 10.0f; // cm/s, the Chaos automatic stop threshold
constexpr float ReverseCoastBrake = 0.32f;
constexpr float PedalDeadZone = 0.04f;

bool HasClearApproach(const ASDBDrivableVehicle& Car, const UCapsuleComponent& Capsule, const FVector& Door)
{
    FCollisionQueryParams Approach(SCENE_QUERY_STAT(VehicleEntry), false, Capsule.GetOwner());
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule.GetScaledCapsuleRadius() - 2.0f,
                                                               Capsule.GetScaledCapsuleHalfHeight() - 2.0f);
    return !Car.GetWorld()->SweepTestByChannel(Capsule.GetComponentLocation(), Door, FQuat::Identity,
        Capsule.GetCollisionObjectType(), Shape, Approach, FCollisionResponseParams(Capsule.GetCollisionResponseToChannels()));
}

FTransform AlignHip(const FTransform& Frame, UAnimSequence& Clip, float Time, const FVector& Target)
{
    FTransform Result = Frame;
    Result.SetLocation(Target - Frame.TransformVector(SDBVehiclePose::GetBonePosition(Clip, TEXT("pelvis"), Time)));
    return Result;
}

FTransform MatchSeat(const FTransform& Seat, UAnimSequence& Idle, UAnimSequence& Clip, float Time)
{
    return AlignHip(Seat, Clip, Time, Seat.TransformPosition(SDBVehiclePose::GetBonePosition(Idle, TEXT("pelvis"), 0.f)));
}

bool IsDeadRider(const FSDBVehicleRider& Rider)
{
    const APawn* Pawn = Rider.Pawn.Get();
    const USDBHealthComponent* Health = Pawn ? Pawn->FindComponentByClass<USDBHealthComponent>() : nullptr;
    return Health && !Health->IsAlive();
}
}

USDBVehicleDriverComponent::USDBVehicleDriverComponent()
{
    const auto SharedClip = [](const TCHAR* Name)
    {
        const FString Path = FString::Printf(TEXT("/Game/Vehicles/Shared/Animations/SDB_AS_%s.SDB_AS_%s"), Name, Name);
        return ConstructorHelpers::FObjectFinder<UAnimSequence>(*Path).Object.Get();
    };
    SeatSwitch = SharedClip(TEXT("Switch_Passenger_To_Driver"));
    CrossCabin = SharedClip(TEXT("Switch_Driver_To_Passenger"));
    JackDriver = SharedClip(TEXT("Jack_Vehicle_Attacker"));
    JackDriverVictim = SharedClip(TEXT("Jack_Vehicle_Victim"));
    JackPassenger = SharedClip(TEXT("Jack_Vehicle_Passenger_Attacker"));
    JackPassengerVictim = SharedClip(TEXT("Jack_Vehicle_Passenger_Victim"));
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

bool USDBVehicleDriverComponent::IsRecovering() const
{
    return State == ESDBVehicleDriverState::Ragdoll || State == ESDBVehicleDriverState::GettingUp;
}

void USDBVehicleDriverComponent::Interact()
{
    ASDBPlayerController* Controller = CastChecked<ASDBPlayerController>(GetOwner());
    if (Controller->IsDefeated()) return;

    if (State == ESDBVehicleDriverState::OnFoot)
        TryEnter(*Controller);
    else if (IsSeated())
        TryExit();
}

ASDBDrivableVehicle* USDBVehicleDriverComponent::FindBoardableVehicle(APawn& Pawn, bool& bPassengerDoor) const
{
    if (State != ESDBVehicleDriverState::OnFoot) return nullptr;
    const UCapsuleComponent* Capsule = FSDBVehicleRider::FindBoardingCapsule(Pawn);
    if (!Capsule) return nullptr;

    const auto* Mission = CastChecked<ASDBPlayerController>(GetOwner())->Mission.Get();
    const FVector PawnLocation = Pawn.GetActorLocation();
    ASDBDrivableVehicle* Candidate = nullptr;
    double Closest = FMath::Square(EnterRange);
    for (TActorIterator<ASDBDrivableVehicle> Car(GetWorld()); Car; ++Car)
    {
        if (Car->ActorHasTag(TEXT("SDB.Rescue")) || Car->ActorHasTag(TEXT("SDB.Gang.Vehicle"))) continue;
        if (Car->ActorHasTag(TEXT("SDB.Police.Patrol")) &&
            !CastChecked<ASDBPlayerController>(GetOwner())->Wanted->AvailablePatrol(**Car)) continue;
        const auto DistanceTo = [&](const FVector& Offset)
        {
            return FVector::DistSquared2D(PawnLocation, Car->GetActorTransform().TransformPosition(Offset));
        };
        const bool bRide = Mission && Mission->RequiresPassengerSeat(**Car);
        if ((bRide || DistanceTo(Car->DriverDoor) >= Closest) && DistanceTo(Car->PassengerDoor) >= Closest) continue;
        TArray<AActor*> AttachedActors;
        Car->GetAttachedActors(AttachedActors);
        const auto* Occupant = AttachedActors.Num() == 1 ? Cast<ASDBTrafficCitizen>(AttachedActors[0]) : nullptr;
        if (!AttachedActors.IsEmpty() && (bRide || !Occupant || (!Occupant->IsDriving() && !Occupant->CanRemoveBody()))) continue;
        if (Car->IsDriveDisabled() || !Car->IsStopped() ||
            !FSDBVehicleRider::CanPlaySeatClips(Pawn, Car->EnterAnimation, Car->DriveAnimation, Car->ExitAnimation))
            continue;

        for (bool bRight : {false, true})
        {
            if (!bRight && bRide) continue;
            const FVector& Offset = bRight ? Car->PassengerDoor : Car->DriverDoor;
            if (DistanceTo(Offset) >= Closest) continue;
            if (bRight && (!FSDBVehicleRider::CanPlaySeatClips(Pawn, Car->PassengerEnterAnimation,
                Car->PassengerIdleAnimation, Car->PassengerExitAnimation) ||
                (!bRide && (!SeatSwitch || SeatSwitch->GetSkeleton() != Car->DriveAnimation->GetSkeleton())))) continue;
            FVector Door;
            if (!FindDoorFloor(**Car, *Capsule, Offset, Door)) continue;
            const double Distance = FVector::DistSquared(PawnLocation, Door);
            if (Distance >= Closest || !HasClearApproach(**Car, *Capsule, Door)) continue;
            if (Occupant)
            {
                FVector Exit;
                if (!Occupant->FindStepOut(**Car, bRight, Exit) ||
                    (Occupant->IsDriving() && !FSDBVehicleRider::CanPlaySeatClips(Pawn, bRight ? JackPassenger : JackDriver,
                        bRight ? JackPassengerVictim : JackDriverVictim, bRight ? CrossCabin : Car->DriveAnimation)))
                    continue;
            }
            Candidate = *Car;
            bPassengerDoor = bRight;
            Closest = Distance;
        }
    }
    return Candidate;
}

void USDBVehicleDriverComponent::TryEnter(ASDBPlayerController& Controller)
{
    APawn* Pawn = Controller.GetPawn();
    bool bRight = false;
    ASDBDrivableVehicle* Candidate = Pawn ? FindBoardableVehicle(*Pawn, bRight) : nullptr;
    if (!Candidate) return;
    TArray<AActor*> Passengers;
    Candidate->GetAttachedActors(Passengers);
    auto* Occupant = Passengers.Num()==1 ? Cast<ASDBTrafficCitizen>(Passengers[0]) : nullptr;
    FTransform Origin = bRight ? Candidate->PassengerAnimationOrigin : Candidate->DriverAnimationOrigin;
    UAnimSequence* Enter = bRight ? Candidate->PassengerEnterAnimation.Get() : Candidate->EnterAnimation.Get();
    auto* Body = Occupant && Occupant->CanRemoveBody() ? Occupant : nullptr;
    if (Body)
    {
        if (!Body->FindStepOut(*Candidate, bRight, LastSafeExit)) return;
        Occupant = nullptr;
    }
    else if (!Passengers.IsEmpty())
    {
        if (!Occupant || !Occupant->FindStepOut(*Candidate, bRight, LastSafeExit)) return;
        Enter = bRight ? JackPassenger.Get() : JackDriver.Get();
        auto& Victim = *(bRight ? JackPassengerVictim : JackDriverVictim);
        auto& Idle = *(bRight ? Candidate->PassengerIdleAnimation : Candidate->DriveAnimation);
        const FVector Door = bRight ? Candidate->PassengerDoor : Candidate->DriverDoor;
        const FVector Landing = Candidate->GetActorTransform().InverseTransformPosition(LastSafeExit);
        JackOutside = AlignHip(Origin, *Enter, 0.f, Door + FVector(0, 0, 97));
        JackInside = MatchSeat(Origin, Idle, *Enter, Enter->GetPlayLength());
        VictimInside = MatchSeat(Origin, Idle, Victim, 0.f);
        VictimOutside = AlignHip(Origin, Victim, Victim.GetPlayLength(), Landing + FVector(0, 0, 6));
        if (bRight)
        {
            CrossStart = MatchSeat(Candidate->DriverAnimationOrigin, *Candidate->DriveAnimation, *CrossCabin, 0.f);
            CrossEnd = MatchSeat(Origin, Idle, *CrossCabin, CrossCabin->GetPlayLength());
        }
        Origin = JackOutside;
    }
    // Only claim the vehicle once the player's Mover has successfully entered its seat mode.
    if (!Driver.Board(*Pawn, *Candidate->GetMesh(), Origin, *Enter)) return;
    if (auto* Patrol = Controller.Wanted->AvailablePatrol(*Candidate)) Patrol->ReleaseCar();
    if (Body) Body->RemoveBody(LastSafeExit);
    bPassengerSide = bRight;
    bRideWithPartner = bRight && Controller.Mission && Controller.Mission->RequiresPassengerSeat(*Candidate);
    if (Candidate->ActorHasTag(TEXT("SDB.Hanbit.TrafficCar")))
    {
        Candidate->SetTrafficInterval(0.f);
        Candidate->Tags.Remove(TEXT("SDB.Hanbit.TrafficCar"));
        Candidate->Tags.AddUnique(TEXT("SDB.Hanbit.Claimed"));
    }
    if (Candidate->Tags.Remove(TEXT("SDB.Hanbit.Parked")))
    {
        Candidate->GetMesh()->SetCullDistance(0.f);
        Candidate->Tags.AddUnique(TEXT("SDB.Hanbit.Claimed"));
    }
    Candidate->Tags.Remove(TEXT("SDB.Accident"));
    Vehicle = Candidate;
    DisplacedDriver = Occupant;
    ReverseHoldRemaining = 0.0f;
    UChaosVehicleMovementComponent* Movement = Candidate->GetVehicleMovementComponent();
    OriginalBrakeRiseRate = Movement->BrakeInputRate.RiseRate;
    OriginalThrottleFallRate = Movement->ThrottleInputRate.FallRate;
    Movement->BrakeInputRate.RiseRate = FMath::Max(OriginalBrakeRiseRate, 10.0f);
    Movement->ThrottleInputRate.FallRate = FMath::Max(OriginalThrottleFallRate, 16.0f);
    Controller.SetIgnoreMoveInput(true);
    Controller.Weapons->SetVehicleInputSuspended(true);
    Candidate->Park();
    LastCameraControlRotation = Controller.GetControlRotation();
    const FRotator View = Controller.PlayerCameraManager ? Controller.PlayerCameraManager->GetCameraRotation()
                                                        : LastCameraControlRotation;
    CameraYaw = FRotator::NormalizeAxis(View.Yaw - Candidate->GetActorRotation().Yaw);
    CameraPitch = FMath::Clamp(View.Pitch, -55.0, 5.0);
    Candidate->AimCamera(CameraYaw, CameraPitch);
    Controller.SetViewTargetWithBlend(Candidate, 0.35f);
    State = Occupant ? ESDBVehicleDriverState::Carjacking : ESDBVehicleDriverState::Entering;
    if (Occupant) UpdateCarjack(*Candidate);
    SetComponentTickEnabled(true);
}

bool USDBVehicleDriverComponent::FindDoorFloor(const ASDBDrivableVehicle& Car, const UCapsuleComponent& Capsule,
                                               const FVector& DoorOffset, FVector& OutLocation)
{
    const FVector Door = Car.GetActorTransform().TransformPosition(DoorOffset);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(VehicleExit), false, Capsule.GetOwner());
    Query.AddIgnoredActor(&Car);
    FHitResult Floor;
    if (!Car.GetWorld()->LineTraceSingleByChannel(Floor, Door + FVector(0, 0, 100), Door - FVector(0, 0, 110),
                                               ECC_Visibility, Query) || Floor.ImpactNormal.Z < 0.7)
        return false;

    const float HalfHeight = Capsule.GetScaledCapsuleHalfHeight();
    OutLocation = Floor.ImpactPoint + FVector(0, 0, HalfHeight + 3.0f);
    Query.ClearIgnoredSourceObjects();
    Query.AddIgnoredActor(Capsule.GetOwner());
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule.GetScaledCapsuleRadius(), HalfHeight);
    return !Car.GetWorld()->OverlapBlockingTestByChannel(OutLocation, FQuat::Identity, Capsule.GetCollisionObjectType(), Shape,
        Query, FCollisionResponseParams(Capsule.GetCollisionResponseToChannels()));
}

bool USDBVehicleDriverComponent::FindExit(const ASDBDrivableVehicle& Car, const FVector& DoorOffset,
                                          FTransform& OutTransform) const
{
    const UCapsuleComponent* Capsule = Driver.GetCapsule();
    FVector Exit;
    if (!Capsule || !FindDoorFloor(Car, *Capsule, DoorOffset, Exit)) return false;
    OutTransform = FTransform(FRotator(0, Car.GetActorRotation().Yaw, 0), Exit);
    return true;
}

bool USDBVehicleDriverComponent::FindAlternateExit(const ASDBDrivableVehicle& Car, FTransform& OutTransform) const
{
    const UCapsuleComponent* Capsule = Driver.GetCapsule();
    const APawn* Pawn = Driver.Pawn.Get();
    if (!Capsule || !Pawn) return false;

    FCollisionQueryParams Query(SCENE_QUERY_STAT(AlternateVehicleExit), false, Pawn);
    Query.AddIgnoredActor(&Car);
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius() - 2.0f,
                                                               Capsule->GetScaledCapsuleHalfHeight() - 2.0f);
    const FCollisionResponseParams Response(Capsule->GetCollisionResponseToChannels());
    for (const FVector& Door : {bPassengerSide ? Car.PassengerDoor : Car.DriverDoor,
                                bPassengerSide ? Car.DriverDoor : Car.PassengerDoor})
    {
        for (const double Along : {0.0, 95.0, -95.0, 180.0, -180.0})
        {
            FTransform Exit;
            if (!FindExit(Car, Door + FVector(Along, 0.0, 0.0), Exit)) continue;
            const FVector Destination = Exit.GetLocation();
            FVector Start = Pawn->GetActorLocation();
            Start.Z = Destination.Z;
            if (GetWorld()->SweepTestByChannel(Start, Destination, FQuat::Identity, Capsule->GetCollisionObjectType(),
                                               Shape, Query, Response)) continue;
            OutTransform = Exit;
            return true;
        }
    }
    return false;
}

bool USDBVehicleDriverComponent::ShouldShowBlockedExit() const
{
    return IsSeated() && BlockedExitUntil > GetWorld()->GetTimeSeconds();
}

void USDBVehicleDriverComponent::TryExit()
{
    ASDBDrivableVehicle* Car = Vehicle.Get();
    if (!Car) return;
    USDBWeaponComponent* Weapons = CastChecked<ASDBPlayerController>(GetOwner())->Weapons;
    BlockedExitUntil = 0.0;
    FTransform Exit;
    // The jump clip exits on the left. A passenger waits for the driver to stop.
    if (bPassengerSide && !Car->IsStopped()) return;
    if (!Car->CanWalkOut())
    {
        if (!Car->JumpExitAnimation || !FindJumpExit(*Car, Exit) ||
            Car->JumpExitAnimation->GetSkeleton() != Car->DriveAnimation->GetSkeleton())
        {
            if (Car->IsDriveDisabled()) BlockedExitUntil = GetWorld()->GetTimeSeconds() + 2.0;
            return;
        }

        State = ESDBVehicleDriverState::JumpingOut;
        Weapons->SetDrivingVehicle(nullptr);
        Car->Drive(0.0f, 0.0f, 0.0f, false);
        Driver.Play(*Car->JumpExitAnimation, false, GetWorld()->GetTimeSeconds());
        return;
    }

    bAlternateExitRequested = false;
    if (!FindExit(*Car, bPassengerSide ? Car->PassengerDoor : Car->DriverDoor, Exit))
    {
        if (Car->IsDriveDisabled() || bPassengerSide)
        {
            bAlternateExitRequested = FindAlternateExit(*Car, Exit);
            if (bAlternateExitRequested)
            {
                State = ESDBVehicleDriverState::Exiting;
                Weapons->SetDrivingVehicle(nullptr);
                Car->BrakeForExit(true);
            }
            else
                BlockedExitUntil = GetWorld()->GetTimeSeconds() + 2.0;
        }
        return;
    }

    const double Now = GetWorld()->GetTimeSeconds();
    State = ESDBVehicleDriverState::Exiting;
    Weapons->SetDrivingVehicle(nullptr);
    Car->BrakeForExit();
    Driver.Play(*(bPassengerSide ? Car->PassengerExitAnimation : Car->ExitAnimation), false, Now);
}

bool USDBVehicleDriverComponent::FindJumpExit(const ASDBDrivableVehicle& Car, FTransform& OutTransform) const
{
    const UCapsuleComponent* Capsule = Driver.GetCapsule();
    if (!Capsule) return false;

    const FTransform CarTransform = Car.GetActorTransform();
    const FVector LandingSide = CarTransform.TransformPosition(Car.JumpExitLaunchOffset);
    const FVector Outward = (CarTransform.GetUnitAxis(EAxis::Y) * -1.0).GetSafeNormal2D();
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius(),
                                                               Capsule->GetScaledCapsuleHalfHeight());
    const ECollisionChannel Channel = Capsule->GetCollisionObjectType();
    const FCollisionResponseParams Response(Capsule->GetCollisionResponseToChannels());
    FCollisionQueryParams Query(SCENE_QUERY_STAT(VehicleJumpExit), false, Capsule->GetOwner());
    if (GetWorld()->OverlapBlockingTestByChannel(LandingSide, FQuat::Identity, Channel, Shape, Query, Response))
        return false;

    // The authored pose passes through the open doorway. Check the surroundings as the capsule clears it.
    Query.AddIgnoredActor(&Car);
    const FVector Doorway = LandingSide - Outward * (Capsule->GetScaledCapsuleRadius() * 2.0f);
    if (GetWorld()->SweepTestByChannel(Doorway, LandingSide, FQuat::Identity, Channel, Shape, Query, Response))
        return false;

    OutTransform = FTransform(Outward.Rotation(), LandingSide);
    return true;
}

bool USDBVehicleDriverComponent::ReleaseDeadDriver(const ASDBDrivableVehicle& Car)
{
    if (!IsInVehicle() || !IsDeadRider(Driver)) return false;

    APawn* Pawn = Driver.Pawn.Get();
    if (auto* Health = Pawn->FindComponentByClass<USDBHealthComponent>(); Health && Health->IsSeatedDeath())
        return true; // Keep the final pose until the player's restart.
    FTransform Exit;
    const bool bSafe = Car.IsStopped() && FindAlternateExit(Car, Exit);
    Driver.Restore(bSafe ? Exit : Pawn->GetActorTransform());
    if (!bSafe) Pawn->SetActorEnableCollision(false);
    LeaveVehicle(Pawn, ESDBVehicleDriverState::OnFoot);
    return true;
}

void USDBVehicleDriverComponent::TickComponent(float DeltaTime, ELevelTick TickType,
                                                FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    ASDBPlayerController* Controller = CastChecked<ASDBPlayerController>(GetOwner());
    const double Now = GetWorld()->GetTimeSeconds();
    if (State == ESDBVehicleDriverState::OnFoot) return;
    if (const ASDBDrivableVehicle* Car = Vehicle.Get(); Car && ReleaseDeadDriver(*Car)) return;
    if (IsRecovering())
    {
        if (!Driver.IsValid() || Driver.Pawn.Get() != Controller->GetPawn())
        {
            ReleaseDriver();
            return;
        }
        if (IsDeadRider(Driver))
        {
            if (State == ESDBVehicleDriverState::GettingUp)
            {
                Driver.Restore(Driver.GetRecoveryTransform());
                FinishDriverExit();
            }
            return;
        }
        if (State == ESDBVehicleDriverState::Ragdoll)
        {
            if (Driver.TryBeginGetUp(Now)) State = ESDBVehicleDriverState::GettingUp;
        }
        else if (Driver.TickGetUp(Now))
        {
            const FTransform Recovery = Driver.GetRecoveryTransform();
            Driver.Restore(Recovery);
            FinishDriverExit();
        }
        return;
    }

    ASDBDrivableVehicle* Car = Vehicle.Get();
    if (!Car || !Driver.IsValid() || Driver.Pawn.Get() != Controller->GetPawn())
    {
        ReleaseDriver();
        return;
    }

    const FRotator ControlRotation = Controller->GetControlRotation();
    const FRotator CameraDelta = (ControlRotation - LastCameraControlRotation).GetNormalized();
    LastCameraControlRotation = ControlRotation;
    CameraYaw = FRotator::NormalizeAxis(CameraYaw + CameraDelta.Yaw);
    CameraPitch = FMath::Clamp(CameraPitch + CameraDelta.Pitch, -55.0, 5.0);
    Controller->Weapons->SetDrivingVehicle(IsSeated() ? Car : nullptr, State == ESDBVehicleDriverState::Riding);
    Car->AimCamera(CameraYaw, CameraPitch);

    if (State == ESDBVehicleDriverState::JumpingOut)
    {
        if (Driver.GetAnimationTime(Now) >= Car->JumpExitReleaseTime || !Driver.IsAnimating(Now))
        {
            FTransform Exit;
            if (FindJumpExit(*Car, Exit))
            {
                const FVector CarVelocity = Car->GetMesh()->GetPhysicsLinearVelocityAtPoint(Exit.GetLocation());
                const FVector LaunchVelocity = CarVelocity
                    + Exit.GetUnitAxis(EAxis::X) * JumpExitSideSpeed + FVector::UpVector * JumpExitUpSpeed;
                if (Driver.BeginRagdoll(*this, Exit, LaunchVelocity, Car->JumpExitReleaseTime,
                                         Car->FaceDownGetUp, Car->FaceUpGetUp, Now))
                    LeaveVehicle(Driver.Pawn.Get(), ESDBVehicleDriverState::Ragdoll);
                else
                    RestoreDriver(Exit, LaunchVelocity);
                return;
            }

            State = ESDBVehicleDriverState::Driving;
            Driver.Play(*Car->DriveAnimation, true, Now);
        }
        else
        {
            Car->Drive(0.0f, 0.0f, 0.0f, false);
            return;
        }
    }

    if (State == ESDBVehicleDriverState::Exiting)
    {
        const bool bExitAnimationFinished = bAlternateExitRequested || !Driver.IsAnimating(Now);
        if (!Car->BrakeForExit(bExitAnimationFinished) || !bExitAnimationFinished) return;

        FTransform DriverExit;
        if (!bAlternateExitRequested && FindExit(*Car, bPassengerSide ? Car->PassengerDoor : Car->DriverDoor, DriverExit))
        {
            APawn* Pawn = Driver.Pawn.Get();
            Driver.WalkOut(DriverExit, Controller->Weapons->OverlayClass);
            LeaveVehicle(Pawn, ESDBVehicleDriverState::OnFoot);
            return;
        }

        bAlternateExitRequested = false;
        if ((Car->IsDriveDisabled() || bPassengerSide) && FindAlternateExit(*Car, DriverExit))
        {
            RestoreDriver(DriverExit);
            return;
        }
        if (Car->IsDriveDisabled() || bPassengerSide) BlockedExitUntil = Now + 2.0;
        State = bPassengerSide ? ESDBVehicleDriverState::Riding : ESDBVehicleDriverState::Driving;
        Driver.Play(*(bPassengerSide ? Car->PassengerIdleAnimation : Car->DriveAnimation), true, Now);
    }

    if (State == ESDBVehicleDriverState::Carjacking)
    {
        UpdateCarjack(*Car);
        if (Driver.IsAnimating(Now)) return;
        FinishCarjack();
        Driver.SetSeatOrigin(*Car->GetMesh(), bPassengerSide ? Car->PassengerAnimationOrigin : Car->DriverAnimationOrigin);
        State = ESDBVehicleDriverState::Entering;
    }
    if (State == ESDBVehicleDriverState::Entering && !Driver.IsAnimating(Now))
    {
        if (bPassengerSide && !bRideWithPartner)
            BeginSeatSwitch(*Car, Now);
        else
        {
            State = bPassengerSide ? ESDBVehicleDriverState::Riding : ESDBVehicleDriverState::Driving;
            Driver.Play(*(bPassengerSide ? Car->PassengerIdleAnimation : Car->DriveAnimation), true, Now);
        }
    }
    if (State == ESDBVehicleDriverState::SwitchingSeats)
    {
        if (Driver.IsAnimating(Now))
        {
            FTransform Origin;
            Origin.Blend(SwitchStart, SwitchEnd, FMath::SmoothStep(0., double(SeatSwitch->GetPlayLength()),
                Driver.GetAnimationTime(Now)));
            Driver.SetSeatOrigin(*Car->GetMesh(), Origin);
            return;
        }
        bPassengerSide = false;
        Driver.SetSeatOrigin(*Car->GetMesh(), Car->DriverAnimationOrigin);
        Driver.Play(*Car->DriveAnimation, true, Now);
        State = ESDBVehicleDriverState::Driving;
    }

    if (Controller->IsDefeated()) Car->Park();
    if (State != ESDBVehicleDriverState::Driving || Controller->IsDefeated()) return;

    const auto Axis = [Controller](FKey Key)
    {
        return Controller->GetInputAnalogKeyState(Key);
    };
    const auto Pressed = [Controller](FKey Key)
    {
        return Controller->IsInputKeyDown(Key) ? 1.0f : 0.0f;
    };
    DrivePlayer(*Car, DeltaTime,
                FMath::Max(Pressed(EKeys::W), Axis(EKeys::Gamepad_RightTriggerAxis)),
                FMath::Max(Pressed(EKeys::S), Axis(EKeys::Gamepad_LeftTriggerAxis)),
                FMath::Clamp(Pressed(EKeys::D) - Pressed(EKeys::A) + Axis(EKeys::Gamepad_LeftX), -1.0f, 1.0f),
                Pressed(EKeys::SpaceBar) || Pressed(EKeys::Gamepad_FaceButton_Bottom));
}

void USDBVehicleDriverComponent::UpdateCarjack(ASDBDrivableVehicle& Car)
{
    // Both performances and the baked door curve share the same 3.8 second timeline.
    const float T = Driver.BoardingTime();
    FTransform Origin;
    Origin.Blend(JackOutside, JackInside, FMath::SmoothStep(2.28f, 2.88f, T));
    Driver.SetSeatOrigin(*Car.GetMesh(), Origin);
    auto* Citizen = DisplacedDriver.Get();
    if (!Citizen || !Citizen->IsDriving() || Citizen->GetAttachParentActor() != &Car) return;

    if (bPassengerSide && T < 1.42f)
    {
        // Ambient cars have just one driver. Move across as the right door opens.
        const float Alpha = FMath::Clamp((T - .74f) / .68f, 0.f, 1.f);
        Origin.Blend(CrossStart, CrossEnd, FMath::SmoothStep(0.f, 1.f, Alpha));
        Citizen->SetExtractionPose(*CrossCabin, Alpha * CrossCabin->GetPlayLength(), Origin);
        return;
    }
    Origin.Blend(VictimInside, VictimOutside, FMath::SmoothStep(1.55f, 2.05f, T));
    Citizen->SetExtractionPose(*(bPassengerSide ? JackPassengerVictim : JackDriverVictim), T, Origin);
}

void USDBVehicleDriverComponent::FinishCarjack()
{
    auto* Citizen = DisplacedDriver.Get();
    DisplacedDriver.Reset();
    if (!Citizen || !Citizen->IsDriving()) return;
    if (auto* Car = Vehicle.Get())
    {
        Car->Tags.AddUnique(TEXT("SDB.Stolen"));
        FVector Exit;
        if (Citizen->FindStepOut(*Car, bPassengerSide, Exit)) LastSafeExit = Exit;
    }
    Citizen->StepOut(LastSafeExit, bPassengerSide);
    auto* PC = CastChecked<ASDBPlayerController>(GetOwner());
    if (!PC->IsDefeated() && PC->GetPawn()) PC->Wanted->Incident(ESDBCrime::VehicleTheft, Citizen);
}

void USDBVehicleDriverComponent::BeginSeatSwitch(ASDBDrivableVehicle& Car, double Now)
{
    // Preserve the authored lateral motion, correcting only the difference in seat spacing and height.
    SwitchStart = MatchSeat(Car.PassengerAnimationOrigin, *Car.PassengerIdleAnimation, *SeatSwitch, 0.f);
    SwitchEnd = MatchSeat(Car.DriverAnimationOrigin, *Car.DriveAnimation, *SeatSwitch, SeatSwitch->GetPlayLength());
    State = ESDBVehicleDriverState::SwitchingSeats;
    Driver.Play(*SeatSwitch, false, Now);
}

void USDBVehicleDriverComponent::DrivePlayer(ASDBDrivableVehicle& Car, float DeltaTime, float Throttle,
                                            float Brake, float Steering, bool bHandbrake)
{
    // Both trigger axes have zero dead zone in the shared input settings.
    if (Throttle < PedalDeadZone) Throttle = 0.0f;
    if (Brake < PedalDeadZone) Brake = 0.0f;
    const bool bReverseGear = Car.GetVehicleMovementComponent()->GetTargetGear() < 0;
    if (Brake <= 0.0f)
    {
        ReverseHoldRemaining = 0.0f;
        // Let Chaos hold the final stop. Above that speed an unpowered reverse
        // gear otherwise coasts for several metres after the pedal is released.
        if (bReverseGear && Throttle <= 0.0f &&
            FVector::DotProduct(Car.GetMesh()->GetPhysicsLinearVelocity(), Car.GetActorForwardVector()) <= -StopSpeed)
        {
            Car.ApplyServiceBrake(ReverseCoastBrake, Steering, bHandbrake);
            return;
        }
    }
    else
    {
        const FVector Velocity = Car.GetMesh()->GetPhysicsLinearVelocity();
        const bool bStopped = Velocity.SizeSquared2D() <= FMath::Square(StopSpeed);
        const bool bMovingForward = FVector::DotProduct(Velocity, Car.GetActorForwardVector()) > StopSpeed;
        // Only dwell after braking. A fresh reverse request at rest responds immediately.
        if (Throttle > 0.0f || bHandbrake || bMovingForward || (!bReverseGear && !bStopped))
            ReverseHoldRemaining = ReverseHoldSeconds;

        if (ReverseHoldRemaining > 0.0f)
        {
            if (bStopped && Throttle <= 0.0f && !bHandbrake)
                ReverseHoldRemaining = FMath::Max(0.0f, ReverseHoldRemaining - DeltaTime);
            Car.ApplyServiceBrake(bStopped ? 1.0f : Brake, Steering, bHandbrake);
            return;
        }
    }
    Car.Drive(Throttle, Brake, Steering, bHandbrake);
}

void USDBVehicleDriverComponent::RestoreDriver(const FTransform& ExitTransform, const TOptional<FVector>& LaunchVelocity)
{
    APawn* Pawn = Driver.Pawn.Get();
    Driver.Restore(ExitTransform, LaunchVelocity);
    LeaveVehicle(Pawn, ESDBVehicleDriverState::OnFoot);
}

void USDBVehicleDriverComponent::FinishDriverExit()
{
    ASDBPlayerController* Controller = CastChecked<ASDBPlayerController>(GetOwner());
    Controller->SetIgnoreMoveInput(false);
    Controller->Weapons->SetVehicleInputSuspended(false);
    State = ESDBVehicleDriverState::OnFoot;
    SetComponentTickEnabled(false);
}

void USDBVehicleDriverComponent::RestorePedalsAndPark()
{
    if (ASDBDrivableVehicle* Car = Vehicle.Get())
    {
        UChaosVehicleMovementComponent* Movement = Car->GetVehicleMovementComponent();
        Movement->BrakeInputRate.RiseRate = OriginalBrakeRiseRate;
        Movement->ThrottleInputRate.FallRate = OriginalThrottleFallRate;
        Car->Park();
    }
    ReverseHoldRemaining = 0.0f;
}

void USDBVehicleDriverComponent::LeaveVehicle(APawn* Pawn, ESDBVehicleDriverState NextState)
{
    FinishCarjack();
    RestorePedalsAndPark();
    ASDBPlayerController* Controller = CastChecked<ASDBPlayerController>(GetOwner());
    Controller->Weapons->SetDrivingVehicle(nullptr);
    if (Pawn && Pawn == Controller->GetPawn())
    {
        if (IsInVehicle() && Controller->PlayerCameraManager)
            Controller->SetControlRotation(Controller->PlayerCameraManager->GetCameraRotation());
        Controller->SetViewTargetWithBlend(Pawn, 0.35f);
    }

    bPassengerSide = bRideWithPartner = false;
    State = NextState;
    bAlternateExitRequested = false;
    BlockedExitUntil = 0.0;
    Vehicle.Reset();
    if (!IsRecovering()) FinishDriverExit();
}

void USDBVehicleDriverComponent::ReleaseDriver()
{
    if (!BlocksOnFootActions()) return;
    FTransform DriverExit = Driver.EntryTransform;
    if (const ASDBDrivableVehicle* Car = Vehicle.Get(); Car && IsInVehicle())
        FindExit(*Car, bPassengerSide ? Car->PassengerDoor : Car->DriverDoor, DriverExit);
    RestoreDriver(DriverExit);
}

void USDBVehicleDriverComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    RestorePedalsAndPark();
    Super::EndPlay(Reason);
}
