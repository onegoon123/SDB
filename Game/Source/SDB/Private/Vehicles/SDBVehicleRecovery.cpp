#include "Vehicles/SDBVehicleRider.h"

#include "AlphaBlend.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Combat/SDBRagdollPhysics.h"
#include "Components/CapsuleComponent.h"
#include "DefaultMovementSet/Settings/CommonLegacyMovementSettings.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "MoverComponent.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBVehiclePose.h"
#include "Vehicles/SDBVehicleSeatMode.h"
#include "World/SDBTrafficCitizen.h"

namespace
{
const FName RecoveryPelvisBone(TEXT("pelvis"));
const FName RecoveryHeadBone(TEXT("head"));
const FName LeftShoulder(TEXT("clavicle_l"));
const FName RightShoulder(TEXT("clavicle_r"));
const FName LeftFoot(TEXT("foot_l"));
const FName RightFoot(TEXT("foot_r"));
constexpr double MinimumTumbleSeconds = 0.40;
constexpr double SettleSeconds = 0.25;
constexpr float GetUpBlendSeconds = 0.34f;
constexpr double SettleSpeed = 45.0;
constexpr double SettleAngularSpeed = 1.0;

void ApplyInitialImpactLean(USkeletalMeshComponent& Mesh, const FVector& Direction, double LaunchSpeed)
{
    const FVector Axis = FVector::CrossProduct(FVector::UpVector, Direction.GetSafeNormal2D());
    if (Axis.IsNearlyZero()) return;

    const FVector Left = Mesh.GetSocketLocation(LeftFoot);
    const FVector Right = Mesh.GetSocketLocation(RightFoot);
    const FVector Pivot = Left.Z <= Right.Z ? Left : Right;
    const double Degrees = FMath::GetMappedRangeValueClamped(FVector2D(230.0, 1400.0), FVector2D(4.0, 9.0), LaunchSpeed);
    const double Radians = FMath::DegreesToRadians(Degrees);
    const FQuat Lean(Axis, Radians);
    double Fraction = 1.0;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(VehicleImpactLean), false, Mesh.GetOwner());
    const FCollisionResponseParams Response(Mesh.GetCollisionResponseToChannels());
    const FCollisionShape Clearance = FCollisionShape::MakeSphere(8.0f);
    for (const FName Bone : {RecoveryPelvisBone, RecoveryHeadBone})
    {
        const FVector Start = Mesh.GetSocketLocation(Bone);
        const FVector End = Pivot + Lean.RotateVector(Start - Pivot);
        FHitResult Hit;
        if (Mesh.GetWorld()->SweepSingleByChannel(Hit, Start, End, FQuat::Identity,
                                                  Mesh.GetCollisionObjectType(), Clearance, Query, Response))
            Fraction = FMath::Min(Fraction, static_cast<double>(Hit.Time));
    }

    if (Fraction <= 0.0) return;
    const FQuat Rotation(Axis, Radians * Fraction);
    const FVector Offset = Mesh.GetComponentLocation() - Pivot;
    Mesh.MoveComponent(Rotation.RotateVector(Offset) - Offset, (Rotation * Mesh.GetComponentQuat()).GetNormalized(),
                       false, nullptr, MOVECOMP_SkipPhysicsMove, ETeleportType::TeleportPhysics);
}

bool HasCompatibleMontage(const USkeletalMeshComponent& Mesh, const UAnimMontage* Montage)
{
    return Montage && Mesh.GetSkeletalMeshAsset() &&
           Montage->GetSkeleton() == Mesh.GetSkeletalMeshAsset()->GetSkeleton() &&
           Montage->SlotAnimTracks.Num() == 1 && Montage->SlotAnimTracks[0].SlotName == TEXT("DefaultSlot");
}

