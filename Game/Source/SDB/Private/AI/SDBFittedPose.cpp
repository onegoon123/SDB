#include "AI/SDBFittedPose.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Sound/SoundWave.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/PackageName.h"
#include "TwoBoneIK.h"
#include "Weapons/SDBWeaponActor.h"
#include "World/SDBTrafficCitizen.h"
#include "World/SDBGestureIK.h"
#include "Components/StaticMeshComponent.h"

static TAutoConsoleVariable<float> CVarShoulderFit(TEXT("sdb.NPC.ShoulderFit"), 1.f,
    TEXT("Upper body fit for crowd bodies. 0 disables the correction."));

void USDBFittedPose::Bind(USkeletalMeshComponent& Driver, USkeletalMesh& Body)
{
    Source = &Driver;
    SetupAttachment(&Driver);
    SetVisibility(false);
    SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SetGenerateOverlapEvents(false);
    SetCanEverAffectNavigation(false);
    SetCastShadow(false);
    SetVisibleInRayTracing(false);
    PrimaryComponentTick.bCanEverTick = false;
    SetSkinnedAssetAndUpdate(&Body);
    RegisterComponent();

    const FReferenceSkeleton& Rig = Body.GetRefSkeleton();
    const FReferenceSkeleton& Original = Driver.GetSkeletalMeshAsset()->GetRefSkeleton();
    // Use component-space reference orientations. The two rigs have different
    // joint axes and some twist/corrective bones exist only on the fitted body.
    const auto Reference = [](const FReferenceSkeleton& Skeleton)
    {
        TArray<FTransform> Pose = Skeleton.GetRefBonePose();
        for (int32 I = 1; I < Pose.Num(); ++I)
            Pose[I] *= Pose[Skeleton.GetParentIndex(I)];
        return Pose;
    };
    SourceBones = Original.GetNum();
    const auto From = Reference(Original);
    const auto To = Reference(Rig);
    GripHand = Original.FindBoneIndex(TEXT("hand_r"));
    TriggerFinger = Rig.FindBoneIndex(TEXT("index_02_r"));
    Pelvis = Rig.FindBoneIndex(TEXT("pelvis"));
    Head = Rig.FindBoneIndex(TEXT("head"));
    if (Head != INDEX_NONE) HeadBindInverse = To[Head].Inverse();
    for (int32 I = 0; I < Rig.GetNum(); ++I)
    {
        if (Pelvis != INDEX_NONE && (I==Pelvis || Rig.BoneIsChildOf(I,Pelvis))) BodyChain.Add(I);
        if (Head != INDEX_NONE && (I==Head || Rig.BoneIsChildOf(I,Head))) HeadChain.Add(I);
        const int32 J = Original.FindBoneIndex(Rig.GetBoneName(I));
        const FQuat Basis = J == INDEX_NONE ? FQuat::Identity :
            From[J].GetRotation().Inverse() * To[I].GetRotation();
        Mapping.Add({Basis, J});
        if (I == Pelvis && J != INDEX_NONE && From[J].GetLocation().Z > 1.)
            HeightRatio = To[I].GetLocation().Z / From[J].GetLocation().Z;
    }
    // Both the street kit and the separate patrol kit use these body fits.
    // A face can be shared by several outfits, so use the body collection.
    FString Fit = FPackageName::GetShortName(Body.GetOutermost());
    if (Fit.RemoveFromStart(TEXT("MHCOL_NPC_")) || Fit.RemoveFromStart(TEXT("MHCOL_Patrol_")))
    {
        // Extra sleeve clearance in centimetres, only for a lowered arm.
        static const TMap<FString, double> Clearance = {
            {TEXT("F1"), .8}, {TEXT("F2"), .4}, {TEXT("F3"), 1.3}, {TEXT("F4"), 2.1},
            {TEXT("M1"), 1.8}, {TEXT("M2"), .5}, {TEXT("M3"), 2.2}, {TEXT("M4"), 2.}
        };
        ShoulderClearance = Clearance.FindRef(Fit);
        bAthletic = Fit == TEXT("M1") || Fit == TEXT("M3");
    }
    if (ShoulderClearance > 0.)
    {
        Chest = Rig.FindBoneIndex(TEXT("spine_05"));
        Neck = Rig.FindBoneIndex(TEXT("neck_01"));
        // Blend the taper across the full torso. Keep the spine and the neck
        // at the fitted lengths, independently of what the arms are doing.
        const auto Radius = [&](FName Bone, double Delta)
        {
            const int32 Index = Rig.FindBoneIndex(Bone);
            if (Index != INDEX_NONE) TorsoRadii.Emplace(Index, Delta);
        };
        if (bAthletic)
        {
            Radius(TEXT("spine_01"), .055);
            Radius(TEXT("spine_02"), .125);
            Radius(TEXT("spine_03"), .15);
            Radius(TEXT("spine_04"), .045);
            Radius(TEXT("spine_05"), -.11);
        }
        if (Chest == INDEX_NONE || Neck == INDEX_NONE) ShoulderClearance = 0.;
        for (int32 Side = 0; Side < 2; ++Side)
        {
            FArm& Arm = Arms[Side];
            Arm.Collar = Rig.FindBoneIndex(Side ? TEXT("clavicle_out_r") : TEXT("clavicle_out_l"));
            Arm.Pectoral = Rig.FindBoneIndex(Side ? TEXT("clavicle_pec_r") : TEXT("clavicle_pec_l"));
            Arm.Lat = Rig.FindBoneIndex(Side ? TEXT("spine_04_latissimus_r") : TEXT("spine_04_latissimus_l"));
        }
    }
    bHasLimbs = true;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        FArm& Arm = Arms[Side];
        Arm.Knuckle = Rig.FindBoneIndex(Side ? TEXT("middle_01_r") : TEXT("middle_01_l"));
        FLeg& Leg = Legs[Side];
        if (!Arm.Bind(Rig, Side ? TEXT("upperarm_r") : TEXT("upperarm_l"),
                      Side ? TEXT("lowerarm_r") : TEXT("lowerarm_l"), Side ? TEXT("hand_r") : TEXT("hand_l")) ||
            !Leg.Bind(Rig, Side ? TEXT("thigh_r") : TEXT("thigh_l"),
                      Side ? TEXT("calf_r") : TEXT("calf_l"), Side ? TEXT("foot_r") : TEXT("foot_l")) ||
            Mapping[Arm.End].SourceIndex == INDEX_NONE || Mapping[Leg.End].SourceIndex == INDEX_NONE)
        {
            bHasLimbs = false;
            ShoulderClearance = 0.;
            break;
        }
        Leg.Toe = Rig.FindBoneIndex(Side ? TEXT("ball_r") : TEXT("ball_l"));
        Leg.AnkleDelta = To[Leg.End].GetLocation().Z - From[Mapping[Leg.End].SourceIndex].GetLocation().Z;
        Arm.Length = FVector::Dist(To[Arm.Start].GetLocation(), To[Arm.Joint].GetLocation()) +
                     FVector::Dist(To[Arm.Joint].GetLocation(), To[Arm.End].GetLocation());

        // The two A-poses have different arm spread and forearm bend. Align
        // the segment directions, not just the local axes of the joints.
        const auto Align = [&](int32 Parent, int32 Child)
        {
            if (Child == INDEX_NONE) return;
            const int32 P = Mapping[Parent].SourceIndex, C = Mapping[Child].SourceIndex;
            if (P == INDEX_NONE || C == INDEX_NONE) return;
            const FVector Native = To[Child].GetLocation() - To[Parent].GetLocation();
            const FVector OriginalAxis = From[C].GetLocation() - From[P].GetLocation();
            Mapping[Parent].Basis = From[P].GetRotation().Inverse() *
                FQuat::FindBetweenVectors(Native, OriginalAxis) * To[Parent].GetRotation();
        };
        Align(Arm.Start, Arm.Joint);
        Align(Arm.Joint, Arm.End);
        Align(Arm.End, Rig.FindBoneIndex(Side ? TEXT("middle_01_r") : TEXT("middle_01_l")));
    }
    Driver.RegisterOnBoneTransformsFinalizedDelegate(
        FOnBoneTransformsFinalizedMultiCast::FDelegate::CreateUObject(this, &ThisClass::Publish));
    Publish();
}

