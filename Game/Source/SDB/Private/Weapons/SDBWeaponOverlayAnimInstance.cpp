#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#include "AI/SDBEnemyComponent.h"
#include "AI/SDBEnemyCover.h"
#include "Combat/SDBHealthComponent.h"
#include "Combat/SDBFightComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNode_LinkedInputPose.h"
#include "Animation/AnimSequence.h"
#include "AnimationRuntime.h"
#include "AnimNodes/AnimNode_LayeredBoneBlend.h"
#include "AnimNodes/AnimNode_SequenceEvaluator.h"
#include "AnimNodes/AnimNode_TwoWayBlend.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "Components/SkeletalMeshComponent.h"
#include "BonePose.h"
#include "Engine/World.h"
#include "TwoBoneIK.h"
#include "MoverComponent.h"
#include "Components/CapsuleComponent.h"
#include "Vehicles/SDBVehiclePose.h"
#include "Vehicles/SDBPassengerWindowPose.h"

namespace
{
constexpr float PistolEquipReturnSeconds = .35f;
constexpr float PistolEquipReturnLeadSeconds = .12f;
constexpr float PistolAimReturnSeconds = .35f;
constexpr float AimCorrectionResponseSeconds = .06f;
constexpr float AimCorrectionMaxDegreesPerSecond = 240.f;
constexpr double CameraOnlyDepthCm = 100.;
constexpr double FullParallaxDepthCm = 170.;

// Explicit-time evaluators deliberately do not execute Lyra notifies or root motion.
struct FSDBWeaponPose : FAnimNode_Base
{
    FAnimNode_SequenceEvaluator_Standalone Idle, Moving, Aim, Action, Fire;
    FAnimNode_TwoWayBlend MovingBlend, AimBlend, ReadyBlend, ActionBlend;
    float FireWeight = 0.f;
    bool bMeshSpaceFire = true;

    FSDBWeaponPose()
    {
        MovingBlend.A.SetLinkNode(&Idle);
        MovingBlend.B.SetLinkNode(&Moving);
        AimBlend.A.SetLinkNode(&MovingBlend);
        AimBlend.B.SetLinkNode(&Aim);
        ReadyBlend.A.SetLinkNode(&AimBlend);
        ActionBlend.A.SetLinkNode(&ReadyBlend);
        ActionBlend.B.SetLinkNode(&Action);
    }
    virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override
    {
        ActionBlend.Initialize_AnyThread(Context);
        Fire.Initialize_AnyThread(Context);
    }
    virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override
    {
        ActionBlend.CacheBones_AnyThread(Context);
        Fire.CacheBones_AnyThread(Context);
    }
    virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override
    {
        ActionBlend.Update_AnyThread(Context);
        if (FireWeight > 0.f && Fire.GetSequence()) Fire.Update_AnyThread(Context.FractionalWeight(FireWeight));
    }
    virtual void Evaluate_AnyThread(FPoseContext& Output) override
    {
        ActionBlend.Evaluate_AnyThread(Output);
    }
    void ApplyFire(FPoseContext& Output, float Weight)
    {
        if (Weight > ZERO_ANIMWEIGHT_THRESH && Fire.GetSequence())
        {
            FPoseContext Additive(Output, true);
            Fire.Evaluate_AnyThread(Additive);
            FAnimationPoseData BaseData(Output);
            const FAnimationPoseData AdditiveData(Additive);
            if (bMeshSpaceFire) FAnimationRuntime::AccumulateMeshSpaceRotationAdditiveToLocalPose(BaseData, AdditiveData, Weight);
            else FAnimationRuntime::AccumulateLocalSpaceAdditivePose(BaseData, AdditiveData, Weight);
            Output.Pose.NormalizeRotations();
        }
    }
};

// The source performances share a hold pose. Point ends where Shoot starts.
// Keep these groups in clockwise order so the last sector blends back to front.
enum ESeatedClip : int32
{
    Draw, Hold, Stow, PointFront, PointRight, PointBack, PointLeft,
    ShootFront, ShootRight, ShootBack, ShootLeft, SeatedClipCount
};
constexpr const TCHAR* SeatedNames[] = {
    TEXT("Equip"), TEXT("Hold_Idle"), TEXT("Unequip"),
    TEXT("Point_Front"), TEXT("Point_Right"), TEXT("Point_Back"), TEXT("Point_Left"),
    TEXT("Shoot_Front"), TEXT("Shoot_Right"), TEXT("Shoot_Back"), TEXT("Shoot_Left")
};
static_assert(UE_ARRAY_COUNT(SeatedNames) == SeatedClipCount);

struct FSeatedPerformance
{
    const UAnimSequence* First = nullptr;
    const UAnimSequence* Second = nullptr;
    float DirectionBlend = 0.f;
    float Phase = 0.f;
    float Weight = 0.f;
    float Raise = 0.f;
    float Yaw = 0.f;
    float IdleTime = 0.f;
    FName EvaluatedClip;
    bool bShooting = false;

    void Update(const TArray<TObjectPtr<UAnimSequence>>& Clips, const USDBWeaponComponent& Combat,
                bool bAim, float TargetYaw, float Age, float Dt)
    {
        First = Second = nullptr;
        bShooting = false;
        if (!ensureMsgf(Clips.Num() == SeatedClipCount, TEXT("Expected %d seated clips, got %d"), SeatedClipCount, Clips.Num()) || !Clips[Hold]) return;
        const auto State = Combat.WeaponState;
        const bool bDraw = State == ESDBWeaponState::Equipping;
        const bool bStow = State == ESDBWeaponState::Holstering;
        const auto* Definition = Combat.GetDefinition();
        if (State == ESDBWeaponState::Holstered || !Definition)
        {
            Weight = Raise = IdleTime = 0.f;
            return;
        }
        if (bDraw || bStow)
        {
            const float Duration = Definition->EquipAnimation ? Definition->EquipAnimation->GetPlayLength() : .5f;
            const float Progress = FMath::Clamp(Combat.GetActionPlaybackTime() / FMath::Max(.2f, Duration), 0.f, 1.f);
            First = Clips[bDraw ? Draw : Stow];
            Phase = bDraw ? Progress : 1.f - Progress;
            Weight = FMath::SmoothStep(0.f, .18f, Progress);
            Raise = IdleTime = 0.f;
            return;
        }
        UpdateReady(Clips, bAim, TargetYaw, Age, Dt);
    }

    void UpdateReady(const TArray<TObjectPtr<UAnimSequence>>& Clips, bool bAim, float TargetYaw, float Age, float Dt)
    {
        First = Second = nullptr;
        bShooting = false;
        if (Clips.Num() != SeatedClipCount || !Clips[Hold]) return;
        if (bAim) Yaw = TargetYaw;
        // Most of Point's motion is in the first half. Reverse it on aim release.
        Raise = FMath::FInterpConstantTo(Raise, bAim ? 1.f : 0.f, Dt, 3.f);
        Weight = FMath::FInterpConstantTo(Weight, 1.f, Dt, 6.f);
        if (Raise <= ZERO_ANIMWEIGHT_THRESH)
        {
            First = Clips[Hold];
            IdleTime = FMath::Fmod(IdleTime + Dt, First->GetPlayLength());
            Phase = IdleTime / First->GetPlayLength();
            return;
        }

        const float Sector = FRotator::ClampAxis(Yaw) / 90.f;
        const int32 Index = FMath::FloorToInt(Sector) % 4;
        DirectionBlend = FMath::Frac(Sector);
        const UAnimSequence* Shot = Clips[ShootFront + Index];
        bShooting = bAim && Shot && Age >= 0.f && Age < Shot->GetPlayLength();
        const int32 Base = bShooting ? ShootFront : PointFront;
        First = Clips[Base + Index];
        Second = Clips[Base + (Index + 1) % 4];
        Phase = bShooting ? Age / Shot->GetPlayLength() : Raise;
    }

    void Sample(FPoseContext& Result) const
    {
        FAnimationPoseData Data(Result);
        First->GetAnimationPose(Data, FAnimExtractContext(double(Phase) * First->GetPlayLength()));
        if (!Second || DirectionBlend <= ZERO_ANIMWEIGHT_THRESH) return;
        FPoseContext Adjacent(Result);
        FAnimationPoseData Other(Adjacent);
        Second->GetAnimationPose(Other, FAnimExtractContext(double(Phase) * Second->GetPlayLength()));
        for (const FCompactPoseBoneIndex Bone : Result.Pose.ForEachBoneIndex())
        {
            const FTransform A = Result.Pose[Bone];
            Result.Pose[Bone].Blend(A, Adjacent.Pose[Bone], DirectionBlend);
        }
        Result.Pose.NormalizeRotations();
    }
};

struct FSDBWeaponOverlayProxy : FAnimInstanceProxy
{
    bool bNativeGraphInitialized = false;
    FSDBWeaponPose Weapon;
    FAnimNode_LayeredBoneBlend UpperBody;
    FBoneReference AimSpine, AimHand, CarryRoot, HitNeck;
    FBoneReference PistolUpper[2], PistolLower[2], PistolHand[2];
    FVector AimTargetCS = FVector::ForwardVector * 10000.f;
    FVector PlayerViewCS = FVector::ZeroVector;
    FQuat SmoothedAimCorrection = FQuat::Identity;
    uint64 AimUpdateSerial = 0;
    uint64 LastAimFilterSerial = MAX_uint64;
    uint64 LastFirePoseSerial = MAX_uint64;
    bool bAimRequested = false;
    bool bFirePoseReady = false;
    FTransform GripTransform;
    UAnimSequence* RetainedAction = nullptr;
    FSDBFightPose Fight;
    float RetainedActionEndTime = 0.f;
    ESDBWeaponState PreviousState = ESDBWeaponState::Holstered;
    int32 PreviousWeaponIndex = INDEX_NONE;
    uint32 PreviousActionRevision = 0;
    FCompactHeapPose PreviousOutput, TransitionFrom, PistolAimReturnFrom;
    TArray<uint8> TransitionMask;
    TArray<float> FireMask;
    uint16 HistoryBoneSerial = 0;
    bool bHasPreviousOutput = false;
    bool bPendingTransition = false;
    bool bTransitionActive = false;
    float TransitionElapsed = 0.f;
    float TransitionDuration = .24f;
    float RequestedTransitionDuration = .24f;
    float FrameDeltaSeconds = 0.f;
    float PistolEquipReturnElapsed = PistolEquipReturnSeconds;
    float PistolAimReturnElapsed = PistolAimReturnSeconds;
    float PistolAimReturnStartWeight = 0.f;
    bool bPistolAimReturning = false;
    bool bHasPistolAimReturnPose = false;
    bool bPistolAimActive = false;
    bool bIsPistol = false;
    float PistolGripWeight = 0.f;
    TArray<FCompactPoseBoneIndex> GripBones;
    bool bArmsOnlyLayer = false;
    bool bLongGunDrawToCarry = false;
    float LocomotionTorsoError = 0.f;
    FVector PistolDownCS = -FVector::UpVector;
    FVector PistolForwardCS = FVector::ForwardVector;
    bool bSeatedPistol = false;
    bool bSeatedAimRequested = false;
    FSeatedPerformance Seated;
    FBoneReference CoverPelvis;
    const UAnimSequence* CoverClip = nullptr;
    FSDBCoverSample CoverSample{false, 0.f};
    float CoverWeight = 0.f;
    bool bLowCover = false;
    bool bPassengerRifle = false;
    FSDBPassengerWindowPose WindowPose;
    float GroundWeight = 0.f;
    FPlane SlideGround = FPlane(0,0,1,0);
    using EHitZone = USDBHealthComponent::EHitZone;
    EHitZone HitZone = EHitZone::Torso;
    FBoneReference HitThigh[2], HitCalf[2], StompFoot;
    FVector HitReactionCS = FVector::ZeroVector;
    FVector HitUpCS = FVector::UpVector;
    TArray<FTransform> VehicleExitPose;
    FTransform VehicleExitPelvis = FTransform::Identity;
    int32 VehicleExitPelvisIndex = INDEX_NONE;
    double VehicleExitBlendStart = 0.0;
    float VehicleExitBlendSeconds = 0.f;
    float VehicleExitBlendAlpha = 1.f;