FTransform GetUpMeshAt(const UAnimMontage& Montage, const FTransform& Start, float Position)
{
    if (!Montage.HasRootMotion() || Position <= 0.0f) return Start;
    const FTransform RootMotion = Montage.ExtractRootMotionFromTrackRange(0.0f, Position, FAnimExtractContext());
    const FVector Translation = FVector::VectorPlaneProject(Start.TransformVector(RootMotion.GetTranslation()),
                                                             FVector::UpVector);
    const FRotator Rotation(0.0, Start.Rotator().Yaw + RootMotion.Rotator().Yaw, 0.0);
    return FTransform(Rotation, Start.GetLocation() + Translation, Start.GetScale3D());
}

bool IsBodySettled(const USkeletalMeshComponent& Mesh)
{
    for (const FName Bone : {RecoveryPelvisBone, RecoveryHeadBone})
    {
        if (Mesh.GetPhysicsLinearVelocity(Bone).SizeSquared() > FMath::Square(SettleSpeed) ||
            Mesh.GetPhysicsAngularVelocityInRadians(Bone).SizeSquared() > FMath::Square(SettleAngularSpeed))
            return false;
    }
    return true;
}

bool FindGetUpTransform(const UCapsuleComponent& Capsule, const UAnimMontage& Montage, const FTransform& MeshRelative,
                        const FVector& PelvisLocation, const FVector& BodyAxis, const FVector& Scale,
                        FTransform& OutCapsule, FTransform& OutMesh, bool bWidenSearch)
{
    const FAnimSegment* Segment = Montage.SlotAnimTracks[0].AnimTrack.GetSegmentAtTime(0.0f);
    const UAnimSequence* Sequence = Segment ? Cast<UAnimSequence>(Segment->GetAnimReference().Get()) : nullptr;
    if (!Sequence || !Sequence->GetSkeleton() || BodyAxis.IsNearlyZero()) return false;

    const float StartTime = Segment->ConvertTrackPosToAnimPos(0.0f);
    const FVector ClipPelvis = SDBVehiclePose::GetBonePosition(*Sequence, RecoveryPelvisBone, StartTime);
    const FVector ClipAxis = SDBVehiclePose::GetBonePosition(*Sequence, RecoveryHeadBone, StartTime) - ClipPelvis;
    const FRotator Rotation(0.0, BodyAxis.Rotation().Yaw - ClipAxis.Rotation().Yaw, 0.0);
    FTransform MeshStart(Rotation, PelvisLocation, Scale);
    MeshStart.AddToTranslation(-MeshStart.TransformVector(ClipPelvis));
    const FTransform Preferred = MeshRelative.Inverse() * MeshStart;
    const FVector RootTravel = GetUpMeshAt(Montage, MeshStart, Montage.GetPlayLength()).GetLocation()
                             - MeshStart.GetLocation();

    const float Radius = Capsule.GetScaledCapsuleRadius();
    const float HalfHeight = Capsule.GetScaledCapsuleHalfHeight();
    const FVector Along = BodyAxis * (Radius + 10.0f);
    const FVector Across = FVector::CrossProduct(FVector::UpVector, Along);
    TArray<FVector,TInlineAllocator<40>> Offsets = {FVector::ZeroVector, Along, -Along, Across, -Across};
    // A stopped bumper may cover the preferred montage root. Look around the
    // actual resting place, never back at the original point of impact.
    if (bWidenSearch)
        for (double Ring : {2., 3., 4., 5.})
            for (int32 I=0; I<8; ++I)
                Offsets.Add(Along.RotateAngleAxis(45.*I,FVector::UpVector)*Ring);
    const UWorld& World = *Capsule.GetWorld();
    const ECollisionChannel Channel = Capsule.GetCollisionObjectType();
    const FCollisionResponseParams Response(Capsule.GetCollisionResponseToChannels());
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(VehicleGetUp), false, Capsule.GetOwner());
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(Radius, HalfHeight);
    FHitResult Floor;
    if (bWidenSearch)
    {
        if (!World.LineTraceSingleByObjectType(Floor, PelvisLocation + FVector(0,0,22), PelvisLocation - FVector(0,0,160),
            FCollisionObjectQueryParams(ECC_WorldStatic), Query) || Floor.ImpactNormal.Z < .7) return false;
    }
    else if (!World.LineTraceSingleByChannel(Floor, PelvisLocation + FVector(0, 0, 22), PelvisLocation - FVector(0, 0, 45),
                                             Channel, Query, Response) || Floor.ImpactNormal.Z < 0.7) return false;

    for (const FVector& Offset : Offsets)
    {
        FVector Location = Preferred.GetLocation() + Offset;
        Location.Z = Floor.ImpactPoint.Z;
        FHitResult Footing;
        if (!World.LineTraceSingleByChannel(Footing, Location + FVector(0, 0, 35), Location - FVector(0, 0, 35),
                                            Channel, Query, Response) || Footing.ImpactNormal.Z < 0.7)
            continue;

        Location.Z = Footing.ImpactPoint.Z + HalfHeight + 3.0f;
        if (bWidenSearch && World.LineTraceTestByObjectType(PelvisLocation + FVector(0,0,15), Location,
            FCollisionObjectQueryParams(ECC_WorldStatic), Query)) continue;
        if (World.OverlapBlockingTestByChannel(Location, FQuat::Identity, Channel, Shape, Query, Response) ||
            World.SweepTestByChannel(Location, Location + RootTravel, FQuat::Identity, Channel, Shape, Query, Response))
            continue;

        OutCapsule = Preferred;
        OutCapsule.SetLocation(Location);
        OutMesh = MeshRelative * OutCapsule;
        return true;
    }
    return false;
}
}

