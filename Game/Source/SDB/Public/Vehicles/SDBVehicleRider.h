#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimEnums.h"
#include "Components/SkeletalMeshComponent.h"
#include "MoverTypes.h"
#include "SDBVehicleRider.generated.h"

class APawn;
class UActorComponent;
class UAnimInstance;
class UAnimMontage;
class UAnimSequence;
class UAnimSingleNodeInstance;
class UCapsuleComponent;
class UPrimitiveComponent;
class UMoverComponent;
class USDBVehicleSeatMode;
class USDBWeaponOverlayAnimInstance;

/** The original character and the state to restore when it leaves a vehicle seat. */
USTRUCT()
struct FSDBVehicleRider
{
    GENERATED_BODY()

    static UCapsuleComponent* FindBoardingCapsule(APawn& Character);
    static bool CanPlaySeatClips(APawn& Character, const UAnimSequence* Enter,
                                 const UAnimSequence* Idle, const UAnimSequence* Exit);

    bool Board(APawn& Character, UPrimitiveComponent& VehicleBody, const FTransform& AnimationOrigin, UAnimSequence& Animation);
    // Capture a fresh dispatch pawn before its collision is disabled for staging.
    bool PrepareSeated(APawn& Character, UAnimSequence* StagedIdle = nullptr);
    bool StartSeated(APawn& Character, UPrimitiveComponent& VehicleBody, const FTransform& AnimationOrigin, UAnimSequence& Idle);
    void SetSeatOrigin(UPrimitiveComponent& Body, const FTransform& Origin);
    void Play(UAnimSequence& Animation, bool bLooping, double Now);
    void WalkOut(const FTransform& ExitTransform, TSubclassOf<USDBWeaponOverlayAnimInstance> OverlayClass,
                 bool bKeepWeaponLayer = false);
    void Restore(const FTransform& ExitTransform, const TOptional<FVector>& LaunchVelocity = {});
    bool BeginRagdoll(UActorComponent& RecoveryTick, const FTransform& ExitTransform, const FVector& LaunchVelocity,
                      TOptional<float> ReleasePosition, UAnimMontage* FaceDown, UAnimMontage* FaceUp, double Now,
                      const FVector& ImpactDirection = FVector::ZeroVector);
    bool BeginImpactRagdoll(UActorComponent& RecoveryTick, APawn& Character, const FVector& LaunchVelocity,
                            const FVector& ImpactDirection, UAnimMontage* FaceDown, UAnimMontage* FaceUp, double Now);
    void AddRagdollVelocity(const FVector& Velocity);
    bool TryBeginGetUp(double Now);
    bool TickGetUp(double Now);
    const FTransform& GetRecoveryTransform() const { return RecoveryTransform; }
    USkeletalMeshComponent* GetBodyMesh() const { return Mesh.Get(); }
    UCapsuleComponent* GetCapsule() const;
    bool IsValid() const { return Pawn.IsValid() && Mesh.IsValid() && (Mover.IsValid() || StreetCapsule.IsValid()); }
    bool IsAnimating(double Now) const;
    float BoardingTime() const;
    double GetAnimationTime(double Now) const { return Now - AnimationStart; }

    TWeakObjectPtr<APawn> Pawn;
    FTransform EntryTransform;

private:
    UPROPERTY(Transient) TSubclassOf<UAnimInstance> AnimClass;
    UPROPERTY(Transient) TObjectPtr<UAnimMontage> FaceDownGetUp;
    UPROPERTY(Transient) TObjectPtr<UAnimMontage> FaceUpGetUp;
    UPROPERTY(Transient) TObjectPtr<UAnimMontage> ActiveGetUp;
    TWeakObjectPtr<UAnimSingleNodeInstance> BoardingAnimation;
    TWeakObjectPtr<USkeletalMeshComponent> Mesh;
    TWeakObjectPtr<UMoverComponent> Mover;
    TWeakObjectPtr<UCapsuleComponent> StreetCapsule;
    TWeakObjectPtr<USDBVehicleSeatMode> SeatMode;
    TWeakObjectPtr<UActorComponent> RecoveryTickPrerequisite;
    TWeakObjectPtr<USceneComponent> MeshParent;
    FName MeshSocket;
    FTransform MeshRelativeTransform;
    FTransform SavedMoverVisualTransform;
    FTransform RecoveryTransform;
    FTransform GetUpMeshStart;
    FTransform GetUpAnchorStart;
    FName WalkingMode;
    FName SavedMeshCollisionProfile;
    FCollisionResponseContainer SavedMeshCollisionResponses;
    ECollisionEnabled::Type SavedCapsuleCollision = ECollisionEnabled::NoCollision;
    ECollisionEnabled::Type SavedMeshCollision = ECollisionEnabled::NoCollision;
    ECollisionChannel SavedMeshObjectType = ECC_Pawn;
    EPhysicsTransformUpdateMode::Type SavedPhysicsTransformMode = EPhysicsTransformUpdateMode::SimulationUpatesComponentTransform;
    EKinematicBonesUpdateToPhysics::Type SavedKinematicBonesMode = EKinematicBonesUpdateToPhysics::SkipSimulatingBones;
    ERootMotionMode::Type SavedRootMotionMode = ERootMotionMode::RootMotionFromMontagesOnly;
    EVisibilityBasedAnimTickOption SavedAnimTickOption{};
    double AnimationStart = 0.0;
    double AnimationEnd = 0.0;
    bool bCollision = true;
    bool bSeatQueries = false;
    void SetSeatQueries(bool bEnable);
    bool bPostProcessDisabled = false;
    bool bWarnOnExternalMovement = false;
    bool bRagdollActive = false;
    bool bSavedPauseAnims = false;
    bool bSavedUpdateMeshWhenKinematic = false;
    double RagdollStarted = 0.0;
    double SettledSince = -1.0;
    double NextLandingCheck = 0.;
    double RestWindowStart = -1.;
    FVector RestPelvis = FVector::ZeroVector;
    FVector RestHead = FVector::ZeroVector;

    bool CaptureCharacter(APawn& Character);
    void EnterSeat(APawn& Character, UPrimitiveComponent& VehicleBody, const FTransform& Seat);
    void PublishSeatPose();
    void RestoreRagdollMesh();
};