    // Separate from the gun history, which is captured before the fight layer.
    struct FFightBone
    {
        FTransform Previous, Last, From;
        FVector Travel;
        FQuat Turn;
    };
    TArray<FFightBone> FightBones;
    double FightStarted = -1.;
    float FightBlendAge = 0.f;
    float FightLastDelta = 0.f;
    float FightSourceDelta = 0.f;
    float LastStanceTime = 0.f;

    explicit FSDBWeaponOverlayProxy(UAnimInstance* Instance) : FAnimInstanceProxy(Instance)
    {
        AimSpine.BoneName = TEXT("spine_03");
        CoverPelvis.BoneName = TEXT("pelvis");
        AimHand.BoneName = TEXT("hand_r");
        CarryRoot.BoneName = TEXT("spine_01");
        HitNeck.BoneName = TEXT("neck_01");
        StompFoot.BoneName = TEXT("foot_r");
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const TCHAR* Suffix = Side == 0 ? TEXT("r") : TEXT("l");
            HitThigh[Side].BoneName = FName(*FString::Printf(TEXT("thigh_%s"), Suffix));
            HitCalf[Side].BoneName = FName(*FString::Printf(TEXT("calf_%s"), Suffix));
            PistolUpper[Side].BoneName = FName(*FString::Printf(TEXT("upperarm_%s"), Suffix));
            PistolLower[Side].BoneName = FName(*FString::Printf(TEXT("lowerarm_%s"), Suffix));
            PistolHand[Side].BoneName = FName(*FString::Printf(TEXT("hand_%s"), Suffix));
        }
        UpperBody.AddPose();
        UpperBody.BlendPoses[0].SetLinkNode(&Weapon);
        UpperBody.BlendWeights[0] = 0.f;
        FBranchFilter Spine;
        Spine.BoneName = TEXT("spine_01");
        Spine.BlendDepth = 3;
        UpperBody.LayerSetup[0].BranchFilters.Add(Spine);
        UpperBody.bMeshSpaceRotationBlend = true;
        UpperBody.bBlendRootMotionBasedOnRootBone = true;
    }
    virtual void Initialize(UAnimInstance* Instance) override
    {
        FAnimInstanceProxy::Initialize(Instance);
        FightBones.Reset();
        bNativeGraphInitialized = false;
        bHasPreviousOutput = false;
        bPendingTransition = false;
        bTransitionActive = false;
        bLongGunDrawToCarry = false;
        PistolEquipReturnElapsed = PistolEquipReturnSeconds;
        PistolAimReturnElapsed = PistolAimReturnSeconds;
        PistolAimReturnStartWeight = 0.f;
        bPistolAimReturning = false;
        bHasPistolAimReturnPose = false;
        SmoothedAimCorrection = FQuat::Identity;
        AimUpdateSerial = 0;
        LastAimFilterSerial = MAX_uint64;
        LastFirePoseSerial = MAX_uint64;
        bFirePoseReady = false;
        bAimRequested = false;
        bSeatedPistol = bSeatedAimRequested = bPassengerRifle = false;
        WindowPose = {};
        Seated = {};
        CoverWeight = 0.f;
        CoverClip = nullptr;
        TransitionMask.Reset();
    }
    virtual FAnimNode_Base* GetCustomRootNode() override { return &UpperBody; }
    virtual void GetCustomNodes(TArray<FAnimNode_Base*>& Nodes) override
    {
        Nodes.Append({&Weapon.Idle, &Weapon.Moving, &Weapon.Aim, &Weapon.Action, &Weapon.Fire,
            &Weapon.MovingBlend, &Weapon.AimBlend, &Weapon.ReadyBlend, &Weapon.ActionBlend, &Weapon, &UpperBody});
    }
    // The two-node Blueprint supplies the engine's supported post-process input
    // registration. All weapon evaluation and blending remains native.
    virtual void UpdateAnimationNode(const FAnimationUpdateContext& Context) override
    {
        if (!bNativeGraphInitialized) return;
        UpperBody.Update_AnyThread(Context);
    }
    virtual void CacheBones() override
    {
        FAnimInstanceProxy::CacheBones();
        if (bNativeGraphInitialized) UpperBody.CacheBones_AnyThread(FAnimationCacheBonesContext(this));
        AimSpine.Initialize(GetRequiredBones());
        CoverPelvis.Initialize(GetRequiredBones());
        AimHand.Initialize(GetRequiredBones());
        CarryRoot.Initialize(GetRequiredBones());
        HitNeck.Initialize(GetRequiredBones());
        StompFoot.Initialize(GetRequiredBones());
        for (int32 Side = 0; Side < 2; ++Side)
        {
            HitThigh[Side].Initialize(GetRequiredBones());
            HitCalf[Side].Initialize(GetRequiredBones());
            PistolUpper[Side].Initialize(GetRequiredBones());
            PistolLower[Side].Initialize(GetRequiredBones());
            PistolHand[Side].Initialize(GetRequiredBones());
        }
    }
    virtual bool Evaluate(FPoseContext& Output) override
    {
        bFirePoseReady = false;
        if (!bNativeGraphInitialized) return false;
        UpperBody.Evaluate_AnyThread(Output);
        if (GroundWeight > 0.f) AlignSlide(Output);
        if (bSeatedPistol)
        {
            FightBones.Reset();
            EvaluateSeatedPistol(Output);
            ApplyHitReaction(Output);
            return true;
        }
        if (bLongGunDrawToCarry && Weapon.ActionBlend.Alpha < 1.f - ZERO_ANIMWEIGHT_THRESH)
        {
            // The actual carry target keeps the live GASP torso and uses only
            // the rifle arms. Return to that target before the draw ends,
            // rather than fading to a frozen rifle chest then changing masks.
            FPoseContext Locomotion(Output);
            UpperBody.BasePose.Evaluate(Locomotion);
            const FBoneContainer& CarryBones = Output.Pose.GetBoneContainer();
            for (const TCHAR* Name : {TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"), TEXT("neck_01"), TEXT("head")})
            {
                FBoneReference Reference;
                Reference.BoneName = Name;
                Reference.Initialize(CarryBones);
                if (!Reference.IsValidToEvaluate(CarryBones)) continue;
                const FCompactPoseBoneIndex Index = Reference.GetCompactPoseIndex(CarryBones);
                const FTransform Current = Output.Pose[Index];
                Output.Pose[Index].Blend(Current, Locomotion.Pose[Index], 1.f - Weapon.ActionBlend.Alpha);
            }
            Output.Pose.NormalizeRotations();
        }
        if (bPassengerRifle)
            WindowPose.Apply(Output, UpperBody.BlendWeights[0] * (1.f - Weapon.ActionBlend.Alpha));
        const float Alpha = Weapon.AimBlend.Alpha * UpperBody.BlendWeights[0] * (1.f - Weapon.ActionBlend.Alpha);
        const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
        // The rifle's two-handed ADS needs to solve against the displaced
        // torso, before applying its existing aim correction and recoil.
        const bool bRifleCover = CoverWeight > ZERO_ANIMWEIGHT_THRESH && !bIsPistol &&
            EvaluateCover(Output, nullptr);
        const bool bConstrainPistol = bPistolAimActive && !bPistolAimReturning && Weapon.ActionBlend.Alpha <= ZERO_ANIMWEIGHT_THRESH &&
            UpperBody.BlendWeights[0] > ZERO_ANIMWEIGHT_THRESH && AimSpine.IsValidToEvaluate(Bones) &&
            PistolUpper[0].IsValidToEvaluate(Bones) && PistolUpper[1].IsValidToEvaluate(Bones) &&
            PistolLower[0].IsValidToEvaluate(Bones) && PistolLower[1].IsValidToEvaluate(Bones) &&
            PistolHand[0].IsValidToEvaluate(Bones) && PistolHand[1].IsValidToEvaluate(Bones);
        FPoseContext PistolTarget(Output);
        FTransform PistolAimHandInSpine;
        const bool bStablePistolAim = bIsPistol && Weapon.Aim.GetSequence() &&
            AimSpine.IsValidToEvaluate(Bones) && AimHand.IsValidToEvaluate(Bones);
        if (bStablePistolAim)
        {
            Weapon.Aim.Evaluate_AnyThread(PistolTarget);
            FCSPose<FCompactPose> TargetCS;
            TargetCS.InitPose(PistolTarget.Pose);
            PistolAimHandInSpine = TargetCS.GetComponentSpaceTransform(AimHand.GetCompactPoseIndex(Bones)).
                GetRelativeTransform(TargetCS.GetComponentSpaceTransform(AimSpine.GetCompactPoseIndex(Bones)));
        }
        if (Alpha > ZERO_ANIMWEIGHT_THRESH && AimSpine.IsValidToEvaluate(Bones) && AimHand.IsValidToEvaluate(Bones))
        {
            FCSPose<FCompactPose> CSPose;
            // UE 5.8's conversion writes the destination root before moving the
            // result, so its destination must retain a populated pose buffer.
            CSPose.InitPose(Output.Pose);
            const FCompactPoseBoneIndex SpineIndex = AimSpine.GetCompactPoseIndex(Bones);
            const FTransform OriginalSpine = CSPose.GetComponentSpaceTransform(SpineIndex);
            // A pillar between the camera and the hands can place the screen-center
            // hit behind the pose. Use signed view depth from the uncorrected spine
            // so the moving hands cannot feed back into the blend during iteration.
            const double TargetWeight = PlayerViewCS.IsZero() ? 1. : FMath::SmoothStep(
                CameraOnlyDepthCm, FullParallaxDepthCm,
                FVector::DotProduct(AimTargetCS - OriginalSpine.GetLocation(), PlayerViewCS));
            // Rotating the torso also moves the gun origin. Iterate against the
            // updated origin so close targets (especially the ground) converge.
            for (int32 Iteration = 0; Iteration < 4; ++Iteration)
            {
                // Aim against the complete aiming pose, not the lowered hand
                // midway through entry and not the recoiling fire pose.
                const FTransform Hand = bStablePistolAim
                    ? PistolAimHandInSpine * CSPose.GetComponentSpaceTransform(SpineIndex)
                    : CSPose.GetComponentSpaceTransform(AimHand.GetCompactPoseIndex(Bones));
                const FTransform Gun = GripTransform * Hand;
                const FVector Forward = Gun.GetRotation().GetForwardVector();
                const FVector ToTarget = (AimTargetCS - Gun.GetLocation()).GetSafeNormal(UE_SMALL_NUMBER, Forward);
                const FVector Desired = TargetWeight >= 1. ? ToTarget :
                    FMath::Lerp(PlayerViewCS, ToTarget, TargetWeight).GetSafeNormal(UE_SMALL_NUMBER, PlayerViewCS);
                const FQuat Correction = FQuat::FindBetweenNormals(Forward, Desired);
                FTransform Spine = CSPose.GetComponentSpaceTransform(SpineIndex);
                FQuat TotalCorrection = (Correction * Spine.GetRotation() * OriginalSpine.GetRotation().Inverse()).GetNormalized();
                // Clamp the total turn, not each iteration; Mover turns the body
                // on large yaw changes without twisting the torso through 180.
                const float Angle = TotalCorrection.GetAngle();
                if (Angle > FMath::DegreesToRadians(80.f))
                    TotalCorrection = FQuat::Slerp(FQuat::Identity, TotalCorrection, FMath::DegreesToRadians(80.f) / Angle);
                // Solve the complete correction first. Filtering world target
                // positions would take too long on sky-to-near-object jumps.
                Spine.SetRotation((TotalCorrection * OriginalSpine.GetRotation()).GetNormalized());
                const FBoneTransform Adjusted(SpineIndex, Spine);
                CSPose.SafeSetCSBoneTransforms(MakeArrayView(&Adjusted, 1));
            }
            const FQuat DesiredCorrection = (CSPose.GetComponentSpaceTransform(SpineIndex).GetRotation() *
                OriginalSpine.GetRotation().Inverse()).GetNormalized();
            if (LastAimFilterSerial != AimUpdateSerial)
            {
                const float Delta = FMath::Max(0.f, FrameDeltaSeconds);
                const float Distance = SmoothedAimCorrection.AngularDistance(DesiredCorrection);
                float Blend = 1.f - FMath::Exp(-Delta / AimCorrectionResponseSeconds);
                if (Distance > UE_SMALL_NUMBER)
                    Blend = FMath::Min(Blend, FMath::DegreesToRadians(AimCorrectionMaxDegreesPerSecond) * Delta / Distance);
                SmoothedAimCorrection = FQuat::Slerp(SmoothedAimCorrection, DesiredCorrection, Blend).GetNormalized();
                LastAimFilterSerial = AimUpdateSerial;
            }
            FTransform SmoothedSpine = OriginalSpine;
            SmoothedSpine.SetRotation((FQuat::Slerp(FQuat::Identity, SmoothedAimCorrection, Alpha) *
                OriginalSpine.GetRotation()).GetNormalized());
            const FBoneTransform SmoothedBone(SpineIndex, SmoothedSpine);
            CSPose.SafeSetCSBoneTransforms(MakeArrayView(&SmoothedBone, 1));
            FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(CSPose), Output.Pose);
            Output.Pose.NormalizeRotations();
        }
        else
        {
            SmoothedAimCorrection = FQuat::Identity;
            LastAimFilterSerial = MAX_uint64;
        }
        // Blend from the last rendered pose, after directional aiming too.
        // Only the spine subtree participates; GASP legs/root stay untouched.
        const uint16 Serial = Bones.GetSerialNumber();
        const int32 NumBones = Output.Pose.GetNumBones();
        if (HistoryBoneSerial != Serial || TransitionMask.Num() != NumBones)
        {
            FightBones.Reset();
            bHasPreviousOutput = false;
            bHasPistolAimReturnPose = false;
            bTransitionActive = false;
            HistoryBoneSerial = Serial;
            TransitionMask.Init(0, NumBones);
            FireMask.Init(0.f, NumBones);
            GripBones.Reset();
            if (PistolHand[0].IsValidToEvaluate(Bones))
            {
                const auto Hand = PistolHand[0].GetCompactPoseIndex(Bones);
                for (const auto Bone : Output.Pose.ForEachBoneIndex())
                    if (Bones.BoneIsChildOf(Bone, Hand)) GripBones.Add(Bone);
            }
            if (CarryRoot.IsValidToEvaluate(Bones))
            {
                const FCompactPoseBoneIndex RootIndex = CarryRoot.GetCompactPoseIndex(Bones);
                for (int32 Index = 0; Index < NumBones; ++Index)
                {
                    int32 Depth = 1;
                    for (FCompactPoseBoneIndex Ancestor(Index); Ancestor != INDEX_NONE; Ancestor = Output.Pose.GetParentBoneIndex(Ancestor), ++Depth)
                        if (Ancestor == RootIndex)
                        {
                            TransitionMask[Index] = 1;
                            FireMask[Index] = FMath::Min(1.f, Depth / 3.f);
                            break;
                        }
                }
            }
        }
        if (Weapon.FireWeight > ZERO_ANIMWEIGHT_THRESH)
        {
            // Solving aim against an already recoiling weapon counter-rotates
            // the torso and pushes both hands down. Aim the stable pose first,
            // then add recoil, restricted to the same spine branch as the layer.
            FPoseContext Recoiled(Output);
            Recoiled.Pose.CopyBonesFrom(Output.Pose);
            Recoiled.Curve = Output.Curve;
            Weapon.ApplyFire(Recoiled, Weapon.FireWeight * UpperBody.BlendWeights[0] * (1.f - Weapon.ReadyBlend.Alpha));
            for (int32 Index = 0; Index < NumBones; ++Index)
            {
                if (FireMask[Index] <= 0.f) continue;
                const FCompactPoseBoneIndex Bone(Index);
                const FTransform Base = Output.Pose[Bone];
                Output.Pose[Bone].Blend(Base, Recoiled.Pose[Bone], FireMask[Index]);
            }
            Output.Pose.NormalizeRotations();
        }
        if (bConstrainPistol)
        {
            // Local joint slerps trace outward arcs even if the endpoints are
            // correct. Interpolate hands/elbows in component space instead.
            // Targets come from the configured ADS and fire clips, not offsets.
            Weapon.ApplyFire(PistolTarget, Weapon.FireWeight * UpperBody.BlendWeights[0]);
            FPoseContext Locomotion(Output);
            UpperBody.BasePose.Evaluate(Locomotion);
            FCSPose<FCompactPose> TargetCS, BaseCS, FinalCS;
            TargetCS.InitPose(PistolTarget.Pose);
            BaseCS.InitPose(Locomotion.Pose);
            FinalCS.InitPose(Output.Pose);
            const FCompactPoseBoneIndex SpineIndex = AimSpine.GetCompactPoseIndex(Bones);
            const FTransform TargetSpine = TargetCS.GetComponentSpaceTransform(SpineIndex);
            const FTransform FinalSpine = FinalCS.GetComponentSpaceTransform(SpineIndex);
            const float Progress = UpperBody.BlendWeights[0];
            TArray<FBoneTransform, TInlineAllocator<6>> Adjusted;
            for (int32 Side = 0; Side < 2; ++Side)
            {
                const FCompactPoseBoneIndex UpperIndex = PistolUpper[Side].GetCompactPoseIndex(Bones);
                const FCompactPoseBoneIndex LowerIndex = PistolLower[Side].GetCompactPoseIndex(Bones);
                const FCompactPoseBoneIndex HandIndex = PistolHand[Side].GetCompactPoseIndex(Bones);
                const FTransform DesiredHand = TargetCS.GetComponentSpaceTransform(HandIndex).GetRelativeTransform(TargetSpine) * FinalSpine;
                const FTransform DesiredElbow = TargetCS.GetComponentSpaceTransform(LowerIndex).GetRelativeTransform(TargetSpine) * FinalSpine;
                const FTransform BaseHand = BaseCS.GetComponentSpaceTransform(HandIndex);
                const FVector Effector = FMath::Lerp(BaseHand.GetLocation(), DesiredHand.GetLocation(), Progress);
                FTransform Upper = FinalCS.GetComponentSpaceTransform(UpperIndex);
                FTransform Lower = FinalCS.GetComponentSpaceTransform(LowerIndex);
                FTransform Hand = FinalCS.GetComponentSpaceTransform(HandIndex);
                const float ArmLength = (Upper.GetLocation() - Lower.GetLocation()).Size() + (Lower.GetLocation() - Hand.GetLocation()).Size();
                // During lifting, keep the bend plane below the shoulder.
                // Interpolating elbow positions can put the pole almost on the
                // shoulder-to-hand line, flipping the bend plane out sideways.
                const FVector LoweredPole = Upper.GetLocation() + (PistolDownCS - PistolForwardCS * .2f) * ArmLength * 2.f;
                const FVector Pole = FMath::Lerp(LoweredPole, DesiredElbow.GetLocation(), Progress * Progress);
                AnimationCore::SolveTwoBoneIK(Upper, Lower, Hand, Pole, Effector, false, 1., 1.);
                Hand.SetRotation(FQuat::Slerp(BaseHand.GetRotation(), DesiredHand.GetRotation(), Progress).GetNormalized());
                Adjusted.Emplace(UpperIndex, Upper);
                Adjusted.Emplace(LowerIndex, Lower);
                Adjusted.Emplace(HandIndex, Hand);
            }
            Adjusted.Sort([](const FBoneTransform& A, const FBoneTransform& B) { return A.BoneIndex < B.BoneIndex; });
            FinalCS.SafeSetCSBoneTransforms(Adjusted);
            FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(FinalCS), Output.Pose);
            Output.Pose.NormalizeRotations();
        }
        if (bPistolAimReturning && bHasPreviousOutput)
        {
            if (!bHasPistolAimReturnPose)
            {
                PistolAimReturnFrom.SetBoneContainer(&Bones);
                PistolAimReturnFrom.CopyBonesFrom(PreviousOutput);
                bHasPistolAimReturnPose = true;
            }
            // One complete upper-body crossfade. A changing two-bone pole can
            // spin an elbow midway through lowering; blend the last rendered
            // arm joints directly to the continuously evaluated GASP instead.
            FPoseContext Locomotion(Output);
            UpperBody.BasePose.Evaluate(Locomotion);
            const float Remaining = PistolAimReturnStartWeight > ZERO_ANIMWEIGHT_THRESH
                ? UpperBody.BlendWeights[0] / PistolAimReturnStartWeight : 0.f;
            for (int32 Index = 0; Index < NumBones; ++Index)
            {
                if (!TransitionMask[Index]) continue;
                const FCompactPoseBoneIndex Bone(Index);
                Output.Pose[Bone].Blend(PistolAimReturnFrom[Bone], Locomotion.Pose[Bone], 1.f - Remaining);
            }
            Output.Pose.NormalizeRotations();
        }
        else bHasPistolAimReturnPose = false;
        if (bPendingTransition && bHasPreviousOutput)
        {
            TransitionFrom.SetBoneContainer(&Bones);
            TransitionFrom.CopyBonesFrom(PreviousOutput);
            TransitionElapsed = 0.f;
            TransitionDuration = RequestedTransitionDuration;
            bTransitionActive = true;
        }
        bPendingTransition = false;
        if (bTransitionActive)
        {
            const float T = FMath::Clamp(TransitionElapsed / TransitionDuration, 0.f, 1.f);
            const float Blend = T * T * (3.f - 2.f * T);
            for (int32 Index = 0; Index < NumBones; ++Index)
            {
                if (!TransitionMask[Index]) continue;
                const FCompactPoseBoneIndex Bone(Index);
                const FTransform Target = Output.Pose[Bone];
                Output.Pose[Bone].Blend(TransitionFrom[Bone], Target, Blend);
            }
            TransitionElapsed += FrameDeltaSeconds;
            if (TransitionElapsed >= TransitionDuration) bTransitionActive = false;
        }
        // Relaxed carry removes the spine branch, including its finger tracks.
        // Fill only the missing grip contribution, retaining action and recoil animation.
        if (bStablePistolAim && PistolGripWeight > ZERO_ANIMWEIGHT_THRESH)
        {
            const float Authored = UpperBody.BlendWeights[0] *
                (1.f - Weapon.ReadyBlend.Alpha * (1.f - Weapon.ActionBlend.Alpha));
            const float Weight = PistolGripWeight * (1.f - Authored);
            for (const auto Bone : GripBones)
                Output.Pose[Bone].SetRotation(FQuat::Slerp(Output.Pose[Bone].GetRotation(),
                    PistolTarget.Pose[Bone].GetRotation(), Weight));
        }
        PreviousOutput.SetBoneContainer(&Bones);
        PreviousOutput.CopyBonesFrom(Output.Pose);
        bHasPreviousOutput = true;
        LocomotionTorsoError = 0.f;
        if (bArmsOnlyLayer && !bTransitionActive)
        {
            FPoseContext Locomotion(Output);
            UpperBody.BasePose.Evaluate(Locomotion);
            for (const TCHAR* Name : {TEXT("pelvis"), TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"), TEXT("neck_01"), TEXT("head")})
            {
                FBoneReference Reference;
                Reference.BoneName = Name;
                Reference.Initialize(Bones);
                if (!Reference.IsValidToEvaluate(Bones)) continue;
                const FCompactPoseBoneIndex Index = Reference.GetCompactPoseIndex(Bones);
                LocomotionTorsoError = FMath::Max(LocomotionTorsoError, static_cast<float>(
                    Output.Pose[Index].GetRotation().AngularDistance(Locomotion.Pose[Index].GetRotation()) +
                    (Output.Pose[Index].GetLocation() - Locomotion.Pose[Index].GetLocation()).Size()));
            }
        }
        // Gate on the evaluated raised posture, not target-depth convergence.
        // The aim filter keeps following new objects smoothly without extending
        // the first-shot preparation or interrupting automatic-fire cadence.
        bFirePoseReady = bAimRequested && (!bPassengerRifle || WindowPose.Progress >= .99f) &&
            Weapon.AimBlend.Alpha >= .99f && UpperBody.BlendWeights[0] >= .99f &&
            Weapon.ReadyBlend.Alpha <= .01f && Weapon.ActionBlend.Alpha <= .01f &&
            !bTransitionActive && AimHand.IsValidToEvaluate(Bones);
        LastFirePoseSerial = AimUpdateSerial;
        if (CoverWeight > ZERO_ANIMWEIGHT_THRESH)
        {
            const bool bEvaluated = bRifleCover || (bStablePistolAim && EvaluateCover(Output, &PistolTarget));
            bFirePoseReady &= bEvaluated && CoverWeight >= .99f && CoverSample.bExposed;
        }
        if (!VehicleExitPose.IsEmpty())
        {
            SDBVehiclePose::BlendFromSnapshot(Output.Pose, VehicleExitPose, VehicleExitPelvisIndex,
                                             VehicleExitPelvis, VehicleExitBlendAlpha);
        }
        EvaluateFight(Output);
        ApplyHitReaction(Output);
        if (Fight.Clip || Fight.Stance || (!HitReactionCS.IsNearlyZero() && !bIsPistol && !bRifleCover))
            KeepHandsClear(Output);
        return true;
    }

    void AlignSlide(FPoseContext& Output) const
    {
        // Correct only the visual root. Never teleport the Mover capsule.
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        double Lift = 0.;
        auto Contact = [&](FName Name, double Radius)
        {
            FBoneReference Bone(Name);
            Bone.Initialize(Output.Pose.GetBoneContainer());
            const auto Id = Bone.GetCompactPoseIndex(Output.Pose.GetBoneContainer());
            if (Id.IsValid()) Lift = FMath::Max(Lift, Radius -
                SlideGround.PlaneDot(Pose.GetComponentSpaceTransform(Id).GetLocation()));
        };
        Contact(TEXT("pelvis"),12.);
        Contact(TEXT("spine_03"),11.);
        Contact(TEXT("calf_l"),6.); Contact(TEXT("calf_r"),6.);
        Contact(TEXT("foot_l"),7.); Contact(TEXT("foot_r"),7.);
        Contact(TEXT("ball_l"),3.); Contact(TEXT("ball_r"),3.);
        Output.Pose[FCompactPoseBoneIndex(0)].AddToTranslation(SlideGround.GetNormal() *
            (FMath::Min(65.,Lift) * GroundWeight));
    }

    void KeepHandsClear(FPoseContext& Output) const
    {
        const auto& Bones = Output.Pose.GetBoneContainer();
        if (!AimSpine.IsValidToEvaluate(Bones) || !HitNeck.IsValidToEvaluate(Bones) ||
            !CoverPelvis.IsValidToEvaluate(Bones)) return;
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        const FVector Hip = Pose.GetComponentSpaceTransform(CoverPelvis.GetCompactPoseIndex(Bones)).GetLocation();
        const FVector Neck = Pose.GetComponentSpaceTransform(HitNeck.GetCompactPoseIndex(Bones)).GetLocation();
        const FVector Up = (Neck-Hip).GetSafeNormal();
        TArray<FBoneTransform,TInlineAllocator<6>> Parts;
        for (int32 Side=0; Side<2; ++Side)
        {
            if (!PistolUpper[Side].IsValidToEvaluate(Bones) || !PistolLower[Side].IsValidToEvaluate(Bones) ||
                !PistolHand[Side].IsValidToEvaluate(Bones)) continue;
            auto U = PistolUpper[Side].GetCompactPoseIndex(Bones);
            auto E = PistolLower[Side].GetCompactPoseIndex(Bones);
            auto H = PistolHand[Side].GetCompactPoseIndex(Bones);
            FTransform Upper=Pose.GetComponentSpaceTransform(U), Lower=Pose.GetComponentSpaceTransform(E),
                Hand=Pose.GetComponentSpaceTransform(H);
            const FVector Lateral = FVector::VectorPlaneProject(Upper.GetLocation()-Neck,Up).GetSafeNormal();
            const FVector Out = FVector::CrossProduct(Up,Lateral) * (Side ? -1. : 1.);
            const FVector Mid = FMath::ClosestPointOnSegment(Hand.GetLocation(),Hip,Neck);
            const FVector Radial = Hand.GetLocation()-Mid;
            const double Depth = FMath::Max(0.,24.-Radial.Size());
            if (Depth < .01) continue;
            const FVector Offset = (Radial.GetSafeNormal() + Out*.65 + Lateral*.25).GetSafeNormal(UE_SMALL_NUMBER,Out);
            const FVector Pole = Lower.GetLocation()+Lateral*35.-Up*12.;
            AnimationCore::SolveTwoBoneIK(Upper,Lower,Hand,Pole,Hand.GetLocation()+Offset*Depth,false,1.,1.);
            Parts.Emplace(U,Upper); Parts.Emplace(E,Lower); Parts.Emplace(H,Hand);
        }
        if (Parts.IsEmpty()) return;
        Parts.Sort([](const FBoneTransform& A,const FBoneTransform& B){ return A.BoneIndex<B.BoneIndex; });
        Pose.SafeSetCSBoneTransforms(Parts);
        FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose),Output.Pose);
        Output.Pose.NormalizeRotations();
    }