bool FSDBVehicleRider::BeginImpactRagdoll(UActorComponent& RecoveryTick, APawn& Character, const FVector& LaunchVelocity,
                                        const FVector& ImpactDirection, UAnimMontage* FaceDown, UAnimMontage* FaceUp,
                                        double Now)
{
    if (!Character.GetActorEnableCollision() || Character.GetAttachParentActor()) return false;
    if (auto* Citizen = Cast<ASDBTrafficCitizen>(&Character))
    {
        // Traffic uses a capsule and a single-node animation driver, without a Mover.
        auto* Capsule = Cast<UCapsuleComponent>(Citizen->GetRootComponent());
        auto* Driver = Citizen->GetImpactBody();
        if (!Driver || !Capsule || Citizen->IsDriving() || Citizen->IsDown() || Citizen->IsInImpact()) return false;
        Pawn = Citizen;
        Mesh = Driver;
        StreetCapsule = Capsule;
        EntryTransform = Character.GetActorTransform();
        MeshRelativeTransform = Driver->GetRelativeTransform();
        SavedAnimTickOption = Driver->VisibilityBasedAnimTickOption;
        SavedCapsuleCollision = Capsule->GetCollisionEnabled();
        SavedMeshCollision = Driver->GetCollisionEnabled();
        bPostProcessDisabled = Driver->GetDisablePostProcessBlueprint();
        if (BeginRagdoll(RecoveryTick, EntryTransform, LaunchVelocity, {}, FaceDown, FaceUp, Now, ImpactDirection))
        {
            Citizen->BeginVehicleImpact();
            return true;
        }
        if (bRagdollActive) Restore(EntryTransform);
        else *this = FSDBVehicleRider();
        return false;
    }
    if (!CaptureCharacter(Character)) return false;

    const FName PreviousMode = WalkingMode;
    if (const auto* Settings = Mover->FindSharedSettings<UCommonLegacyMovementSettings>())
        WalkingMode = Settings->GroundMovementModeName;
    else
        WalkingMode = DefaultModeNames::Walking;

    if (BeginRagdoll(RecoveryTick, EntryTransform, LaunchVelocity, {}, FaceDown, FaceUp, Now, ImpactDirection)) return true;

    WalkingMode = PreviousMode;
    if (bRagdollActive) Restore(EntryTransform);
    else *this = FSDBVehicleRider();
    return false;
}