// A strip in the curly bob cards is weighted to the root. Move the entire
// short hairstyle with the head while leaving its mesh in the bind pose.
bool USDBFittedPose::BindRigidHair(USkeletalMeshComponent& Hair)
{
    if (Head == INDEX_NONE || RigidHair.IsValid()) return false;
    RigidHair = &Hair;
    UpdateHair(GetComponentSpaceTransforms());
    return true;
}

void USDBFittedPose::UpdateHair(const TArray<FTransform>& Pose) const
{
    if (auto* Hair = RigidHair.Get(); Hair && Pose.IsValidIndex(Head))
    {
        FTransform Delta = HeadBindInverse * Pose[Head];
        Delta.AddToTranslation(OutfitOffset);
        Hair->SetRelativeTransform(Delta);
    }
}

bool USDBFittedPose::FLimb::Bind(const FReferenceSkeleton& Rig, FName A, FName B, FName C)
{
    Start = Rig.FindBoneIndex(A);
    Joint = Rig.FindBoneIndex(B);
    End = Rig.FindBoneIndex(C);
    if (Start == INDEX_NONE || Joint == INDEX_NONE || End == INDEX_NONE ||
        !Rig.BoneIsChildOf(Joint, Start) || !Rig.BoneIsChildOf(End, Joint)) return false;
    for (int32 I = Start; I < Rig.GetNum(); ++I)
    {
        if (I == End || Rig.BoneIsChildOf(I, End)) Tip.Add(I);
        else if (I == Joint || Rig.BoneIsChildOf(I, Joint)) Lower.Add(I);
        else if (I == Start || Rig.BoneIsChildOf(I, Start)) Upper.Add(I);
    }
    return true;
}