    void EvaluateFight(FPoseContext& Output)
    {
        if (!Fight.Clip && !Fight.Stance)
        {
            FightBones.Reset();
            return;
        }
        const bool bFirst = FightBones.IsEmpty();
        const bool bLoop = !Fight.Clip && Fight.StanceTime < LastStanceTime;
        const bool bSwitch = bFirst || Fight.Started != FightStarted || bLoop;
        if (bFirst) FightBones.SetNum(Output.Pose.GetNumBones());
        if (bSwitch)
        {
            FightStarted = Fight.Started;
            FightBlendAge = 0.f;
            FightSourceDelta = bFirst ? 0.f : FightLastDelta;
            for (const auto Bone : Output.Pose.ForEachBoneIndex())
            {
                auto& B = FightBones[Bone.GetInt()];
                if (bFirst) B.Previous = B.Last = Output.Pose[Bone];
                B.From = B.Last;
                B.Travel = B.Last.GetTranslation() - B.Previous.GetTranslation();
                B.Turn = B.Last.GetRotation() * B.Previous.GetRotation().Inverse();
            }
        }
        LastStanceTime = Fight.StanceTime;
        if (Fight.Clip) ApplyFight(Output, Fight.Clip, Fight.Time, Fight.Weight);
        else ApplyFight(Output, Fight.Stance, Fight.StanceTime, Fight.StanceWeight);

        // Carry the outgoing momentum briefly, including when an unfinished
        // transition is interrupted. Always reach the live clip before impact.
        FightBlendAge += FrameDeltaSeconds;
        const float Alpha = FMath::SmoothStep(0.f, Fight.BlendSeconds, FightBlendAge);
        const float Lead = FightSourceDelta > SMALL_NUMBER
            ? FMath::Min(3.f, .035f * (1.f - FMath::Exp(-FightBlendAge / .035f)) / FightSourceDelta) : 0.f;
        for (const auto Bone : Output.Pose.ForEachBoneIndex())
        {
            auto& B = FightBones[Bone.GetInt()];
            FTransform& Current = Output.Pose[Bone];
            if (Alpha < 1.f)
            {
                FTransform Source = B.From;
                Source.AddToTranslation((B.Travel * Lead).GetClampedToMaxSize(3.));
                const double Angle = B.Turn.GetAngle();
                const double Arc = FMath::Min(Angle, 2. * UE_PI - Angle);
                const double Ratio = FMath::Min(double(Lead), .18 / FMath::Max(Arc, .001));
                Source.SetRotation(FQuat::Slerp(FQuat::Identity, B.Turn, Ratio) * B.From.GetRotation());
                const FTransform Target = Current;
                Current.Blend(Source, Target, Alpha);
            }
            B.Previous = B.Last;
            B.Last = Current;
        }
        FightLastDelta = FrameDeltaSeconds;
    }

