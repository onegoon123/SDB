#include "Vehicles/SDBVehicleRider.h"
#include "World/SDBTrafficCitizen.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/PoseSnapshot.h"
#include "Animation/Skeleton.h"
#include "BonePose.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "DefaultMovementSet/CharacterMoverComponent.h"
#include "DefaultMovementSet/Settings/CommonLegacyMovementSettings.h"
#include "DefaultMovementSet/InstantMovementEffects/BasicInstantMovementEffects.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "MoverSimulationTypes.h"
#include "TimerManager.h"
#include "Vehicles/SDBVehicleBoardingAnimInstance.h"
#include "Vehicles/SDBVehiclePose.h"
#include "Vehicles/SDBVehicleSeatMode.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"

namespace
{
constexpr float BoardingPlayRate = 1.2f;
constexpr float WalkOutBlendSeconds = 0.22f;
const FName RiderPelvisBone(TEXT("pelvis"));

FTransform GetParentTransform(const FCompactPose& Pose, FCompactPoseBoneIndex Bone)
{
    FTransform Result = FTransform::Identity;
    for (FCompactPoseBoneIndex Parent = Pose.GetParentBoneIndex(Bone); Parent != INDEX_NONE;
         Parent = Pose.GetParentBoneIndex(Parent))
    {
        Result *= Pose[Parent];
    }
    return Result;
}
}

void SDBVehiclePose::BlendFromSnapshot(FCompactPose& Pose, TConstArrayView<FTransform> SourceBones,
                                      int32 PelvisBoneIndex, const FTransform& SourcePelvis, float Alpha)
{
    const FBoneContainer& Bones = Pose.GetBoneContainer();
    const FCompactPoseBoneIndex Hip = PelvisBoneIndex == INDEX_NONE
        ? FCompactPoseBoneIndex(INDEX_NONE) : Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(PelvisBoneIndex));
    FTransform BlendedPelvis;
    if (Hip != INDEX_NONE)
        BlendedPelvis.Blend(SourcePelvis, Pose[Hip] * GetParentTransform(Pose, Hip), Alpha);

    for (const FCompactPoseBoneIndex Bone : Pose.ForEachBoneIndex())
    {
        const int32 MeshIndex = Bones.MakeMeshPoseIndex(Bone).GetInt();
        if (!SourceBones.IsValidIndex(MeshIndex)) continue;
        FTransform BlendedBone;
        BlendedBone.Blend(SourceBones[MeshIndex], Pose[Bone], Alpha);
        Pose[Bone] = BlendedBone;
    }

    // Keep the hip path from swinging around the root when changing animation origins.
    if (Hip != INDEX_NONE)
        Pose[Hip] = BlendedPelvis.GetRelativeTransform(GetParentTransform(Pose, Hip));
}

FVector SDBVehiclePose::GetBonePosition(const UAnimSequence& Sequence, FName Bone, float Time)
{
    const FReferenceSkeleton& Skeleton = Sequence.GetSkeleton()->GetReferenceSkeleton();
    FTransform Result = FTransform::Identity;
    for (int32 Index = Skeleton.FindBoneIndex(Bone); Index != INDEX_NONE; Index = Skeleton.GetParentIndex(Index))
    {
        FTransform Local = Skeleton.GetRefBonePose()[Index];
        const FSkeletonPoseBoneIndex BoneIndex(Index);
        if (Index != 0 || !Sequence.HasRootMotion())
            Sequence.GetBoneTransform(Local, BoneIndex, FAnimExtractContext(Time), false);
        else if (Sequence.RootMotionRootLock == ERootMotionRootLock::AnimFirstFrame)
            Sequence.GetBoneTransform(Local, BoneIndex, FAnimExtractContext(0.0), false);
        else if (Sequence.RootMotionRootLock == ERootMotionRootLock::Zero)
            Local = FTransform::Identity;
        Result *= Local;
    }
    return Result.GetLocation();
}