void USDBFittedPose::FLimb::Reach(TArray<FTransform>& Pose, const FVector& Goal, const FVector& Hint, bool bUsePole) const
{
    const FVector A = Pose[Start].GetLocation();
    const FVector B = Pose[Joint].GetLocation();
    const FVector C = Pose[End].GetLocation();
    if (C.Equals(Goal, .01) || (Goal - A).IsNearlyZero()) return;

    // Transport the animated bend plane to the new direction. A nearly
    // straight knee/elbow has no reliable pole, so blend in its rest direction.
    const FVector Axis = (C - A).GetSafeNormal();
    const FVector Bend = FVector::VectorPlaneProject(B - A, Axis);
    const FVector Pole = Bend + Hint * (1. - FMath::SmoothStep(.1, 2., Bend.Size()));
    const FQuat Turn = FQuat::FindBetweenNormals(Axis, (Goal - A).GetSafeNormal());
    FVector NewB, NewC;
    AnimationCore::SolveTwoBoneIK(A, B, C, A + (bUsePole ? Hint*40. : Turn.RotateVector(Pole)), Goal, NewB, NewC, false, 1., 1.);
    const FQuat U = FQuat::FindBetweenVectors(B - A, NewB - A);
    const FQuat L = FQuat::FindBetweenVectors(C - B, NewC - NewB);
    for (int32 I : Upper)
    {
        Pose[I].SetLocation(A + U.RotateVector(Pose[I].GetLocation() - A));
        Pose[I].SetRotation(U * Pose[I].GetRotation());
    }
    for (int32 I : Lower)
    {
        Pose[I].SetLocation(NewB + L.RotateVector(Pose[I].GetLocation() - B));
        Pose[I].SetRotation(L * Pose[I].GetRotation());
    }
    // Keep the original hand/foot rotation, including the finger or toe pose.
    for (int32 I : Tip) Pose[I].AddToTranslation(NewC - C);
}

void USDBFittedPose::FitUpperBody(TArray<FTransform>& Pose) const
{
    const double Strength = FMath::Clamp(CVarShoulderFit.GetValueOnGameThread(), 0.f, 1.5f);
    if (Strength <= 0.) return;
    for (const auto& [Index, Delta] : TorsoRadii)
    {
        const double Radius = 1. + Strength * Delta;
        Pose[Index].MultiplyScale3D(FVector(1., Radius, Radius));
    }
    const double Amount = ShoulderClearance * Strength;
    const FVector Up = (Pose[Neck].GetLocation() - Pose[Chest].GetLocation()).GetSafeNormal();
    // The pectoral and lat helpers are separate from the arm chains. Recess
    // them in the chest plane so the shirt follows the rib cage while turning.
    const auto Taper = [&](int32 Index, double Fraction)
    {
        if (Index == INDEX_NONE) return;
        const FVector Radial = FVector::VectorPlaneProject(Pose[Index].GetLocation() - Pose[Chest].GetLocation(), Up);
        Pose[Index].AddToTranslation(-Radial * (Fraction * Strength));
    };
    for (const FArm& Arm : Arms)
    {
        if (bAthletic)
        {
            Taper(Arm.Pectoral, .18);
            Taper(Arm.Lat, .045);
        }
    }
    if (bSeated) return;
    const FVector Across = FVector::VectorPlaneProject(
        Pose[Arms[1].Start].GetLocation() - Pose[Arms[0].Start].GetLocation(), Up).GetSafeNormal();
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const FArm& Arm = Arms[Side];
        const FVector Shoulder = Pose[Arm.Start].GetLocation();
        const FVector Elbow = Pose[Arm.Joint].GetLocation();
        const FVector Wrist = Pose[Arm.End].GetLocation();
        const FVector Upper = Shoulder - Elbow;
        const FVector Lower = Elbow - Wrist;
        const double Weight = FMath::SmoothStep(.73, .97, Up.Dot(Upper.GetSafeNormal())) *
            FMath::SmoothStep(.18, .78, Up.Dot(Lower.GetSafeNormal()));
        if (Weight <= 0.) continue;

        // Solve from the wrist back towards the shoulder. Keep hand contacts,
        // segment lengths and the twist of each segment's corrective bones.
        const FVector Out = Across * ((Side ? 1. : -1.) * Amount * Weight);
        if (Arm.Collar != INDEX_NONE)
            Pose[Arm.Collar].AddToTranslation(Out * .4 - Up * (.65 * Amount * Weight));
        const FVector NewElbow = Wrist + (Lower + Out * 1.26).GetSafeNormal() * Lower.Size();
        const FVector NewShoulder = NewElbow + (Shoulder + Out - NewElbow).GetSafeNormal() * Upper.Size();
        const auto Swing = [&Pose](const TArray<int32>& Chain, const FVector& Pivot,
            const FVector& Target, const FQuat& Rotation)
        {
            for (const int32 I : Chain)
            {
                FTransform& Bone = Pose[I];
                Bone.SetLocation(Target + Rotation.RotateVector(Bone.GetLocation() - Pivot));
                Bone.SetRotation(Rotation * Bone.GetRotation());
            }
        };
        Swing(Arm.Lower, Wrist, Wrist, FQuat::FindBetweenVectors(Lower, NewElbow - Wrist));
        Swing(Arm.Upper, Elbow, NewElbow, FQuat::FindBetweenVectors(Upper, NewShoulder - NewElbow));
        // Restore the sleeve cross-section lost to linear skinning near the
        // armpit. Scale locally after FK so this cannot lengthen the arm.
        if (!bAthletic) continue;
        const double UpperRadius = 1. + .095 * Strength * Weight;
        const double LowerRadius = 1. - .10 * Strength * Weight;
        for (int32 I : Arm.Upper) Pose[I].MultiplyScale3D(FVector(1., UpperRadius, UpperRadius));
        for (int32 I : Arm.Lower) Pose[I].MultiplyScale3D(FVector(1., LowerRadius, LowerRadius));
    }
}