    void ApplyFight(FPoseContext& Output, const UAnimSequence* Clip, float Time, float Weight) const
    {
        if (Weight <= ZERO_ANIMWEIGHT_THRESH) return;
        const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
        if (!CoverPelvis.IsValidToEvaluate(Bones) || !CarryRoot.IsValidToEvaluate(Bones)) return;
        const auto Spine = CarryRoot.GetCompactPoseIndex(Bones);
        const auto Pelvis = CoverPelvis.GetCompactPoseIndex(Bones);
        FPoseContext Performance(Output);
        FAnimationPoseData Data(Performance);
        Clip->GetAnimationPose(Data, FAnimExtractContext(double(Time)));
        // Preserve the performed chest direction as the legs return to live locomotion.
        if (Fight.Legs < 1.f)
        {
            const FQuat Torso = Performance.Pose[Pelvis].GetRotation() * Performance.Pose[Spine].GetRotation();
            const FQuat Hip = FQuat::Slerp(Output.Pose[Pelvis].GetRotation(), Performance.Pose[Pelvis].GetRotation(), Fight.Legs);
            Performance.Pose[Spine].SetRotation(Hip.Inverse() * Torso);
        }
        for (const auto Bone : Output.Pose.ForEachBoneIndex())
        {
            const bool bTorso = Bone == Spine || Bones.BoneIsChildOf(Bone, Spine);
            const FTransform Base = Output.Pose[Bone];
            Output.Pose[Bone].Blend(Base, Performance.Pose[Bone], Weight * (bTorso ? 1.f : Fight.Legs));
        }
        Output.Pose.NormalizeRotations();
        const float Age=Fight.StompAge;
        if (Fight.ShoulderDrive<=0.f && Age<0.f) return;
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        FTransform Torso=Pose.GetComponentSpaceTransform(Spine);
        const double Lift=FMath::SmoothStep(0.f,.185f,Age)*(1.f-FMath::SmoothStep(.42f,.67f,Age));
        const double Strike=FMath::SmoothStep(.16f,.30f,Age)*(1.f-FMath::SmoothStep(.35f,.51f,Age));
        Torso.SetRotation((FQuat(FVector::ForwardVector,-.52*Fight.ShoulderDrive-.23*Lift)*
            Torso.GetRotation()).GetNormalized());
        TArray<FBoneTransform> Changes;
        Changes.Emplace(Spine,Torso);
        if (Lift>0. && HitThigh[0].IsValidToEvaluate(Bones) && HitCalf[0].IsValidToEvaluate(Bones)
            && StompFoot.IsValidToEvaluate(Bones))
        {
            const auto Thigh=HitThigh[0].GetCompactPoseIndex(Bones);
            const auto Calf=HitCalf[0].GetCompactPoseIndex(Bones);
            const auto Foot=StompFoot.GetCompactPoseIndex(Bones);
            FTransform Upper=Pose.GetComponentSpaceTransform(Thigh), Lower=Pose.GetComponentSpaceTransform(Calf),
                Ankle=Pose.GetComponentSpaceTransform(Foot);
            const FVector Hip=Upper.GetLocation();
            const FVector Pole=Hip+FVector(-16.,108.,-12.);
            const FVector Goal=FMath::Lerp(Ankle.GetLocation(),Hip+FVector(0.,25.+22.*Strike,-33.-31.*Strike),Lift);
            AnimationCore::SolveTwoBoneIK(Upper,Lower,Ankle,Pole,Goal,false,1.,1.);
            Changes.Emplace(Thigh,Upper);
            Changes.Emplace(Calf,Lower);
            Changes.Emplace(Foot,Ankle);
        }
        Changes.Sort([](const FBoneTransform& A,const FBoneTransform& B){return A.BoneIndex<B.BoneIndex;});
        Pose.SafeSetCSBoneTransforms(Changes);
        FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose),Output.Pose);
        Output.Pose.NormalizeRotations();
    }

    void ApplyHitReaction(FPoseContext& Output) const
    {
        if (HitReactionCS.IsNearlyZero()) return;
        const FVector Axis = FVector::CrossProduct(HitUpCS, HitReactionCS).GetSafeNormal();
        if (Axis.IsNearlyZero()) return;
        const double Strength = HitReactionCS.Length();
        const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
        FCSPose<FCompactPose> ComponentPose;
        ComponentPose.InitPose(Output.Pose);
        const auto Tilt = [&](const FBoneReference& Reference, double Degrees)
        {
            if (!Reference.IsValidToEvaluate(Bones)) return;
            const FCompactPoseBoneIndex Bone = Reference.GetCompactPoseIndex(Bones);
            const FCompactPoseBoneIndex Parent = Output.Pose.GetParentBoneIndex(Bone);
            if (Parent == INDEX_NONE) return;
            const FVector LocalAxis = ComponentPose.GetComponentSpaceTransform(Parent).InverseTransformVectorNoScale(Axis);
            const FQuat Offset(LocalAxis, FMath::DegreesToRadians(Degrees * Strength));
            Output.Pose[Bone].SetRotation((Offset * Output.Pose[Bone].GetRotation()).GetNormalized());
        };
        const bool Arm = HitZone == EHitZone::RightArm || HitZone == EHitZone::LeftArm;
        const bool Leg = HitZone == EHitZone::RightLeg || HitZone == EHitZone::LeftLeg;
        const int32 Side = (HitZone == EHitZone::LeftArm || HitZone == EHitZone::LeftLeg) ? 1 : 0;
        Tilt(CarryRoot, Leg ? 6. : 4.);
        Tilt(AimSpine, Arm || Leg ? 4. : 10.);
        Tilt(HitNeck, HitZone == EHitZone::Head ? 13. : 4.);
        if (Arm)
        {
            Tilt(PistolUpper[Side], -18.);
            Tilt(PistolLower[Side], 11.);
        }
        if (Leg)
        {
            Tilt(HitThigh[Side], -8.);
            Tilt(HitCalf[Side], 15.);
        }
    }

    bool EvaluateCover(FPoseContext& Output, const FPoseContext* PistolTarget)
    {
        const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
        if (!CoverClip || !CoverPelvis.IsValidToEvaluate(Bones)) return false;
        const auto Pelvis = CoverPelvis.GetCompactPoseIndex(Bones);
        FPoseContext Capture(Output);
        FAnimationPoseData Data(Capture);
        CoverClip->GetAnimationPose(Data, FAnimExtractContext(double(CoverSample.Time)));
        if (CoverSample.ReturnBlend > ZERO_ANIMWEIGHT_THRESH)
        {
            FPoseContext Rest(Output);
            FAnimationPoseData RestData(Rest);
            CoverClip->GetAnimationPose(RestData, FAnimExtractContext(double(CoverSample.Start)));
            for (const auto Bone : Capture.Pose.ForEachBoneIndex())
            {
                const FTransform A = Capture.Pose[Bone];
                Capture.Pose[Bone].Blend(A, Rest.Pose[Bone], CoverSample.ReturnBlend);
            }
        }
        // The performer faces -Y. Rebase each take at the concealed stance,
        // keeping its step and squat relative to the stationary Mover capsule.
        const FQuat Turn(FVector::UpVector, UE_PI);
        const FVector Anchor = bLowCover ? FVector(-68, 144, 4) : FVector(-81, 110, 3);
        FTransform& Root = Capture.Pose[FCompactPoseBoneIndex(0)];
        FTransform& Hip = Capture.Pose[Pelvis];
        Hip.SetTranslation(Turn.RotateVector(Root.GetTranslation() + Hip.GetTranslation() - Anchor));
        Root = FTransform::Identity;
        Hip.SetRotation((Turn * Hip.GetRotation()).GetNormalized());

        if (!PistolTarget)
        {
            if (!CarryRoot.IsValidToEvaluate(Bones)) return false;
            const auto Spine = CarryRoot.GetCompactPoseIndex(Bones);
            const FQuat Torso = Output.Pose[Pelvis].GetRotation() * Output.Pose[Spine].GetRotation();
            Hip = Hip.GetRelativeTransform(Output.Pose[FCompactPoseBoneIndex(0)]);
            for (const auto Bone : Output.Pose.ForEachBoneIndex())
            {
                if (Bone != Pelvis && !Bones.BoneIsChildOf(Bone, Pelvis)) continue;
                if (Bone == Spine || Bones.BoneIsChildOf(Bone, Spine)) continue;
                const FTransform Base = Output.Pose[Bone];
                Output.Pose[Bone].Blend(Base, Capture.Pose[Bone], CoverWeight);
            }
            // Cancel the capture's hip turn at spine_01, keeping the rifle,
            // hands and shoulders together throughout the step and squat.
            Output.Pose[Spine].SetRotation((Output.Pose[Pelvis].GetRotation().Inverse() * Torso).GetNormalized());
            Output.Pose.NormalizeRotations();
            return true;
        }

        if (!PistolHand[0].IsValidToEvaluate(Bones) || !PistolHand[1].IsValidToEvaluate(Bones) ||
            !PistolUpper[1].IsValidToEvaluate(Bones) || !PistolLower[1].IsValidToEvaluate(Bones)) return false;
        const auto Right = PistolHand[0].GetCompactPoseIndex(Bones);
        const auto Left = PistolHand[1].GetCompactPoseIndex(Bones);
        const auto Arm = PistolUpper[1].GetCompactPoseIndex(Bones);
        const auto Elbow = PistolLower[1].GetCompactPoseIndex(Bones);
        // The mocap has no prop. Retain the project's fingers and relative grip
        // while following the captured right hand and left elbow.
        FCSPose<FCompactPose> Pose, Reference;
        Pose.InitPose(Capture.Pose);
        Reference.InitPose(PistolTarget->Pose);
        FTransform Wrist = Pose.GetComponentSpaceTransform(Right);
        const FVector Direction = (AimTargetCS - Wrist.GetLocation()).GetSafeNormal(UE_SMALL_NUMBER, PistolForwardCS);
        const FQuat Facing = FRotationMatrix::MakeFromXZ(Direction, -PistolDownCS).ToQuat();
        const float Raise = bLowCover ? .6f + .4f * CoverSample.Raise : CoverSample.Raise;
        Wrist.SetRotation(FQuat::Slerp(Wrist.GetRotation(), Facing * GripTransform.GetRotation().Inverse(), Raise).GetNormalized());
        const FTransform Support = Reference.GetComponentSpaceTransform(Left).GetRelativeTransform(
            Reference.GetComponentSpaceTransform(Right)) * Wrist;
        FTransform Upper = Pose.GetComponentSpaceTransform(Arm);
        FTransform Lower = Pose.GetComponentSpaceTransform(Elbow);
        FTransform Hand = Pose.GetComponentSpaceTransform(Left);
        const FVector Pole = Lower.GetLocation();
        AnimationCore::SolveTwoBoneIK(Upper, Lower, Hand, Pole, Support.GetLocation(), false, 1., 1.);
        Hand.SetRotation(Support.GetRotation());
        FBoneTransform Changes[] = {{Right, Wrist}, {Arm, Upper}, {Elbow, Lower}, {Left, Hand}};
        Algo::Sort(Changes, [](const FBoneTransform& A, const FBoneTransform& B) { return A.BoneIndex < B.BoneIndex; });
        Pose.SafeSetCSBoneTransforms(MakeArrayView(Changes));
        FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose), Capture.Pose);
        Capture.Pose.NormalizeRotations();
        Weapon.ApplyFire(Capture, Weapon.FireWeight);
        // GASP can retain an offset root yaw after a diagonal stop. Convert
        // the component-space pelvis back under that live root exactly once.
        Capture.Pose[Pelvis] = Capture.Pose[Pelvis].GetRelativeTransform(Output.Pose[FCompactPoseBoneIndex(0)]);
        for (const auto Bone : Output.Pose.ForEachBoneIndex())
        {
            if ((Bone != Pelvis && !Bones.BoneIsChildOf(Bone, Pelvis)) ||
                Bones.BoneIsChildOf(Bone, Right) || Bones.BoneIsChildOf(Bone, Left)) continue;
            const FTransform Base = Output.Pose[Bone];
            Output.Pose[Bone].Blend(Base, Capture.Pose[Bone], CoverWeight);
        }
        Output.Pose.NormalizeRotations();
        return true;
    }

    void FitPassengerPistol(FCSPose<FCompactPose>& Pose, FCSPose<FCompactPose>& Seat, const FBoneContainer& Bones)
    {
        if (!PistolUpper[0].IsValidToEvaluate(Bones) || !PistolLower[0].IsValidToEvaluate(Bones)) return;
        const FVector Up = WindowPose.Up, Forward = WindowPose.Forward, Side = Up.Cross(Forward);
        const float Raise = FMath::SmoothStep(0.f, 1.f, Seated.Raise);
        const float Turn = FMath::Clamp(WindowPose.Turn / 147.f, 0.f, 1.f);
        const float Rear = FMath::SmoothStep(80.f, 160.f, WindowPose.Turn);
        // Cumulative rotations from the fitted passenger idle in car space. Each joint
        // contributes just the difference from its parent. Keep the pelvis on the cushion.
        struct FSeatTurn { FName Bone; double Pitch, Lean, Yaw, Nod; };
        const FSeatTurn PassengerJoints[] = {
            {TEXT("spine_01"), 14.,  6.,   5.,  0.}, {TEXT("spine_02"), 27., 12.,  13.,  0.},
            {TEXT("spine_03"), 37., 18.,  24.,  0.}, {TEXT("spine_04"), 40., 22.,  39.,  0.},
            {TEXT("spine_05"), 32., 19.,  57.,  0.}, {TEXT("neck_01"),  23., 13.,  78.,  4.},
            {TEXT("neck_02"),  14.,  7., 101.,  9.}, {TEXT("head"),      6.,  2., 124., 15.}
        };
        const float Look = FMath::SmoothStep(0.f, .8f, Seated.Raise);
        for (const auto& Joint : PassengerJoints)
        {
            FBoneReference Ref(Joint.Bone);
            Ref.Initialize(Bones);
            if (!Ref.IsValidToEvaluate(Bones)) continue;
            const auto Index = Ref.GetCompactPoseIndex(Bones);
            const FQuat Lean = FQuat(Forward, FMath::DegreesToRadians(-Joint.Lean * Raise)) *
                FQuat(Side, FMath::DegreesToRadians(Joint.Pitch * Raise * (.6 + .4 * Rear)));
            const FQuat Twist(Up, FMath::DegreesToRadians(Joint.Yaw * Turn * Look));
            // Lower the gaze in the turned frame, independently of the bend toward the window.
            const FQuat Nod(Side, FMath::DegreesToRadians(Joint.Nod * Turn * Look));
            FTransform Current = Pose.GetComponentSpaceTransform(Index);
            Current.SetRotation((Lean * Twist * Nod * Seat.GetComponentSpaceTransform(Index).GetRotation()).GetNormalized());
            const FBoneTransform Adjust[] = {{Index, Current}};
            Pose.SafeSetCSBoneTransforms(MakeArrayView(Adjust));
        }

        const auto Arm = PistolUpper[0].GetCompactPoseIndex(Bones);
        const auto Elbow = PistolLower[0].GetCompactPoseIndex(Bones);
        const auto Wrist = PistolHand[0].GetCompactPoseIndex(Bones);
        auto Upper = Pose.GetComponentSpaceTransform(Arm);
        auto Lower = Pose.GetComponentSpaceTransform(Elbow);
        auto Hand = Pose.GetComponentSpaceTransform(Wrist);
        // Raise in front of the chest, clear the window sill, then reach back.
        // Reverse the same path on release. Never drag the chest to meet the hand.
        const FVector Window = WindowPose.Window;
        const FVector Rest = Seat.GetComponentSpaceTransform(Wrist).GetLocation() + Up * 17. + Forward * 4.;
        const FVector Through = Window - Forward * 10. + Up * 1.;
        const FVector Outside = Window + Side * 25. + Forward * (8. - 52. * Rear);
        const float Extend = FMath::SmoothStep(.35f, 1.f, Seated.Raise);
        const float Lift = FMath::SmoothStep(0.f, .58f, Seated.Raise);
        const FVector Goal = FMath::Lerp(FMath::Lerp(Rest, Through, Lift), Outside, Extend);
        const FVector Pole = FMath::Lerp(Window - Up * 44., Window + Side * 31. + Forward * 14. - Up * 1., Raise);
        const float Kick = Seated.bShooting ? FMath::SmoothStep(0.f, .10f, Seated.Phase)
            * (1.f - FMath::SmoothStep(.12f, .55f, Seated.Phase)) : 0.f;
        const FVector Base = Seat.GetComponentSpaceTransform(Wrist).GetLocation();
        AnimationCore::SolveTwoBoneIK(Upper, Lower, Hand, Pole,
            FMath::Lerp(Base, Goal + Up * (2. * Kick), Seated.Weight), false, 1., 1.);
        const double Azimuth = FMath::DegreesToRadians(WindowPose.Turn * double(FMath::SmoothStep(.15f, .95f, Seated.Raise)));
        const FVector Across = Forward * FMath::Cos(Azimuth) + Side * FMath::Sin(Azimuth);
        const FVector ToTarget = (AimTargetCS - Hand.GetLocation()).GetSafeNormal(UE_SMALL_NUMBER, Across);
        const double Elevation = FMath::Lerp(.68, FMath::Asin(FMath::Clamp(ToTarget.Dot(Up), -.5, .5)), Raise) + .14 * Kick;
        const FVector Facing = Across * FMath::Cos(Elevation) + Up * FMath::Sin(Elevation);
        Hand.SetRotation((FRotationMatrix::MakeFromXZ(Facing, Up).ToQuat() * GripTransform.GetRotation().Inverse()).GetNormalized());
        const FBoneTransform Fitted[] = {{Arm, Upper}, {Elbow, Lower}, {Wrist, Hand}};
        Pose.SafeSetCSBoneTransforms(MakeArrayView(Fitted));
    }

    void EvaluateSeatedPistol(FPoseContext& Output)
    {
        LastFirePoseSerial = AimUpdateSerial;
        Seated.EvaluatedClip = NAME_None;
        const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
        if (!Seated.First || Seated.Weight <= ZERO_ANIMWEIGHT_THRESH ||
            !CarryRoot.IsValidToEvaluate(Bones) || !PistolHand[0].IsValidToEvaluate(Bones) ||
            !PistolUpper[1].IsValidToEvaluate(Bones) || !PistolLower[1].IsValidToEvaluate(Bones) ||
            !PistolHand[1].IsValidToEvaluate(Bones)) return;
        const auto Spine = CarryRoot.GetCompactPoseIndex(Bones);
        const auto Right = PistolHand[0].GetCompactPoseIndex(Bones);
        const auto LeftUpper = PistolUpper[1].GetCompactPoseIndex(Bones);
        const auto LeftLower = PistolLower[1].GetCompactPoseIndex(Bones);
        const auto Left = PistolHand[1].GetCompactPoseIndex(Bones);
        FCSPose<FCompactPose> Seat;
        Seat.InitPose(Output.Pose);
        const FTransform Anchor = Seat.GetComponentSpaceTransform(Left);
        const FVector Elbow = Seat.GetComponentSpaceTransform(LeftLower).GetLocation();

        // Drivers use the captured upper body. The mission passenger keeps the
        // fitted seat as the base, with a separate turn toward the open window.
        FPoseContext Performance(Output);
        Seated.Sample(Performance);
        Seated.EvaluatedClip = (Seated.Second && Seated.DirectionBlend > .5f ? Seated.Second : Seated.First)->GetFName();
        const bool bMissionPassenger = !WindowPose.Window.IsNearlyZero();
        for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
        {
            if (bMissionPassenger)
            {
                if (!Bones.BoneIsChildOf(Bone, Right)) continue;
            }
            else
            {
                if (Bone != Spine && !Bones.BoneIsChildOf(Bone, Spine)) continue;
                if (Bone == LeftUpper || Bones.BoneIsChildOf(Bone, LeftUpper)) continue;
            }
            const FTransform Base = Output.Pose[Bone];
            Output.Pose[Bone].Blend(Base, Performance.Pose[Bone], Seated.Weight);
        }
        Output.Pose.NormalizeRotations();

        // The source car has a different steering wheel. Keep the original
        // grip (or passenger's resting hand) while the chest turns.
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        if (bMissionPassenger) FitPassengerPistol(Pose, Seat, Bones);
        FTransform Upper = Pose.GetComponentSpaceTransform(LeftUpper);
        FTransform Lower = Pose.GetComponentSpaceTransform(LeftLower);
        FTransform Hand = Pose.GetComponentSpaceTransform(Left);
        AnimationCore::SolveTwoBoneIK(Upper, Lower, Hand, Elbow, Anchor.GetLocation(), false, 1., 1.);
        Hand.SetRotation(Anchor.GetRotation());
        const FBoneTransform Adjusted[] = {{LeftUpper, Upper}, {LeftLower, Lower}, {Left, Hand}};
        Pose.SafeSetCSBoneTransforms(MakeArrayView(Adjusted));

        // Only correct the wrist for camera angles between the authored poses.
        // Keep the clip's wrist movement during the animated follow-through.
        if (!bMissionPassenger && Seated.Raise > 0.f)
        {
            FTransform Wrist = Pose.GetComponentSpaceTransform(Right);
            const FVector Direction = (AimTargetCS - Wrist.GetLocation()).GetSafeNormal(UE_SMALL_NUMBER, PistolForwardCS);
            const FQuat Facing = FRotationMatrix::MakeFromXZ(Direction, -PistolDownCS).ToQuat();
            const FQuat Aligned = Facing * GripTransform.GetRotation().Inverse();
            const float Follow = Seated.bShooting ? FMath::SmoothStep(0.f, .12f, Seated.Phase)
                * (1.f - FMath::SmoothStep(.30f, .60f, Seated.Phase)) : 0.f;
            const float Correction = FMath::SmoothStep(.15f, .55f, Seated.Raise) * (1.f - .55f * Follow);
            Wrist.SetRotation(FQuat::Slerp(Wrist.GetRotation(), Aligned, Correction).GetNormalized());
            const FBoneTransform Aim[] = {{Right, Wrist}};
            Pose.SafeSetCSBoneTransforms(MakeArrayView(Aim));
        }
        FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose), Output.Pose);
        Output.Pose.NormalizeRotations();
        bFirePoseReady = bSeatedAimRequested && Seated.Weight >= .99f && Seated.Raise >= (bMissionPassenger ? .95f : .5f);
    }

    virtual void PreUpdate(UAnimInstance* Instance, float DeltaSeconds) override
    {
        FAnimInstanceProxy::PreUpdate(Instance, DeltaSeconds);
        FrameDeltaSeconds = DeltaSeconds;
        ++AimUpdateSerial;
        if (!VehicleExitPose.IsEmpty())
        {
            const float Elapsed = static_cast<float>(Instance->GetWorld()->GetTimeSeconds() - VehicleExitBlendStart);
            VehicleExitBlendAlpha = FMath::SmoothStep(0.f, VehicleExitBlendSeconds, Elapsed);
            if (Elapsed >= VehicleExitBlendSeconds) VehicleExitPose.Reset();
        }
        if (!bNativeGraphInitialized)
        {
            if (FAnimNode_LinkedInputPose* Input = Instance->GetLinkedInputPoseNode())
            {
                UpperBody.BasePose.SetLinkNode(Input);
                Weapon.ReadyBlend.B.SetLinkNode(Input);
                UpperBody.Initialize_AnyThread(FAnimationInitializeContext(this));
                bNativeGraphInitialized = true;
            }
        }
        const APawn* Pawn = Cast<APawn>(Instance->GetOwningActor());
        // Mission actors supply their seated pose on the game thread before the mesh ticks.
        if (!Pawn && bSeatedPistol) return;
        const USDBWeaponComponent* Combat = Pawn && Pawn->GetController() ? Pawn->GetController()->FindComponentByClass<USDBWeaponComponent>() : nullptr;
        if (Combat && !Combat->IsBoundToPawn(Pawn)) Combat = nullptr;
        const FTransform& MeshTransform = Instance->GetOwningComponent()->GetComponentTransform();
        const auto* Health = Pawn ? Pawn->FindComponentByClass<USDBHealthComponent>() : nullptr;
        const auto* Fighter = Pawn && Health && Health->IsAlive() ? Pawn->FindComponentByClass<USDBFightComponent>() : nullptr;
        Fight = Fighter ? Fighter->Sample() : FSDBFightPose{};
        const auto* Mover = Pawn && Pawn->IsPlayerControlled() ? Pawn->FindComponentByClass<UMoverComponent>() : nullptr;
        const auto* Capsule = Mover ? Cast<UCapsuleComponent>(Mover->GetUpdatedComponent()) : nullptr;
        const bool Sliding = Capsule && Mover->GetMovementModeName()==TEXT("Sliding");
        GroundWeight = Sliding ? 1.f : FMath::Max(0.f, GroundWeight - DeltaSeconds*6.f);
        if (GroundWeight > 0.f && Capsule)
        {
            const FVector Center = Capsule->GetComponentLocation();
            FHitResult Ground;
            const FVector Foot = Center - FVector(0,0,Capsule->GetScaledCapsuleHalfHeight());
            const bool Traced = Pawn->GetWorld()->LineTraceSingleByObjectType(Ground,Center,Foot-FVector(0,0,35),
                FCollisionObjectQueryParams(ECC_WorldStatic),FCollisionQueryParams(SCENE_QUERY_STAT(SlideFloor),false,Pawn))
                && Ground.ImpactNormal.Z > .65;
            SlideGround = FPlane(MeshTransform.InverseTransformPosition(Traced ? Ground.ImpactPoint : Foot),
                MeshTransform.InverseTransformVectorNoScale(Traced ? Ground.ImpactNormal : FVector::UpVector));
        }
        HitZone = Health ? Health->GetHitZone() : EHitZone::Torso;
        HitReactionCS = Health ? MeshTransform.InverseTransformVectorNoScale(Health->GetBulletHitReaction()) : FVector::ZeroVector;
        HitUpCS = MeshTransform.InverseTransformVectorNoScale(FVector::UpVector);
        const USDBWeaponDefinition* Definition = Combat ? Combat->GetDefinition() : nullptr;
        const ESDBWeaponState State = Combat ? Combat->WeaponState : ESDBWeaponState::Holstered;
        bIsPistol = Definition && Definition->WeaponType == ESDBWeaponType::Pistol;
        PistolGripWeight = bIsPistol ? Combat->GetHandGripWeight() : 0.f;
        Weapon.FireWeight = 0.f;
        bPassengerRifle = Combat && Combat->IsPassengerRifle();
        if (!bPassengerRifle) WindowPose = {};
        bSeatedPistol = Combat && Combat->IsDrivingWeaponMode() && !bPassengerRifle;
        const bool bCanCover = Definition && (bIsPistol || Definition->WeaponType == ESDBWeaponType::Rifle) &&
            !bSeatedPistol && !bPassengerRifle;
        const auto* Enemy = bCanCover && (State == ESDBWeaponState::Ready ||
            (!bIsPistol && State == ESDBWeaponState::Reloading))
            ? Pawn->FindComponentByClass<USDBEnemyComponent>() : nullptr;
        const bool bInCover = Enemy && Enemy->GetEnemyState() == ESDBEnemyState::InCover;
        if (bInCover)
        {
            CoverClip = GetDefault<USDBWeaponOverlayAnimInstance>()->PistolCover;
            bLowCover = Enemy->IsLowCover();
            CoverSample = FSDBCoverSample(bLowCover, Enemy->CoverElapsed(Instance->GetWorld()->GetTimeSeconds()), !bIsPistol);
        }
        CoverWeight = bCanCover ?
            FMath::FInterpConstantTo(CoverWeight, bInCover ? 1.f : 0.f, DeltaSeconds, 4.f) : 0.f;
        if (bSeatedPistol)
        {
            UpperBody.BlendWeights[0] = 0.f;
            bSeatedAimRequested = Combat->IsVehicleAiming();
            PistolDownCS = MeshTransform.InverseTransformVectorNoScale(-FVector::UpVector);
            PistolForwardCS = MeshTransform.InverseTransformVectorNoScale(Combat->GetDrivingForward());
            if (Definition) GripTransform = Definition->GripTransform;
            float TargetYaw = 0.f;
            if (bSeatedAimRequested)
            {
                AimTargetCS = MeshTransform.InverseTransformPosition(Combat->GetAimTargetWorld());
                const FVector Aim = AimTargetCS - MeshTransform.InverseTransformPosition(
                    Instance->GetOwningComponent()->GetSocketLocation(TEXT("head")));
                const FVector Right = FVector::CrossProduct(PistolForwardCS, PistolDownCS);
                TargetYaw = FMath::RadiansToDegrees(FMath::Atan2(Aim.Dot(Right), Aim.Dot(PistolForwardCS)));
            }
            Seated.Update(GetDefault<USDBWeaponOverlayAnimInstance>()->SeatedPistolClips,
                *Combat, bSeatedAimRequested, TargetYaw, Instance->GetWorld()->GetTimeSeconds() - Combat->LastShotTime, DeltaSeconds);
            return;
        }
        Seated = {};
        const bool bPistolDrawing = bIsPistol && State == ESDBWeaponState::Equipping;
        const bool bPistolReady = bIsPistol && State == ESDBWeaponState::Ready;
        if (bPistolDrawing && Definition->EquipAnimation)
        {
            const float ClipSeconds = Definition->EquipAnimation->GetPlayLength();
            const float LeadSeconds = FMath::Min(PistolEquipReturnLeadSeconds, ClipSeconds * .25f);
            // Start returning while the final part of the draw is still playing.
            // Keep negative time before entry so Ready can advance this same
            // clock without restarting the blend at the clip boundary.
            PistolEquipReturnElapsed = Combat->GetActionTime() - (ClipSeconds - LeadSeconds);
        }
        else if (bPistolReady && Combat->SelectedIndex == PreviousWeaponIndex)
            PistolEquipReturnElapsed = FMath::Min(PistolEquipReturnSeconds, PistolEquipReturnElapsed + DeltaSeconds);
        else
            PistolEquipReturnElapsed = PistolEquipReturnSeconds;
        const UAnimInstance* BaseAnimation = Instance->GetOwningComponent()->GetAnimInstance();
        const bool bPistolEquipReturn = (bPistolDrawing || bPistolReady) && RetainedAction &&
            PistolEquipReturnElapsed >= 0.f && PistolEquipReturnElapsed < PistolEquipReturnSeconds &&
            (!BaseAnimation || !BaseAnimation->IsAnyMontagePlaying());
        // Keep the spine layer enabled for the entire visual return. Fading
        // this layer too would multiply two blend-outs and drop the arms early.
        const float DesiredWeight = Combat && (Combat->ShouldOverlay() || bPistolEquipReturn) && Definition && Definition->IdleAnimation ? 1.f : 0.f;
        const float BodyStep = FMath::Clamp(DeltaSeconds / .22f, 0.f, 1.f);
        const bool bReturnPistolAim = bPistolReady && bPistolAimActive && !bPistolEquipReturn &&
            DesiredWeight <= ZERO_ANIMWEIGHT_THRESH && (!BaseAnimation || !BaseAnimation->IsAnyMontagePlaying());
        if (bPistolAimReturning && !bReturnPistolAim && bPistolReady && DesiredWeight > ZERO_ANIMWEIGHT_THRESH)
        {
            // Bridge from the rendered partial return until the rising target
            // and its hand IK have reached the aiming pose again.
            bPendingTransition = true;
            RequestedTransitionDuration = .18f;
        }
        if (bReturnPistolAim)
        {
            if (!bPistolAimReturning)
            {
                PistolAimReturnElapsed = 0.f;
                PistolAimReturnStartWeight = UpperBody.BlendWeights[0];
            }
            bPistolAimReturning = true;
            PistolAimReturnElapsed += DeltaSeconds;
            const float T = FMath::Clamp(PistolAimReturnElapsed / PistolAimReturnSeconds, 0.f, 1.f);
            UpperBody.BlendWeights[0] = PistolAimReturnStartWeight * (1.f - T * T * (3.f - 2.f * T));
        }
        else
        {
            // Re-aim/fire resumes from the current partial weight. Keep the
            // existing rise speed and first-shot gate instead of restarting.
            bPistolAimReturning = false;
            UpperBody.BlendWeights[0] += FMath::Clamp(DesiredWeight - UpperBody.BlendWeights[0], -BodyStep, BodyStep);
        }
        bLongGunDrawToCarry = false;
        bAimRequested = false;
        if (!Definition) return;
        const FTransform& WeaponMeshTransform = Instance->GetOwningComponent()->GetComponentTransform();
        PistolDownCS = WeaponMeshTransform.InverseTransformVectorNoScale(-FVector::UpVector).GetSafeNormal();
        PistolForwardCS = WeaponMeshTransform.InverseTransformVectorNoScale(Pawn->GetActorForwardVector()).GetSafeNormal();
        const bool bActionActive = State == ESDBWeaponState::Equipping || State == ESDBWeaponState::Reloading ||
            State == ESDBWeaponState::Holstering;
        if (State == ESDBWeaponState::Holstering)
        {
            // Entry is already blended from the last rendered upper body by
            // the short snapshot transition. Do not fade the layer a second time.
            UpperBody.BlendWeights[0] = DesiredWeight;
        }
        if (State == ESDBWeaponState::Switching)
        {
            // The outgoing rendered pose is already eased to GASP by the
            // snapshot transition. Do not also fade a changing weapon/aim pose
            // underneath it; that produces a fast second arc while lowering.
            UpperBody.BlendWeights[0] = 0.f;
        }
        const bool bWantAim = State != ESDBWeaponState::Switching && State != ESDBWeaponState::Holstering &&
            (Combat->ShouldUseAimPose() || (bActionActive && Combat->IsAiming()));
        bAimRequested = bWantAim && State == ESDBWeaponState::Ready;
        const bool bWantArmsOnly = Definition->WeaponType != ESDBWeaponType::Pistol &&
            State == ESDBWeaponState::Ready && !bWantAim && !bPassengerRifle;
        bLongGunDrawToCarry = Definition->WeaponType != ESDBWeaponType::Pistol &&
            State == ESDBWeaponState::Equipping && !bWantAim && !bPassengerRifle;
        if (bWantArmsOnly != bArmsOnlyLayer)
        {
            bArmsOnlyLayer = bWantArmsOnly;
            auto& Filters = UpperBody.LayerSetup[0].BranchFilters;
            Filters.Reset();
            for (const TCHAR* Name : {bArmsOnlyLayer ? TEXT("clavicle_l") : TEXT("spine_01"), bArmsOnlyLayer ? TEXT("clavicle_r") : nullptr})
            {
                if (!Name) continue;
                FBranchFilter Filter;
                Filter.BoneName = Name;
                Filter.BlendDepth = bArmsOnlyLayer ? 1 : 3;
                Filters.Add(Filter);
            }
            // Local arm rotations follow the live GASP chest during carry.
            UpperBody.bMeshSpaceRotationBlend = !bArmsOnlyLayer;
            UpperBody.InvalidatePerBoneBlendWeights();
            bPendingTransition = true;
            RequestedTransitionDuration = bWantArmsOnly && PreviousState == ESDBWeaponState::Equipping ? .08f : .24f;
        }
        // One mesh-space blend raises the pistol arms directly from GASP.
        // Nested local-space blends via hip-fire idle flare both arms outward.
        if (Definition->WeaponType != ESDBWeaponType::Pistol || State != ESDBWeaponState::Ready)
            bPistolAimActive = false;
        else if (bWantAim)
            bPistolAimActive = true;
        else if (UpperBody.BlendWeights[0] <= ZERO_ANIMWEIGHT_THRESH)
            bPistolAimActive = false;
        // The on-foot rifle carry is a jog loop. Lower the stationary two-hand pose instead.
        UAnimSequence* IdleAsset = bPassengerRifle && Definition->AimAnimation ? Definition->AimAnimation : Definition->IdleAnimation;
        Weapon.Idle.SetSequence(IdleAsset);
        const float Now = Instance->GetWorld()->GetTimeSeconds();
        Weapon.Idle.SetExplicitTime(IdleAsset ? FMath::Fmod(Now, FMath::Max(.01f, IdleAsset->GetPlayLength())) : 0.f);
        UAnimSequence* MovingAsset = !bPassengerRifle && Definition->MovingAnimation ? Definition->MovingAnimation.Get() : IdleAsset;
        Weapon.Moving.SetSequence(MovingAsset);
        Weapon.Moving.SetExplicitTime(MovingAsset ? FMath::Fmod(Now, FMath::Max(.01f, MovingAsset->GetPlayLength())) : 0.f);
        Weapon.MovingBlend.Alpha = FMath::FInterpConstantTo(Weapon.MovingBlend.Alpha, Combat->IsUsingMovingPose() ? 1.f : 0.f, DeltaSeconds, 8.f);
        UAnimSequence* AimAsset = Definition->AimAnimation ? Definition->AimAnimation.Get() : IdleAsset;
        Weapon.Aim.SetSequence(AimAsset);
        Weapon.Aim.SetExplicitTime(AimAsset ? FMath::Fmod(Now, FMath::Max(.01f, AimAsset->GetPlayLength())) : 0.f);
        Weapon.AimBlend.Alpha = FMath::FInterpConstantTo(Weapon.AimBlend.Alpha,
            bWantAim ? 1.f : 0.f, DeltaSeconds, 8.f);
        // A relaxed pistol returns directly to the current GASP input pose,
        // rather than briefly passing through the raised hip-fire idle.
        Weapon.ReadyBlend.Alpha = FMath::FInterpConstantTo(Weapon.ReadyBlend.Alpha,
            Definition->bRelaxedCarry && !bWantAim ? 1.f : 0.f, DeltaSeconds, 1.f / .22f);
        if (State == ESDBWeaponState::Holstering || State == ESDBWeaponState::Holstered)
        {
            // A reverse draw must finish at GASP, never at the raised carry
            // pose. Keep that target after the gun disappears as well.
            Weapon.ReadyBlend.Alpha = 1.f;
        }
        if (bPistolAimActive)
        {
            Weapon.AimBlend.Alpha = 1.f;
            Weapon.ReadyBlend.Alpha = 0.f;
        }
        GripTransform = Definition->GripTransform;
        AimHand.BoneName = Definition->HandBone;
        if (Weapon.AimBlend.Alpha > ZERO_ANIMWEIGHT_THRESH)
        {
            AimTargetCS = MeshTransform.InverseTransformPosition(Combat->GetAimTargetWorld());
            PlayerViewCS = FVector::ZeroVector;
            if (const auto* PC = Cast<APlayerController>(Pawn->GetController()))
            {
                FVector Eye;
                FRotator View;
                PC->GetPlayerViewPoint(Eye, View);
                PlayerViewCS = MeshTransform.InverseTransformVectorNoScale(View.Vector()).GetSafeNormal();
            }
        }
        if (bPassengerRifle)
        {
            const AActor* Parent = Pawn->GetAttachParentActor();
            if (!Parent) { bAimRequested = false; return; }
            const FTransform& Vehicle = Parent->GetActorTransform();
            WindowPose.Update(DeltaSeconds, bAimRequested,
                MeshTransform.InverseTransformPosition(Combat->GetPassengerWindowCenter()),
                MeshTransform.InverseTransformVectorNoScale(Vehicle.GetUnitAxis(EAxis::X)),
                MeshTransform.InverseTransformVectorNoScale(Vehicle.GetUnitAxis(EAxis::Z)), PlayerViewCS);
            Weapon.AimBlend.Alpha = FMath::SmoothStep(.25f, 1.f, WindowPose.Progress);
        }
        UAnimSequence* ActionAsset = bActionActive ? Combat->GetActionAnimation() : nullptr;
        const bool bNewAction = bActionActive && (State != PreviousState || Combat->SelectedIndex != PreviousWeaponIndex ||
            Combat->GetActionRevision() != PreviousActionRevision);
        if (bNewAction || Combat->SelectedIndex != PreviousWeaponIndex ||
            ((State == ESDBWeaponState::Switching || State == ESDBWeaponState::Holstered) && State != PreviousState))
        {
            bPendingTransition = true;
            RequestedTransitionDuration = bNewAction ? Combat->GetActionBlendInTime() :
                (State == ESDBWeaponState::Switching ? .28f : .24f);
            if (State == ESDBWeaponState::Holstered && PreviousState == ESDBWeaponState::Holstering &&
                Definition->WeaponType != ESDBWeaponType::Pistol)
                RequestedTransitionDuration = .08f;
        }
        if (State == ESDBWeaponState::Equipping)
        {
            // Blend the live GASP spine branch directly into the advancing
            // equip pose. A frozen output snapshot on top of a fading layer
            // applies two eases and makes the arms lag behind the animation.
            bPendingTransition = false;
            bTransitionActive = false;
            const float EntrySeconds = FMath::Min(Combat->GetActionBlendInTime(),
                ActionAsset ? ActionAsset->GetPlayLength() * .4f : .20f);
            const float T = FMath::Clamp(Combat->GetActionTime() / FMath::Max(.01f, EntrySeconds), 0.f, 1.f);
            UpperBody.BlendWeights[0] = DesiredWeight * T * T * (3.f - 2.f * T);
        }
        if (ActionAsset)
        {
            RetainedAction = ActionAsset;
            RetainedActionEndTime = State == ESDBWeaponState::Holstering ? 0.f : FMath::Max(0.f, ActionAsset->GetPlayLength() - .001f);
            Weapon.Action.SetSequence(ActionAsset);
            Weapon.Action.SetExplicitTime(FMath::Clamp(Combat->GetActionPlaybackTime(), 0.f, FMath::Max(0.f, ActionAsset->GetPlayLength() - .001f)));
        }
        else if (RetainedAction)
        {
            // Keep the outgoing action's final pose during blend-out. Never
            // replace a reload by the equip clip while it still has weight.
            Weapon.Action.SetSequence(RetainedAction);
            Weapon.Action.SetExplicitTime(RetainedActionEndTime);
        }
        else Weapon.Action.SetSequence(IdleAsset);
        const float TargetActionWeight = ActionAsset ? Combat->GetActionWeight() : 0.f;
        // The action weight already has a smooth end curve. Filtering it again
        // lags behind short equip clips and leaves raised arms after Ready.
        if (bPistolEquipReturn)
        {
            const float T = FMath::Clamp(PistolEquipReturnElapsed / PistolEquipReturnSeconds, 0.f, 1.f);
            Weapon.ActionBlend.Alpha = 1.f - T * T * (3.f - 2.f * T);
        }
        else
            Weapon.ActionBlend.Alpha = ActionAsset ? TargetActionWeight :
                FMath::FInterpConstantTo(Weapon.ActionBlend.Alpha, 0.f, DeltaSeconds, 5.f);
        if (!bActionActive && Weapon.ActionBlend.Alpha < ZERO_ANIMWEIGHT_THRESH) RetainedAction = nullptr;
        PreviousState = State;
        PreviousWeaponIndex = Combat->SelectedIndex;
        PreviousActionRevision = Combat->GetActionRevision();
        UAnimSequence* FireAsset = Definition->FireAnimation;
        Weapon.Fire.SetSequence(FireAsset);
        const float FireTime = Now - Combat->LastShotTime;
        if (!bActionActive && State == ESDBWeaponState::Ready && FireAsset)
        {
            const float ClipLength = FireAsset->GetPlayLength();
            const float Duration = Definition->TaserModel ? .23f :
                Definition->bAutomatic ? FMath::Min(ClipLength, FMath::Max(.03f, Definition->FireInterval)) : ClipLength;
            if (FireTime >= 0.f && FireTime < Duration)
            {
                Weapon.Fire.SetExplicitTime(ClipLength * FireTime / Duration);
                // A short wrist snap, without the pistol's sustained muzzle rise.
                Weapon.FireWeight = (Definition->TaserModel ? .32f : 1.f) *
                    FMath::SmoothStep(0.f, FMath::Min(.028f, Duration * .3f), FireTime) *
                    (1.f - FMath::SmoothStep(Duration * .65f, Duration, FireTime));
            }
        }
        Weapon.bMeshSpaceFire = FireAsset && FireAsset->AdditiveAnimType == AAT_RotationOffsetMeshSpace;
    }
};
}