bool FSDBVehicleRider::BeginRagdoll(UActorComponent& RecoveryTick, const FTransform& ExitTransform, const FVector& LaunchVelocity,
                                  TOptional<float> ReleasePosition, UAnimMontage* FaceDown, UAnimMontage* FaceUp,
                                  double Now, const FVector& ImpactDirection)
{
    APawn* Character = Pawn.Get();
    USkeletalMeshComponent* CharacterMesh = Mesh.Get();
    UCapsuleComponent* Capsule = GetCapsule();
    if (!Character || !Capsule || !CharacterMesh || !SDBRagdollPhysics::HasBody(*CharacterMesh)) return false;
    if (StreetCapsule.IsValid())
    {
        for (const UAnimMontage* Clip : {FaceDown, FaceUp})
        {
            if (!Clip || Clip->SlotAnimTracks.IsEmpty()) return false;
            const auto* Segment = Clip->SlotAnimTracks[0].AnimTrack.GetSegmentAtTime(0.f);
            if (!Segment || !Cast<UAnimSequence>(Segment->GetAnimReference().Get())) return false;
        }
    }
    else if (!SeatMode.IsValid() || !HasCompatibleMontage(*CharacterMesh, FaceDown) ||
             !HasCompatibleMontage(*CharacterMesh, FaceUp)) return false;

    SetSeatQueries(false);
    FaceDownGetUp = FaceDown;
    FaceUpGetUp = FaceUp;
    MeshParent = CharacterMesh->GetAttachParent();
    MeshSocket = CharacterMesh->GetAttachSocketName();
    SavedMeshCollisionProfile = CharacterMesh->GetCollisionProfileName();
    SavedMeshCollisionResponses = CharacterMesh->GetCollisionResponseToChannels();
    SavedMeshObjectType = CharacterMesh->GetCollisionObjectType();
    SavedPhysicsTransformMode = CharacterMesh->PhysicsTransformUpdateMode;
    SavedKinematicBonesMode = CharacterMesh->KinematicBonesUpdateType;
    if (Mover.IsValid()) SavedMoverVisualTransform = Mover->GetBaseVisualComponentTransform();
    bSavedPauseAnims = CharacterMesh->bPauseAnims;
    bSavedUpdateMeshWhenKinematic = CharacterMesh->bUpdateMeshWhenKinematic;

    if (ReleasePosition.IsSet())
        if (UAnimSingleNodeInstance* Jump = CharacterMesh->GetSingleNodeInstance())
        {
            Jump->SetPosition(ReleasePosition.GetValue(), false);
            CharacterMesh->RefreshBoneTransforms();
        }

    Character->ConsumeMovementInputVector();
    // FinalizeFrame reapplies the visual offset even when smoothing is disabled.
    if (Mover.IsValid()) Mover->SetPrimaryVisualComponent(nullptr);
    CharacterMesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
    Character->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
    Character->SetActorLocationAndRotation(ExitTransform.GetLocation(), ExitTransform.GetRotation(),
                                           false, nullptr, ETeleportType::TeleportPhysics);
    Character->SetActorEnableCollision(true);
    // While actor collision is disabled, the capsule already reports NoCollision and its setter can skip the update.
    Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    CharacterMesh->SetCollisionProfileName(TEXT("Ragdoll"));
    CharacterMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
    CharacterMesh->SetDisablePostProcessBlueprint(true);
    CharacterMesh->PhysicsTransformUpdateMode = EPhysicsTransformUpdateMode::SimulationUpatesComponentTransform;
    // Publish the contact pose now. Chaos picks up that same pose on the next physics step.
    ApplyInitialImpactLean(*CharacterMesh, ImpactDirection, LaunchVelocity.Size2D());
    bRagdollActive = true;
    if (!SDBRagdollPhysics::SimulateFromCurrentPose(*CharacterMesh)) return false;
    // Start the montage before this frame's animation evaluation can expose the initialized pose.
    CharacterMesh->AddTickPrerequisiteComponent(&RecoveryTick);
    RecoveryTickPrerequisite = &RecoveryTick;
    CharacterMesh->WakeAllRigidBodies();
    CharacterMesh->SetAllPhysicsLinearVelocity(LaunchVelocity, false);
    const FVector RollAxis = FVector::CrossProduct(FVector::UpVector, LaunchVelocity.GetSafeNormal2D());
    CharacterMesh->SetAllPhysicsAngularVelocityInRadians(RollAxis * 2.0, true);

    RecoveryTransform = ExitTransform;
    RagdollStarted = Now;
    if (Mover.IsValid())
    {
        Mover->bWarnOnExternalMovement = false;
        SeatMode->FollowRagdoll(*CharacterMesh, ExitTransform);
        if (Mover->GetMovementModeName() != USDBVehicleSeatMode::ModeName)
            Mover->QueueNextMode(USDBVehicleSeatMode::ModeName);
    }
    if (ASDBPlayerController* Player = Cast<ASDBPlayerController>(Character->GetController()))
        Player->StartRagdollCamera(*CharacterMesh);
    return true;
}