void USDBFittedPose::FitContacts(TArray<FTransform>& Pose, const TArray<FTransform>& Motion, bool bGrip) const
{
    const auto SourcePosition = [&](int32 I) { return Motion[Mapping[I].SourceIndex].GetLocation(); };
    const FVector Forward = Pose[0].GetRotation().GetAxisY();
    if (!bSeated)
    {
        // Preserve the source stride during stance, then release the foot as
        // it swings. Work in mesh space so slopes and GASP foot IK survive.
        for (const FLeg& Leg : Legs)
        {
            const FVector Ankle = SourcePosition(Leg.End);
            const double Elevation = Ankle.Z - Pose[0].GetLocation().Z;
            const double Plant = 1. - FMath::SmoothStep(15., 32., Elevation);
            if (Plant <= 0.) continue;
            const FVector Foot = Pose[Leg.End].GetLocation();
            FVector Target = Ankle;
            Target.Z += Leg.AnkleDelta;
            if (Leg.Toe != INDEX_NONE && Mapping[Leg.Toe].SourceIndex != INDEX_NONE)
            {
                // On toe-off match the ball's travel rather than pinning the heel.
                const FVector Ball = SourcePosition(Leg.Toe);
                const FVector Offset = Pose[Leg.Toe].GetLocation() - Foot;
                const double Roll = FMath::SmoothStep(8., 15., Ankle.Z - Ball.Z);
                Target = FMath::Lerp(Target, Ball - Offset + FVector(0,0,Leg.AnkleDelta), Roll);
                Target.Z = FMath::Max(Target.Z, Ball.Z - 2. - Offset.Z);
            }
            Leg.Reach(Pose, FMath::Lerp(Foot, Target, Plant), Forward);
        }
    }
    if (!bGrip && !bSeated) return;

    FVector Shift = -OutfitOffset;
    if (bGrip && !bSeated)
    {
        // A prop moves with the wielder. Preserve both grip points as one
        // rigid pair, centred on the fitted reach, even on short characters.
        Shift = FVector::ZeroVector;
        for (const FArm& Arm : Arms)
            Shift += .5 * (Pose[Arm.End].GetLocation() - SourcePosition(Arm.End));
        for (int32 Iteration = 0; Iteration < 3; ++Iteration)
            for (const FArm& Arm : Arms)
            {
                const FVector Delta = SourcePosition(Arm.End) + Shift - Pose[Arm.Start].GetLocation();
                Shift += Delta.GetClampedToMaxSize(Arm.Length - .2) - Delta;
            }
    }
    for (const FArm& Arm : Arms)
    {
        // A steering wheel is fixed in vehicle space, unlike a weapon.
        const FVector Target = SourcePosition(Arm.End) + Shift;
        Arm.Reach(Pose, Target, FVector::DownVector);
    }
}

void USDBFittedPose::FArm::Gesture(TArray<FTransform>& Pose, const FVector& Goal, const FVector& Pole,
    double Weight, const FVector& PalmDirection) const
{
    const FVector A=Pose[Start].GetLocation(), B=Pose[Joint].GetLocation(), C=Pose[End].GetLocation();
    const SDBGesture::FArmMotion Motion(A,B,C,Goal,Pole,Weight);
    const auto MoveChain = [&Pose](const TArray<int32>& Bones, const FVector& Pivot, const FVector& To, const FQuat& Delta)
    {
        for (const int32 I : Bones)
        {
            Pose[I].SetLocation(To + Delta.RotateVector(Pose[I].GetLocation()-Pivot));
            Pose[I].SetRotation(Delta * Pose[I].GetRotation());
        }
    };
    MoveChain(Upper,A,A,Motion.Upper);
    MoveChain(Lower,B,Motion.Elbow,Motion.Lower);

    // Grip details may turn the palm a little, never reverse it relative to the forearm.
    FQuat Hand=Motion.Lower;
    if (Knuckle!=INDEX_NONE && !PalmDirection.IsNearlyZero())
    {
        const FVector Palm=Hand.RotateVector(Pose[Knuckle].GetLocation()-C);
        if (!Palm.IsNearlyZero())
        {
            const FQuat Aim=FQuat::FindBetweenVectors(Palm,PalmDirection);
            const double Limit=FMath::DegreesToRadians(22.)*Weight;
            const double Alpha=FMath::Min(1.,Limit/FMath::Max(Aim.GetAngle(),.001));
            Hand=FQuat::Slerp(FQuat::Identity,Aim,Alpha)*Hand;
        }
    }
    MoveChain(Tip,C,Motion.Wrist,Hand);
}