USDBWeaponOverlayAnimInstance::USDBWeaponOverlayAnimInstance()
{
    // Keep a single native asset set independent of Blueprint defaults saved before these clips existed.
    if (!HasAnyFlags(RF_ClassDefaultObject) || GetClass() != StaticClass()) return;
    PistolCover = ConstructorHelpers::FObjectFinder<UAnimSequence>(
        TEXT("/Game/Weapons/Pistol/Animations/SDB_Pistol_CoverAim.SDB_Pistol_CoverAim")).Object;
    for (const TCHAR* Name : SeatedNames)
    {
        const FString Path = FString::Printf(TEXT("/Game/Vehicles/Shared/Animations/SDB_AS_Pistol_%s.SDB_AS_Pistol_%s"), Name, Name);
        SeatedPistolClips.Add(ConstructorHelpers::FObjectFinder<UAnimSequence>(*Path).Object);
    }
}

float USDBWeaponOverlayAnimInstance::GetCoverWeight() const
{
    return GetProxyOnGameThread<FSDBWeaponOverlayProxy>().CoverWeight;
}

FName USDBWeaponOverlayAnimInstance::GetSeatedPistolClip() const
{
    return GetProxyOnGameThread<FSDBWeaponOverlayProxy>().Seated.EvaluatedClip;
}