UCapsuleComponent* FSDBVehicleRider::FindBoardingCapsule(APawn& Character)
{
    UCharacterMoverComponent* CharacterMover = Character.FindComponentByClass<UCharacterMoverComponent>();
    if (!CharacterMover || !CharacterMover->IsOnGround() || Character.GetAttachParentActor()) return nullptr;

    USkeletalMeshComponent* CharacterMesh = CharacterMover->GetPrimaryVisualComponent<USkeletalMeshComponent>();
    if (!CharacterMesh || CharacterMesh->GetAnimationMode() != EAnimationMode::AnimationBlueprint) return nullptr;

    const UAnimInstance* AnimInstance = CharacterMesh->GetAnimInstance();
    return AnimInstance && !AnimInstance->IsAnyMontagePlaying() ? CharacterMover->GetUpdatedComponent<UCapsuleComponent>() : nullptr;
}

bool FSDBVehicleRider::CanPlaySeatClips(APawn& Character, const UAnimSequence* Enter,
                                       const UAnimSequence* Idle, const UAnimSequence* Exit)
{
    const UMoverComponent* CharacterMover = Character.FindComponentByClass<UCharacterMoverComponent>();
    const USkeletalMeshComponent* CharacterMesh = CharacterMover ? CharacterMover->GetPrimaryVisualComponent<USkeletalMeshComponent>() : nullptr;
    const USkeletalMesh* MeshAsset = CharacterMesh ? CharacterMesh->GetSkeletalMeshAsset() : nullptr;
    const USkeleton* Skeleton = MeshAsset ? MeshAsset->GetSkeleton() : nullptr;
    return Skeleton && Enter && Idle && Exit && Enter->GetSkeleton() == Skeleton &&
           Idle->GetSkeleton() == Skeleton && Exit->GetSkeleton() == Skeleton;
}

bool FSDBVehicleRider::CaptureCharacter(APawn& Character)
{
    UCharacterMoverComponent* CharacterMover = Character.FindComponentByClass<UCharacterMoverComponent>();
    if (!CharacterMover) return false;
    USkeletalMeshComponent* CharacterMesh = CharacterMover->GetPrimaryVisualComponent<USkeletalMeshComponent>();
    const UCapsuleComponent* Capsule = CharacterMover->GetUpdatedComponent<UCapsuleComponent>();
    if (!CharacterMesh || !CharacterMesh->GetAnimClass() || !Capsule) return false;

    auto* Mode = Cast<USDBVehicleSeatMode>(CharacterMover->FindMovementModeByName(USDBVehicleSeatMode::ModeName));
    if (!Mode)
        Mode = Cast<USDBVehicleSeatMode>(CharacterMover->AddMovementModeFromClass(USDBVehicleSeatMode::ModeName,
                                                                                   USDBVehicleSeatMode::StaticClass()));
    if (!Mode) return false;

    Pawn = &Character;
    Mesh = CharacterMesh;
    Mover = CharacterMover;
    SeatMode = Mode;
    EntryTransform = Character.GetActorTransform();
    MeshRelativeTransform = CharacterMesh->GetRelativeTransform();
    AnimClass = CharacterMesh->GetAnimClass();
    SavedAnimTickOption = CharacterMesh->VisibilityBasedAnimTickOption;
    SavedCapsuleCollision = Capsule->GetCollisionEnabled();
    SavedMeshCollision = CharacterMesh->GetCollisionEnabled();
    SavedMeshCollisionProfile = CharacterMesh->GetCollisionProfileName();
    SavedMeshCollisionResponses = CharacterMesh->GetCollisionResponseToChannels();
    SavedMeshObjectType = CharacterMesh->GetCollisionObjectType();
    bCollision = Character.GetActorEnableCollision();
    bPostProcessDisabled = CharacterMesh->GetDisablePostProcessBlueprint();
    bWarnOnExternalMovement = CharacterMover->bWarnOnExternalMovement;
    WalkingMode = CharacterMover->GetMovementModeName();
    return true;
}