void USDBFittedPose::PoseCitizen(TArray<FTransform>& Pose, ASDBTrafficCitizen& Person, double Now)
{
    if (Person.IsDown() || Head == INDEX_NONE || Pelvis == INDEX_NONE) return;
    const bool Casual = Person.State == ESDBCitizenState::Walking && !Person.IsEscaping();
    const double Duck = Now < Person.DuckUntil ?
        FMath::SmoothStep(0.,.15,FMath::Min(Now-Person.FlinchFrom,Person.DuckUntil-Now)) : 0.;
    if (Person.IsProne(Now))
    {
        const double Fall=FMath::SmoothStep(0.,.38,Now-Person.RiseAt+2.45)*FMath::SmoothStep(0.,.62,Person.RiseAt-Now);
        const FVector Hip=Pose[Pelvis].GetLocation();
        const FQuat Roll(FVector::ForwardVector,Fall*1.48);
        const FVector Landing=FVector(Hip.X,Hip.Y-32.,Pose[0].GetLocation().Z+18.);
        for (int32 Bone : BodyChain)
        {
            const FVector P=FMath::Lerp(Hip,Landing,Fall)+Roll.RotateVector(Pose[Bone].GetLocation()-Hip);
            Pose[Bone].SetLocation(P);
            Pose[Bone].SetRotation(Roll*Pose[Bone].GetRotation());
        }
        for (int32 I=0;I<2;++I)
        {
            const double Side=I ? -1. : 1.;
            Legs[I].Reach(Pose,FMath::Lerp(Pose[Legs[I].End].GetLocation(),Landing+FVector(Side*19.,70.,-7.),Fall),FVector::UpVector,true);
            Arms[I].Reach(Pose,FMath::Lerp(Pose[Arms[I].End].GetLocation(),Landing+FVector(Side*45.,-25.,-5.),Fall),FVector(Side,-1.,0.),true);
        }
        return;
    }
    if (Now<Person.LimpUntil && Person.GetVelocity().SizeSquared2D()>100.)
    {
        const double Dip=.5+.5*FMath::Sin(Now*8.6);
        for (int32 Bone : BodyChain) Pose[Bone].AddToTranslation(FVector(3.*Dip,0.,-6.*Dip));
    }
    if (!Casual && !Person.IsDriving() && Duck<=0.) return;
    const double Phase = Now*(1.45 + .09*(Person.GetUniqueID()%5)) + Person.GetUniqueID()%19;
    const double Idle = FMath::SmoothStep(0.,.38,FMath::Min(Now-Person.IdleFrom,Person.IdleUntil-Now));
    const double Read = Person.bBrowsing ? Idle : 0.;
    const double Talk = Person.Partner.IsValid() ? Idle : 0.;
    const double Step = FMath::Min(1.,Person.GetVelocity().Size2D()/115.);
    const double Style = (int32(Person.GetUniqueID()%5)-2)*.5;
    if (Duck>0.)
    {
        // The foot solver restores the planted feet after the hips dip.
        const FVector Hip = Pose[Pelvis].GetLocation();
        const FQuat Curl(FVector::ForwardVector,-.39*Duck);
        for (int32 I : BodyChain)
        {
            const FVector Relative = Pose[I].GetLocation()-Hip;
            Pose[I].SetLocation(Hip+FVector(0,-7.,-31.)*Duck+Curl.RotateVector(Relative));
            Pose[I].SetRotation(Curl*Pose[I].GetRotation());
        }
    }
    const FVector Skull=Pose[Head].GetLocation();
    double Desired = 0.;
    if (Now < Person.LookUntil && !Person.bBrowsing)
    {
        const FVector Local = GetComponentTransform().InverseTransformPosition(Person.LookAtPoint);
        const FVector D = Local - Skull;
        Desired = FMath::Clamp(FMath::Atan2(-D.X,D.Y),-.97,.97);
    }
    const double Dt = FMath::Clamp(Now-LastLookUpdate,0.,.25);
    LastLookUpdate=Now;
    LookYaw = FMath::FInterpTo(LookYaw,Desired,Dt,6.);
    const double Rest = Casual ? (1.-Step)*.07*FMath::Sin(Phase) : 0.;
    const FQuat Turn = FQuat(FVector::UpVector,LookYaw+Rest) *
        FQuat(FVector::ForwardVector,(Person.bRecording ? -.07 : -.43)*Read-.32*Duck+.09*Talk*FMath::Sin(Phase*3.));
    for (int32 I : HeadChain)
    {
        Pose[I].SetLocation(Skull + Turn.RotateVector(Pose[I].GetLocation()-Skull));
        Pose[I].SetRotation(Turn*Pose[I].GetRotation());
    }
    if (bSeated) return;
    for (int32 I=0; I<2; ++I)
    {
        const FArm& Arm = Arms[I];
        const double Sign = I ? -1. : 1.;
        const FVector Wrist = Pose[Arm.End].GetLocation();
        const FVector Pole(Sign*.38,.04,-1.);
        if (Duck>0.)
        {
            const bool Medic=Person.ActorHasTag(TEXT("Medic"));
            const FVector Goal=Medic ? FVector(Sign*14.,33.,-44.+3.*FMath::Sin(Phase*4.)) :
                FVector(Sign*17.,12.,-4.+I*2.);
            Arm.Gesture(Pose,Skull+Goal,Pole,Duck);
        }
        else if (!I && Person.HasUmbrella())
        {
            const FVector Target=Skull+FVector(19.,21.,-27.);
            Arm.Gesture(Pose,Target,Pole,1.,FVector(-.48,1.,.12));
            Person.Umbrella->SetRelativeLocation(Pose[Arm.End].GetLocation()+OutfitOffset+FVector(-3.,3.,0.));
        }
        else if (Read>0.)
        {
            const FVector Goal=Skull+FVector(Sign*6.,30.,(Person.bRecording ? -9. : -28.)+FMath::Sin(Phase*2.));
            Arm.Gesture(Pose,Goal,Pole,Read,FVector(-Sign*.55,.45,.85));
        }
        else if (Talk>0.)
        {
            const double Speaking=Person.GetUniqueID()<Person.Partner->GetUniqueID() ? 1. : -1.;
            const double Gesture=FMath::Clamp(.5+.65*Speaking*FMath::Sin((Now-Person.IdleFrom)*2.7),0.,1.);
            const FVector Goal=Skull+FVector(Sign*(19.+Gesture*7.),29.+4.*FMath::Cos(Phase*4.),-44.+Gesture*13.);
            Arm.Gesture(Pose,Goal,Pole,Talk*(I ? 1. : .52),FVector(-Sign*.35,1.,.16));
        }
        else
        {
            const FVector Shoulder=Pose[Arm.Start].GetLocation();
            FVector Target=Wrist;
            Target.Y+=Step*Style*.17*(Wrist.Y-Shoulder.Y)+(1.-Step)*Sign*1.8*FMath::Sin(Phase);
            Target.X+=Sign*Style*1.4;
            Arm.Reach(Pose,Target,FVector(Sign*.5,-.5,-1.));
        }
    }
}