void USDBWeaponOverlayAnimInstance::UpdateSeatedPassenger(const FTransform& Grip, const FTransform& Vehicle,
        const FVector& Window, const FVector& Target, bool bAim, float ShotAge, float DeltaSeconds)
{
    auto& Proxy = GetProxyOnGameThread<FSDBWeaponOverlayProxy>();
    const auto* Mesh = GetSkelMeshComponent();
    const FTransform& ToWorld = Mesh->GetComponentTransform();
    Proxy.UpperBody.BlendWeights[0] = 0.f;
    Proxy.bSeatedPistol = true;
    Proxy.bSeatedAimRequested = bAim;
    Proxy.GripTransform = Grip;
    const FVector Forward = Vehicle.GetUnitAxis(EAxis::X);
    Proxy.PistolForwardCS = ToWorld.InverseTransformVectorNoScale(Forward);
    Proxy.PistolDownCS = ToWorld.InverseTransformVectorNoScale(-Vehicle.GetUnitAxis(EAxis::Z));
    Proxy.WindowPose.Window = ToWorld.InverseTransformPosition(Vehicle.TransformPosition(Window));
    Proxy.WindowPose.Forward = Proxy.PistolForwardCS;
    Proxy.WindowPose.Up = -Proxy.PistolDownCS;
    if (bAim) Proxy.AimTargetCS = ToWorld.InverseTransformPosition(Target);
    const FVector Aim = Target - Mesh->GetSocketLocation(TEXT("head"));
    const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(Aim.Dot(Vehicle.GetUnitAxis(EAxis::Y)), Aim.Dot(Forward)));
    if (bAim)
    {
        // Keep a rearward look on the passenger side when the rival crosses +/-180 degrees.
        const float Desired = FMath::Clamp(Yaw < -90.f ? Yaw + 360.f : Yaw, 0.f, 210.f);
        Proxy.WindowPose.Turn = Proxy.Seated.Raise <= 0.f ? Desired :
            FMath::FInterpConstantTo(Proxy.WindowPose.Turn, Desired, DeltaSeconds, 125.f);
    }
    Proxy.Seated.UpdateReady(GetDefault<USDBWeaponOverlayAnimInstance>()->SeatedPistolClips,
                             bAim, Proxy.WindowPose.Turn, ShotAge, DeltaSeconds * .64f);
}