void FSDBVehicleRider::AddRagdollVelocity(const FVector& Velocity)
{
    if (USkeletalMeshComponent* CharacterMesh = Mesh.Get(); CharacterMesh && CharacterMesh->IsSimulatingPhysics(RecoveryPelvisBone))
    {
        CharacterMesh->WakeAllRigidBodies();
        CharacterMesh->SetAllPhysicsLinearVelocity(Velocity, true);
        RestWindowStart = SettledSince = -1.0;
    }
}

bool FSDBVehicleRider::TryBeginGetUp(double Now)
{
    USkeletalMeshComponent& CharacterMesh = *Mesh.Get();
    // Keep witnesses, rendering and ambulance routing at the moving body.
    if (StreetCapsule.IsValid())
        Pawn->SetActorLocation(CharacterMesh.GetSocketLocation(RecoveryPelvisBone), false, nullptr, ETeleportType::TeleportPhysics);
    const double Age = Now - RagdollStarted;
    if (Age < MinimumTumbleSeconds) return false;
    const FVector PelvisLocation = CharacterMesh.GetSocketLocation(RecoveryPelvisBone);
    const FVector Head = CharacterMesh.GetSocketLocation(RecoveryHeadBone);
    const bool Widen = Age > 3.;
    // Wheel contacts can oscillate even on flat ground. Require both torso
    // endpoints to stay inside a small area for a full window before widening.
    if (RestWindowStart < 0. || FVector::DistSquared(PelvisLocation, RestPelvis) > FMath::Square(24.) ||
        FVector::DistSquared(Head, RestHead) > FMath::Square(32.))
    {
        RestWindowStart = Now;
        RestPelvis = PelvisLocation;
        RestHead = Head;
    }
    if (!IsBodySettled(CharacterMesh)) SettledSince = -1.;
    else if (SettledSince < 0.) SettledSince = Now;
    const bool Settled = SettledSince >= 0. && Now - SettledSince >= SettleSeconds;
    const bool Pinned = Widen && Now - RestWindowStart >= .45;
    if ((!Settled && !Pinned) || Now < NextLandingCheck) return false;
    NextLandingCheck = Now + .15;

    const FVector Spine = Head - PelvisLocation;
    const FVector Shoulders = CharacterMesh.GetSocketLocation(RightShoulder) - CharacterMesh.GetSocketLocation(LeftShoulder);
    const bool bFaceUp = FVector::CrossProduct(Shoulders, Spine).Z > 0.0;
    UAnimMontage* Montage = bFaceUp ? FaceUpGetUp.Get() : FaceDownGetUp.Get();
    const UCapsuleComponent* Capsule = GetCapsule();
    if (!Capsule || !FindGetUpTransform(*Capsule, *Montage, MeshRelativeTransform, PelvisLocation,
                                        Spine.GetSafeNormal2D(UE_SMALL_NUMBER, EntryTransform.GetRotation().GetForwardVector()),
                                        CharacterMesh.GetComponentScale(), RecoveryTransform, GetUpMeshStart, Widen))
        return false;

    float Duration = Montage->GetPlayLength();
    if (StreetCapsule.IsValid())
    {
        // Evaluate the source sequence at the montage clock. Street meshes do not have a montage slot.
        const auto* Segment = Montage->SlotAnimTracks[0].AnimTrack.GetSegmentAtTime(0.f);
        CharacterMesh.PlayAnimation(CastChecked<UAnimSequence>(Segment->GetAnimReference().Get()), false);
        CharacterMesh.Stop();
        CharacterMesh.SetPosition(Segment->ConvertTrackPosToAnimPos(0.f), false);
    }
    else
    {
        CharacterMesh.SetAnimInstanceClass(AnimClass);
        UAnimInstance* Anim = CharacterMesh.GetAnimInstance();
        if (!Anim) return false;
        SavedRootMotionMode = Anim->RootMotionMode;
        Anim->SetRootMotionMode(ERootMotionMode::IgnoreRootMotion);
        // The stopped physics pose is the blend source, so the montage slot can start at full weight.
        Duration = Anim->Montage_PlayWithBlendIn(Montage, FAlphaBlendArgs(0.0f), 1.0f, EMontagePlayReturnType::Duration);
        if (Duration <= 0.0f)
        {
            Anim->SetRootMotionMode(SavedRootMotionMode);
            return false;
        }
    }

    // Keep the stopped bodies in world space while animation starts evaluating the get-up.
    CharacterMesh.KinematicBonesUpdateType = EKinematicBonesUpdateToPhysics::SkipAllBones;
    CharacterMesh.PhysicsTransformUpdateMode = EPhysicsTransformUpdateMode::ComponentTransformIsKinematic;
    CharacterMesh.bUpdateMeshWhenKinematic = true;
    CharacterMesh.SetAllBodiesSimulatePhysics(false);
    CharacterMesh.SetAllBodiesPhysicsBlendWeight(1.0f, false);
    CharacterMesh.SetCollisionResponseToAllChannels(ECR_Ignore);
    CharacterMesh.MoveComponent(GetUpMeshStart.GetLocation() - CharacterMesh.GetComponentLocation(),
                                GetUpMeshStart.GetRotation(), false, nullptr, MOVECOMP_SkipPhysicsMove, ETeleportType::TeleportPhysics);
    CharacterMesh.bPauseAnims = false;
    GetUpAnchorStart = Capsule->GetComponentTransform();
    if (SeatMode.IsValid()) SeatMode->SetWorldAnchor(GetUpAnchorStart);

    ActiveGetUp = Montage;
    AnimationStart = Now;
    AnimationEnd = Now + Duration;
    return true;
}