void USDBFittedPose::BeginCuff(USkeletalMeshComponent& Subject)
{
    if (!bHasLimbs || Pelvis == INDEX_NONE || CuffTarget.IsValid()) return;
    CuffTarget = &Subject;
    CuffStart = GetWorld()->GetTimeSeconds();
    bLatched = false;
    auto* Model = LoadObject<UStaticMesh>(nullptr,TEXT("/Game/Street/SM_Cuff.SM_Cuff"));
    if (!Model) return;
    for (int32 I=0; I<2; ++I)
    {
        // Owned by the arrested pawn, so the restraints disappear on respawn.
        auto* Ring = NewObject<UStaticMeshComponent>(Subject.GetOwner());
        Ring->SetStaticMesh(Model);
        Ring->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Ring->SetCanEverAffectNavigation(false);
        Ring->SetupAttachment(&Subject, I ? TEXT("hand_r") : TEXT("hand_l"));
        Ring->SetVisibility(false);
        Ring->ComponentTags.Add(TEXT("SDB.Cuff"));
        Ring->RegisterComponent();
        Cuffs[I] = Ring;
    }
}

void USDBFittedPose::PoseArrest(TArray<FTransform>& Pose)
{
    const double Elapsed = LastPublish-CuffStart;
    if (Elapsed > 2.1) { CuffTarget.Reset(); return; }
    const double Bend = FMath::SmoothStep(0.,.46,Elapsed);
    const FVector Wrists[] = {
        GetComponentTransform().InverseTransformPosition(CuffTarget->GetSocketLocation(TEXT("hand_l"))),
        GetComponentTransform().InverseTransformPosition(CuffTarget->GetSocketLocation(TEXT("hand_r")))
    };
    const FVector Hip = Pose[Pelvis].GetLocation();
    const FVector To = (Wrists[0]+Wrists[1])*.5-Hip;
    // The last running stride can still be facing away from a sliding subject.
    // Pivot the fitted stance before flexing the hips, never lean backwards.
    const FVector ShoulderAxis = Pose[Arms[0].Start].GetLocation()-Pose[Arms[1].Start].GetLocation();
    const FVector Facing = FVector::CrossProduct(FVector::UpVector,ShoulderAxis).GetSafeNormal2D(UE_SMALL_NUMBER,FVector::RightVector);
    const FVector Aim = To.GetSafeNormal2D(1.,Facing);
    const double Yaw = FMath::Atan2(FVector::CrossProduct(Facing,Aim).Z,Facing.Dot(Aim));
    const FQuat Turn(FVector::UpVector,Yaw*FMath::SmoothStep(0.,.29,Elapsed));
    const FVector Forward = Turn.RotateVector(Facing);
    const FVector Across = FVector::CrossProduct(Forward,FVector::UpVector);
    const double Low = FMath::SmoothStep(12.,78.,-To.Z);
    const FQuat Lean = FQuat(-Across,(.41+.68*Low)*Bend)*Turn;
    const FVector Shift = Bend*(Forward*FMath::Clamp((To.Size2D()-50.)*.36,-16.,18.)-FVector::UpVector*(11.+39.*Low));
    const FVector Feet[] = {Pose[Legs[0].End].GetLocation(),Pose[Legs[1].End].GetLocation()};
    for (int32 Bone : BodyChain)
    {
        Pose[Bone].SetLocation(Hip+Shift+Lean.RotateVector(Pose[Bone].GetLocation()-Hip));
        Pose[Bone].SetRotation(Lean*Pose[Bone].GetRotation());
    }
    const bool Swap = (Wrists[1]-Wrists[0]).Dot(Pose[Arms[0].Start].GetLocation()-Pose[Arms[1].Start].GetLocation())>0.;
    for (int32 I=0; I<2; ++I)
    {
        const double Side = I ? -1. : 1.;
        FVector Plant = Hip + Across*Side*18. + Forward*(I ? -19. : 8.);
        Plant.Z = Pose[0].GetLocation().Z + 9. + Legs[I].AnkleDelta;
        const FVector Foot = FMath::Lerp(Feet[I], Plant, Bend);
        Legs[I].Reach(Pose,Foot,Forward+Across*Side*.45,true);
        for (int32 Bone : Legs[I].Tip)
        {
            Pose[Bone].SetLocation(Foot+Turn.RotateVector(Pose[Bone].GetLocation()-Foot));
            Pose[Bone].SetRotation(Turn*Pose[Bone].GetRotation());
        }
        const double Time = Elapsed - .15*I;
        const auto& Arm = Arms[Swap ? 1-I : I];
        const FVector Goal = Wrists[I]+FVector::UpVector*4.;
        Arm.Reach(Pose,FMath::Lerp(Pose[Arm.End].GetLocation(),Goal,FMath::SmoothStep(.05,.47,Time)),
                  FVector::DownVector-Forward*.4);
        if (auto* Ring = Cuffs[I].Get(); Ring && Time>.37)
        {
            const double Open = 1.-FMath::SmoothStep(.37,.56,Time);
            Ring->SetVisibility(true);
            Ring->SetRelativeScale3D(FVector(1.,1.+Open*.42,1.+Open*.42));
            Ring->SetWorldLocation(GetComponentTransform().TransformPosition(FMath::Lerp(Wrists[I],Pose[Arm.End].GetLocation(),Open)));
        }
    }
    if (!bLatched && Elapsed>.54)
    {
        bLatched = true;
        UGameplayStatics::PlaySoundAtLocation(this, LoadObject<USoundWave>(nullptr, TEXT("/Game/Street/S_Cuff.S_Cuff")),
            CuffTarget->GetSocketLocation(TEXT("hand_l")), .8f);
    }
}