USkeletalMeshComponent* USDBWeaponOverlayAnimInstance::FindCharacterMesh(const AActor& Pawn)
{
    TInlineComponentArray<USkeletalMeshComponent*> Meshes(&Pawn);
    for (USkeletalMeshComponent* Mesh : Meshes)
        if (Mesh->GetName().StartsWith(TEXT("SkeletalMesh")) && Mesh->GetSkeletalMeshAsset()) return Mesh;
    return Meshes.IsEmpty() ? nullptr : Meshes[0];
}

FAnimInstanceProxy* USDBWeaponOverlayAnimInstance::CreateAnimInstanceProxy() { return new FSDBWeaponOverlayProxy(this); }
void USDBWeaponOverlayAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) { delete static_cast<FSDBWeaponOverlayProxy*>(InProxy); }
void USDBWeaponOverlayAnimInstance::StartVehicleExitBlend(TArray<FTransform>&& SourcePose, int32 PelvisBoneIndex,
                                                         const FTransform& SourcePelvis, float BlendSeconds)
{
    FSDBWeaponOverlayProxy& Proxy = GetProxyOnGameThread<FSDBWeaponOverlayProxy>();
    Proxy.VehicleExitPose = MoveTemp(SourcePose);
    Proxy.VehicleExitPelvisIndex = PelvisBoneIndex;
    Proxy.VehicleExitPelvis = SourcePelvis;
    Proxy.VehicleExitBlendStart = GetWorld()->GetTimeSeconds();
    Proxy.VehicleExitBlendSeconds = BlendSeconds;
    Proxy.VehicleExitBlendAlpha = 0.f;
}