bool FSDBVehicleRider::TickGetUp(double Now)
{
    USkeletalMeshComponent& CharacterMesh = *Mesh.Get();
    const UAnimInstance* Anim = CharacterMesh.GetAnimInstance();
    const bool bMontageActive = Anim && Anim->Montage_IsActive(ActiveGetUp);
    const double Duration = FMath::Max(AnimationEnd - AnimationStart, 1.e-6);
    const float ElapsedPosition = static_cast<float>(FMath::Clamp((Now - AnimationStart) / Duration, 0.0, 1.0))
                                * ActiveGetUp->GetPlayLength();
    const float Position = bMontageActive ? Anim->Montage_GetPosition(ActiveGetUp) : ElapsedPosition;
    if (StreetCapsule.IsValid())
    {
        const auto* Segment = ActiveGetUp->SlotAnimTracks[0].AnimTrack.GetSegmentAtTime(0.f);
        CharacterMesh.SetPosition(Segment->ConvertTrackPosToAnimPos(FMath::Min(Position,ActiveGetUp->GetPlayLength()-KINDA_SMALL_NUMBER)),false);
    }
    const float Blend = FMath::SmoothStep(0.0f, 1.0f, Position / GetUpBlendSeconds);
    CharacterMesh.SetAllBodiesPhysicsBlendWeight(1.0f - Blend, false);
    const FTransform MeshTarget = GetUpMeshAt(*ActiveGetUp, GetUpMeshStart, Position);

    if (const UCapsuleComponent* Capsule = GetCapsule())
    {
        const FTransform Desired = MeshRelativeTransform.Inverse() * MeshTarget;
        const FVector Start = RecoveryTransform.GetLocation();
        const FCollisionQueryParams Query(SCENE_QUERY_STAT(VehicleGetUpMotion), false, Capsule->GetOwner());
        const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius(),
                                                                   Capsule->GetScaledCapsuleHalfHeight());
        FHitResult Hit;
        const FCollisionResponseParams Response(Capsule->GetCollisionResponseToChannels());
        Capsule->GetWorld()->SweepSingleByChannel(Hit, Start, Desired.GetLocation(), FQuat::Identity,
                                                   Capsule->GetCollisionObjectType(), Shape, Query, Response);
        RecoveryTransform = FTransform(Desired.GetRotation(), FMath::Lerp(Start, Desired.GetLocation(), Hit.Time),
                                      Desired.GetScale3D());
        FTransform Anchor;
        Anchor.Blend(GetUpAnchorStart, RecoveryTransform, Blend);
        if (SeatMode.IsValid()) SeatMode->SetWorldAnchor(Anchor);
        else if (StreetCapsule.IsValid()) Pawn->SetActorTransform(Anchor,false,nullptr,ETeleportType::TeleportPhysics);
        const FTransform Visual = MeshRelativeTransform * RecoveryTransform;
        CharacterMesh.MoveComponent(Visual.GetLocation() - CharacterMesh.GetComponentLocation(), Visual.GetRotation(),
                                    false, nullptr, MOVECOMP_SkipPhysicsMove, ETeleportType::TeleportPhysics);
    }
    return !bMontageActive && Now >= AnimationEnd;
}