void USDBFittedPose::Publish()
{
    const auto* Driver = Source.Get();
    if (!Driver || !IsRegistered() || !GetSkinnedAsset()) return;
    const auto& Motion = Driver->GetComponentSpaceTransforms();
    auto& Pose = GetEditableComponentSpaceTransforms();
    if (Pose.Num() != Mapping.Num() || Motion.Num() != SourceBones || Motion.IsEmpty()) return;
    int32 Detail = 0;
    if (const auto* PC = GetWorld()->GetFirstPlayerController(); PC && PC->GetPawn())
    {
        const double D2 = FVector::DistSquared(GetComponentLocation(), PC->GetPawn()->GetActorLocation());
        Detail = D2 < FMath::Square(1200.) ? 1 : D2 < FMath::Square(3000.) ? 2 : 3;
        // Throttle only the decorative outfit. The source still drives the
        // seat, door animation and weapon hit bodies at their original rate.
        if (LastPublish >= 0. && bPublishedSeated == bSeated)
        {
            const double Age = GetWorld()->GetTimeSeconds() - LastPublish;
            // The fitted leader itself is invisible. Use the owner's render
            // time so any visible follower restores the full pose immediately.
            if (D2 > FMath::Square(1200.) && Age < .1 && !GetOwner()->WasRecentlyRendered(.3f)
                && !Driver->IsSimulatingPhysics()) return;
            if (bPatrol && bSeated && D2 > FMath::Square(4000.) &&
                Age < (D2 > FMath::Square(8000.) ? 1./10. : 1./20.)) return;
        }
    }
    LastPublish = GetWorld()->GetTimeSeconds();
    bPublishedSeated = bSeated;
    const FReferenceSkeleton& Rig = GetSkinnedAsset()->GetRefSkeleton();
    const auto& Ref = Rig.GetRefBonePose();
    for (int32 I = 0; I < Pose.Num(); ++I)
    {
        const FBone& Bone = Mapping[I];
        Pose[I] = I == 0 ? Ref[I] : Ref[I] * Pose[Rig.GetParentIndex(I)];
        if (!Motion.IsValidIndex(Bone.SourceIndex)) continue;
        const FTransform& Animated = Motion[Bone.SourceIndex];
        Pose[I].SetRotation(Animated.GetRotation() * Bone.Basis);
        if (I == 0) Pose[I].SetLocation(Animated.GetLocation());
        if (I == Pelvis)
        {
            // Keep the vehicle's seat anchor. On foot, scale the hip height
            // relative to the animated root, leaving horizontal travel intact.
            FVector Hip = Animated.GetLocation();
            if (!bSeated) Hip.Z = Pose[0].GetLocation().Z + (Hip.Z - Pose[0].GetLocation().Z) * HeightRatio;
            Pose[I].SetLocation(Hip);
        }
    }
    if (ShoulderClearance > 0.) FitUpperBody(Pose);
    ASDBWeaponActor* Weapon = nullptr;
    USceneComponent* Phone = nullptr;
    if (!bSeated && Motion.IsValidIndex(GripHand))
    {
        for (USceneComponent* Child : Driver->GetAttachChildren())
        {
            if (!Child || Child->GetAttachSocketName() != TEXT("hand_r")) continue;
            if (Child->ComponentHasTag(TEXT("SDB.Phone")) && Child->IsVisible()) Phone = Child;
            Weapon = Cast<ASDBWeaponActor>(Child->GetOwner());
            if (Weapon) break;
        }
    }
    bool bGrip = Weapon != nullptr;
#if WITH_EDITOR
    bGrip |= GetOwner()->ActorHasTag(TEXT("SDB.Test.Grip"));
#endif
    if (bHasLimbs && !Driver->IsSimulatingPhysics() && !Driver->IsSimulatingPhysics(TEXT("pelvis")))
    {
        auto* Person = Cast<ASDBTrafficCitizen>(GetOwner());
        // During a get-up both hands and feet belong to the recovery animation.
        if (!Person || !Person->IsInImpact())
        {
            if (Person) PoseCitizen(Pose,*Person,LastPublish);
            if (!Person || !Person->IsProne(LastPublish)) FitContacts(Pose, Motion, bGrip);
        }
        if (CuffTarget.IsValid()) PoseArrest(Pose);
    }

    if (Phone && bHasLimbs)
    {
        // The phone stays parented to the animated skeleton even if clothing
        // streams in after the call begins. Preserve its original palm offset.
        const FArm& Arm = Arms[1];
        if (Head != INDEX_NONE && Mapping[Head].SourceIndex != INDEX_NONE)
        {
            const FVector EarOffset = Motion[GripHand].GetLocation() - Motion[Mapping[Head].SourceIndex].GetLocation();
            const FVector Hand = Pose[Arm.End].GetLocation();
            const double NearEar = 1. - FMath::SmoothStep(16., 36., EarOffset.Size());
            Arm.Reach(Pose, FMath::Lerp(Hand, Pose[Head].GetLocation() + EarOffset, NearEar), FVector::DownVector);
        }
        const FVector Palm = Motion[GripHand].InverseTransformPosition(Pose[Arm.End].GetLocation() + OutfitOffset);
        const auto* Citizen = Cast<ASDBTrafficCitizen>(GetOwner());
        const bool Browse = Citizen && Citizen->bBrowsing;
        if (Browse)
        {
            const FVector Wrist = Pose[Arm.End].GetLocation();
            const FVector Across = ((Pose[Arms[0].End].GetLocation()-Wrist)*.5).GetClampedToMaxSize(5.5);
            Phone->SetRelativeLocation(Motion[GripHand].InverseTransformPosition(Wrist+Across+OutfitOffset+FVector(0,3,6)));
            Phone->SetRelativeRotation(Motion[GripHand].GetRotation().Inverse()*FRotator(63,90,0).Quaternion());
        }
        else
        {
            Phone->SetRelativeLocation(Palm + FVector(-4,0,0));
            Phone->SetRelativeRotation(FQuat::Identity);
        }
    }
    if (Weapon && bHasLimbs)
    {
        // Preserve the authored hand orientation and muzzle direction. Derive the
        // translation from the original grip every frame, never last frame's offset.
        const bool bTrigger = Pose.IsValidIndex(TriggerFinger) && Weapon->ActorHasTag(TEXT("SDB.Police.Taser"));
        const FVector Contact = Pose[bTrigger ? TriggerFinger : Arms[1].End].GetLocation() + OutfitOffset;
        const FVector Local = Motion[GripHand].InverseTransformPosition(Contact);
        Weapon->SetActorRelativeLocation(bTrigger ? Local : Weapon->GetGripOffset() + Local);
    }
    UpdateHair(Pose);
    bNeedToFlipSpaceBaseBuffers = true;
    FinalizeBoneTransform();
    if (Detail && GetForcedLOD() != Detail) SetForcedLOD(Detail);
    UpdateLODStatus();
    RefreshFollowerComponents();
}