float USDBWeaponOverlayAnimInstance::GetUpperBodyWeight() const { return GetProxyOnGameThread<FSDBWeaponOverlayProxy>().UpperBody.BlendWeights[0]; }
float USDBWeaponOverlayAnimInstance::GetAimWeight() const { return GetProxyOnGameThread<FSDBWeaponOverlayProxy>().Weapon.AimBlend.Alpha; }
float USDBWeaponOverlayAnimInstance::GetMovingWeight() const { return GetProxyOnGameThread<FSDBWeaponOverlayProxy>().Weapon.MovingBlend.Alpha; }
bool USDBWeaponOverlayAnimInstance::IsFirePoseReady() const
{
    const FSDBWeaponOverlayProxy& Proxy = GetProxyOnGameThread<FSDBWeaponOverlayProxy>();
    return Proxy.bFirePoseReady && Proxy.LastFirePoseSerial == Proxy.AimUpdateSerial;
}
bool USDBWeaponOverlayAnimInstance::IsArmsOnlyCarry() const { return GetProxyOnGameThread<FSDBWeaponOverlayProxy>().bArmsOnlyLayer; }
float USDBWeaponOverlayAnimInstance::GetLocomotionTorsoError() const { return GetProxyOnGameThread<FSDBWeaponOverlayProxy>().LocomotionTorsoError; }