bool FSDBVehicleRider::Board(APawn& Character, UPrimitiveComponent& VehicleBody, const FTransform& AnimationOrigin,
                            UAnimSequence& Animation)
{
    if (!CaptureCharacter(Character)) return false;
    FPoseSnapshot SourcePose;
    Mesh->SnapshotPose(SourcePose);
    if (!SourcePose.bIsValid || SourcePose.LocalTransforms.IsEmpty() ||
        !Character.AttachToComponent(&VehicleBody, FAttachmentTransformRules::KeepWorldTransform))
    {
        *this = FSDBVehicleRider();
        return false;
    }

    const FTransform Seat = MeshRelativeTransform.Inverse() * AnimationOrigin;
    const FTransform SeatMeshWorld = AnimationOrigin * VehicleBody.GetComponentTransform();
    const FTransform SourceToSeat = Mesh->GetComponentTransform().GetRelativeTransform(SeatMeshWorld);
    SourcePose.LocalTransforms[0] *= SourceToSeat;
    const FTransform SourcePelvis = Mesh->GetSocketTransform(RiderPelvisBone, RTS_Component) * SourceToSeat;
    const int32 PelvisIndex = Mesh->GetBoneIndex(RiderPelvisBone);
    const FVector ClipStartPelvis = SDBVehiclePose::GetBonePosition(Animation, RiderPelvisBone, 0.0f);
    const double Distance = FVector::Dist2D(SourcePelvis.GetLocation(), ClipStartPelvis);
    const float BlendSeconds = static_cast<float>(FMath::GetMappedRangeValueClamped(
        FVector2D(20.0, 185.0), FVector2D(0.18, 0.34), Distance));
    Mesh->SetDisablePostProcessBlueprint(true);
    Mesh->SetAnimInstanceClass(USDBVehicleBoardingAnimInstance::StaticClass());
    auto* Anim = Cast<USDBVehicleBoardingAnimInstance>(Mesh->GetAnimInstance());
    if (!Anim)
    {
        Character.DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
        Mesh->SetAnimInstanceClass(AnimClass);
        Mesh->SetDisablePostProcessBlueprint(bPostProcessDisabled);
        *this = FSDBVehicleRider();
        return false;
    }
    Anim->Start(Animation, MoveTemp(SourcePose.LocalTransforms), PelvisIndex, SourcePelvis, BlendSeconds, BoardingPlayRate);
    BoardingAnimation = Anim;

    EnterSeat(Character, VehicleBody, Seat);
    PublishSeatPose();
    return true;
}

bool FSDBVehicleRider::PrepareSeated(APawn& Character, UAnimSequence* StagedIdle)
{
    if (!CaptureCharacter(Character)) return false;
    const auto* Settings = Mover->FindSharedSettings<UCommonLegacyMovementSettings>();
    WalkingMode = Settings ? Settings->GroundMovementModeName : DefaultModeNames::Walking;
    if (StagedIdle && Mesh->GetSkeletalMeshAsset() && StagedIdle->GetSkeleton() == Mesh->GetSkeletalMeshAsset()->GetSkeleton())
    {
        // Keep the standing capsule out of the physics scene when the seat queries start.
        GetCapsule()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        // Switch away from the walking graph during staging. The patrol struct can
        // move or be cancelled before this fires, so bind only to the mesh.
        auto* Body = Mesh.Get();
        FTimerHandle Timer;
        Character.GetWorld()->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(Body,
            [Body, Clip = TWeakObjectPtr<UAnimSequence>(StagedIdle)]
            {
                APawn* Owner = Cast<APawn>(Body->GetOwner());
                if (!Body->IsRegistered() || !Owner || !Owner->IsHidden() || Owner->GetAttachParentActor() || !Clip.IsValid()) return;
                Body->SetDisablePostProcessBlueprint(true);
                Body->SetAnimationMode(EAnimationMode::AnimationSingleNode);
                Body->SetAnimation(Clip.Get());
            }), .02f, false);
    }
    return true;
}