void FSDBVehicleRider::RestoreRagdollMesh()
{
    if (USkeletalMeshComponent* CharacterMesh = Mesh.Get())
    {
        if (const APawn* Character = Pawn.Get())
            if (ASDBPlayerController* Player = Cast<ASDBPlayerController>(Character->GetController()))
                Player->StopRagdollCamera(*CharacterMesh);
        if (UActorComponent* RecoveryTick = RecoveryTickPrerequisite.Get())
            CharacterMesh->RemoveTickPrerequisiteComponent(RecoveryTick);
        if (ActiveGetUp && !StreetCapsule.IsValid())
        {
            if (UAnimInstance* Anim = CharacterMesh->GetAnimInstance())
            {
                Anim->Montage_Stop(0.0f, ActiveGetUp);
                Anim->SetRootMotionMode(SavedRootMotionMode);
            }
        }
        CharacterMesh->SetAllBodiesSimulatePhysics(false);
        CharacterMesh->SetAllBodiesPhysicsBlendWeight(0.0f, false);
        CharacterMesh->KinematicBonesUpdateType = SavedKinematicBonesMode;
        CharacterMesh->PhysicsTransformUpdateMode = SavedPhysicsTransformMode;
        CharacterMesh->bUpdateMeshWhenKinematic = bSavedUpdateMeshWhenKinematic;
        CharacterMesh->bPauseAnims = bSavedPauseAnims;
        CharacterMesh->SetCollisionProfileName(SavedMeshCollisionProfile);
        CharacterMesh->SetCollisionEnabled(SavedMeshCollision);
        CharacterMesh->SetCollisionObjectType(SavedMeshObjectType);
        CharacterMesh->SetCollisionResponseToChannels(SavedMeshCollisionResponses);
        if (USceneComponent* Parent = MeshParent.Get())
            CharacterMesh->AttachToComponent(Parent, FAttachmentTransformRules::KeepWorldTransform, MeshSocket);
    }
}