bool FSDBVehicleRider::StartSeated(APawn& Character, UPrimitiveComponent& VehicleBody,
                                   const FTransform& AnimationOrigin, UAnimSequence& Idle)
{
    // A newly dispatched driver has no previous walking pose to blend from.
    if (Pawn.IsExplicitlyNull() && !PrepareSeated(Character)) return false;
    if (!IsValid() || Pawn.Get() != &Character || !SeatMode.IsValid() ||
        !Character.AttachToComponent(&VehicleBody, FAttachmentTransformRules::KeepWorldTransform))
        return false;
    Mesh->SetDisablePostProcessBlueprint(true);
    EnterSeat(Character, VehicleBody, MeshRelativeTransform.Inverse() * AnimationOrigin);
    Play(Idle, true, Character.GetWorld()->GetTimeSeconds());
    // Evaluate the actual seated animation once, not the discarded walking graph.
    PublishSeatPose();
    return true;
}

void FSDBVehicleRider::EnterSeat(APawn& Character, UPrimitiveComponent& VehicleBody, const FTransform& Seat)
{
    Character.ConsumeMovementInputVector();
    Character.SetActorEnableCollision(false);
    Mover->bWarnOnExternalMovement = false;
    SeatMode->SetSeat(VehicleBody, Seat);
    Mover->QueueNextMode(USDBVehicleSeatMode::ModeName);
    Character.SetActorRelativeTransform(Seat, false, nullptr, ETeleportType::TeleportPhysics);
    // The doors read the rider's curve even when the camera cannot see the rider.
    Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
}

void FSDBVehicleRider::PublishSeatPose()
{
    // Publish the rebased GASP pose before a frame can render at the new mesh origin.
    Mesh->TickAnimation(0.0f, false);
    Mesh->RefreshBoneTransforms();
}

void FSDBVehicleRider::SetSeatOrigin(UPrimitiveComponent& Body, const FTransform& Origin)
{
    const FTransform Seat = MeshRelativeTransform.Inverse() * Origin;
    SeatMode->SetSeat(Body, Seat);
    Pawn->SetActorRelativeTransform(Seat, false, nullptr, ETeleportType::TeleportPhysics);
}

void FSDBVehicleRider::SetSeatQueries(bool bEnable)
{
    if (bSeatQueries == bEnable || !bCollision || !IsValid()) return;
    auto* Capsule = GetCapsule();
    if (!Capsule || (bEnable && !Mesh->GetPhysicsAsset())) return;
    // Only the posed mesh should receive visibility queries, never the standing capsule.
    Pawn->SetActorEnableCollision(true);
    if (bEnable)
    {
        Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetCollisionResponseToAllChannels(ECR_Ignore);
        Mesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
        Mesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    }
    else
    {
        Mesh->SetCollisionProfileName(SavedMeshCollisionProfile);
        Mesh->SetCollisionObjectType(SavedMeshObjectType);
        Mesh->SetCollisionResponseToChannels(SavedMeshCollisionResponses);
        Mesh->SetCollisionEnabled(SavedMeshCollision);
        Capsule->SetCollisionEnabled(SavedCapsuleCollision);
        Pawn->SetActorEnableCollision(false);
    }
    bSeatQueries = bEnable;
}

void FSDBVehicleRider::Play(UAnimSequence& Animation, bool bLooping, double Now)
{
    SetSeatQueries(bLooping);
    BoardingAnimation.Reset();
    if (USkeletalMeshComponent* CharacterMesh = Mesh.Get())
    {
        auto* Instance = CharacterMesh->GetSingleNodeInstance();
        if (!bLooping && Pawn.IsValid() && Pawn->IsPlayerControlled())
        {
            CharacterMesh->SetAnimInstanceClass(USDBVehicleBoardingAnimInstance::StaticClass());
            if (auto* Anim=Cast<USDBVehicleBoardingAnimInstance>(CharacterMesh->GetAnimInstance()))
                Anim->Start(Animation,{},INDEX_NONE,FTransform::Identity,0.f,1.f);
            else CharacterMesh->PlayAnimation(&Animation,false);
        }
        else if (bLooping && Instance && Instance->GetCurrentAsset() == &Animation && !Instance->IsPlaying())
            CharacterMesh->Play(true);
        else
            CharacterMesh->PlayAnimation(&Animation, bLooping);
    }
    AnimationStart = Now;
    AnimationEnd = Now + Animation.GetPlayLength();
}

float FSDBVehicleRider::BoardingTime() const
{
    const auto* Anim = BoardingAnimation.Get();
    return Anim ? Anim->GetCurrentTime() : 0.f;
}

bool FSDBVehicleRider::IsAnimating(double Now) const
{
    if (const UAnimSingleNodeInstance* Anim = BoardingAnimation.Get())
        return Anim->IsPlaying();
    return Now < AnimationEnd;
}

UCapsuleComponent* FSDBVehicleRider::GetCapsule() const
{
    return Mover.IsValid() ? Mover->GetUpdatedComponent<UCapsuleComponent>() : StreetCapsule.Get();
}

void FSDBVehicleRider::WalkOut(const FTransform& ExitTransform, TSubclassOf<USDBWeaponOverlayAnimInstance> OverlayClass,
                               bool bKeepWeaponLayer)
{
    USkeletalMeshComponent* CharacterMesh = Mesh.Get();
    FPoseSnapshot Pose;
    FTransform LastMeshWorld;
    FTransform LastPelvisWorld;
    if (CharacterMesh)
    {
        CharacterMesh->SnapshotPose(Pose);
        LastMeshWorld = CharacterMesh->GetComponentTransform();
        LastPelvisWorld = CharacterMesh->GetSocketTransform(RiderPelvisBone, RTS_World);
    }

    if (USDBVehicleSeatMode* Mode = SeatMode.Get()) Mode->SetWorldAnchor(ExitTransform);
    // Restore initializes the locomotion graph. Install the officer's lasting
    // layer in that same pass, before taking ownership of the exit blend.
    if (bKeepWeaponLayer && CharacterMesh && OverlayClass)
        CharacterMesh->SetOverridePostProcessAnimBP(OverlayClass, false);
    Restore(ExitTransform);
    if (!::IsValid(CharacterMesh) || !Pose.bIsValid || Pose.LocalTransforms.IsEmpty() ||
        CharacterMesh->GetDisablePostProcessBlueprint())
        return;

    UAnimInstance* PreviousPostProcess = CharacterMesh->GetPostProcessInstance();
    auto* Overlay = Cast<USDBWeaponOverlayAnimInstance>(PreviousPostProcess);
    if (!Overlay && OverlayClass && !bKeepWeaponLayer)
    {
        // The AI passenger may not have a weapons component to install this pose layer.
        UClass* PreviousClass = PreviousPostProcess ? PreviousPostProcess->GetClass() : nullptr;
        if (const USkeletalMesh* Asset = CharacterMesh->GetSkeletalMeshAsset())
            if (PreviousClass == Asset->GetPostProcessAnimBlueprint().Get()) PreviousClass = nullptr;

        CharacterMesh->SetOverridePostProcessAnimBP(OverlayClass, false);
        CharacterMesh->InitializeAnimScriptInstance(false);
        Overlay = Cast<USDBWeaponOverlayAnimInstance>(CharacterMesh->GetPostProcessInstance());
        if (!Overlay)
        {
            CharacterMesh->SetOverridePostProcessAnimBP(PreviousClass, false);
            CharacterMesh->InitializeAnimScriptInstance(false);
            return;
        }

        FTimerHandle Timer;
        CharacterMesh->GetWorld()->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(
            CharacterMesh, [CharacterMesh, BlendLayer = TWeakObjectPtr<USDBWeaponOverlayAnimInstance>(Overlay),
                            OriginalClass = TWeakObjectPtr<UClass>(PreviousClass)]
            {
                // Character switching or combat may already have assigned its own layer.
                if (BlendLayer.IsValid() && CharacterMesh->GetPostProcessInstance() == BlendLayer.Get())
                {
                    CharacterMesh->SetOverridePostProcessAnimBP(OriginalClass.Get(), false);
                    CharacterMesh->InitializeAnimScriptInstance(false);
                }
            }), WalkOutBlendSeconds, false);
    }
    if (!Overlay) return;

    const FTransform& WalkingMeshWorld = CharacterMesh->GetComponentTransform();
    Pose.LocalTransforms[0] *= LastMeshWorld.GetRelativeTransform(WalkingMeshWorld);
    const FTransform ExitPelvis = LastPelvisWorld.GetRelativeTransform(WalkingMeshWorld);
    Overlay->StartVehicleExitBlend(MoveTemp(Pose.LocalTransforms), CharacterMesh->GetBoneIndex(RiderPelvisBone),
                                   ExitPelvis, WalkOutBlendSeconds);
    // Publish the outgoing pose in the new mesh frame before the first walking frame.
    CharacterMesh->TickAnimation(0.0f, false);
    CharacterMesh->RefreshBoneTransforms();
}

void FSDBVehicleRider::Restore(const FTransform& ExitTransform, const TOptional<FVector>& LaunchVelocity)
{
    SetSeatQueries(false);
    if (bRagdollActive) RestoreRagdollMesh();
    APawn* Character = Pawn.Get();
    if (Character)
    {
        Character->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
        Character->SetActorLocationAndRotation(ExitTransform.GetLocation(), ExitTransform.GetRotation(),
                                               false, nullptr, ETeleportType::TeleportPhysics);
        if (bRagdollActive)
            if (UCapsuleComponent* Capsule = GetCapsule()) Capsule->SetCollisionEnabled(SavedCapsuleCollision);
        Character->SetActorEnableCollision(bCollision);
    }
    if (UMoverComponent* CharacterMover = Mover.Get())
    {
        CharacterMover->bWarnOnExternalMovement = bWarnOnExternalMovement;
        if (Character)
        {
            TSharedPtr<FTeleportEffect> Teleport = MakeShared<FTeleportEffect>();
            Teleport->TargetLocation = ExitTransform.GetLocation();
            Teleport->TargetRotation = ExitTransform.Rotator();
            Teleport->bUseActorRotation = false;
            CharacterMover->QueueInstantMovementEffect(Teleport);
        }
        if (LaunchVelocity.IsSet())
        {
            TSharedPtr<FApplyVelocityEffect> Launch = MakeShared<FApplyVelocityEffect>();
            Launch->VelocityToApply = LaunchVelocity.GetValue();
            Launch->bAdditiveVelocity = false;
            Launch->ForceMovementMode = DefaultModeNames::Falling;
            CharacterMover->QueueInstantMovementEffect(Launch);
        }
        else
        {
            CharacterMover->QueueNextMode(WalkingMode);
        }
    }
    if (USkeletalMeshComponent* CharacterMesh = Mesh.Get())
    {
        CharacterMesh->VisibilityBasedAnimTickOption = SavedAnimTickOption;
        CharacterMesh->SetRelativeTransform(MeshRelativeTransform);
        if (bRagdollActive)
            if (UMoverComponent* CharacterMover = Mover.Get())
            {
                CharacterMover->SetPrimaryVisualComponent(CharacterMesh);
                CharacterMover->SetBaseVisualComponentTransform(SavedMoverVisualTransform);
            }
        if (auto* Citizen = Cast<ASDBTrafficCitizen>(Character)) Citizen->EndVehicleImpact();
        else CharacterMesh->SetAnimInstanceClass(AnimClass);
        CharacterMesh->SetDisablePostProcessBlueprint(bPostProcessDisabled);
    }
    *this = FSDBVehicleRider();
}
