#include "World/SDBTrafficCitizen.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "AI/SDBNPCComponent.h"
#include "World/SDBCitizenGesture.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Combat/SDBHealthComponent.h"
#include "Combat/SDBFightComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehiclePose.h"
#include "Weapons/SDBWeaponEffectsSubsystem.h"

namespace
{
constexpr float CitizenHeight = 89.f;
constexpr float CitizenRadius = 32.f;
constexpr float CitizenSole = 2.f;
}

ASDBTrafficCitizen::ASDBTrafficCitizen()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.bStartWithTickEnabled = false;
    AutoPossessAI = EAutoPossessAI::Disabled;
    SetCanBeDamaged(true);
    Capsule = CreateDefaultSubobject<UCapsuleComponent>(TEXT("Capsule"));
    SetRootComponent(Capsule);
    Capsule->InitCapsuleSize(CitizenRadius, CitizenHeight);
    Capsule->SetCollisionProfileName(TEXT("Pawn"));
    Capsule->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    Capsule->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Block);
    Capsule->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
    Capsule->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
    Capsule->SetCanEverAffectNavigation(false);
    Body = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("SkeletalMesh"));
    Body->SetupAttachment(Capsule);
    Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Body->SetCollisionObjectType(ECC_Pawn);
    Body->SetCanEverAffectNavigation(false);
    Body->SetCastShadow(false);
    Body->SetVisibleInRayTracing(false);
    Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
    Health = CreateDefaultSubobject<USDBHealthComponent>(TEXT("Health"));
}

void ASDBTrafficCitizen::Configure(USkeletalMesh* Model, UAnimSequence* Walk, UAnimSequence* Run, float RunClipSpeed, FName TrafficRole)
{
    Tags.Add(TEXT("SDB.Hanbit.Citizen"));
    Tags.Add(TrafficRole);
    Health->OnHealthChanged.AddUObject(this, &ThisClass::HealthChanged);
    Body->SetSkeletalMeshAsset(Model);
    Body->SetForcedLOD(1);
    Identity=USDBNPCComponent::Install(*this,ESDBNPCGroup::Civilian,Body);
    CruiseScale=Identity->SpeedScale;
    Pace = .86f + .06f * (GetUniqueID()%6);
    NextIdle = GetWorld()->GetTimeSeconds() + 2. + GetUniqueID()%13;
    Health->ConfigureNpcHitDetection();
    if (const auto* PC = Cast<ASDBPlayerController>(GetWorld()->GetFirstPlayerController()))
        Health->ConfigureHitReaction(PC->WeaponOverlayClass);
    const TCHAR* Idle = Walk->GetFName() == TEXT("MM_Walk_Fwd") ?
        TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Manny/MM_Idle.MM_Idle") :
        Walk->GetFName() == TEXT("MF_Walk_Fwd") ?
        TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Quinn/MF_Idle.MF_Idle") :
        TEXT("/Game/Characters/UEFN_Mannequin/Animations/Idle/M_Relaxed_Stand_Idle_Loop.M_Relaxed_Stand_Idle_Loop");
    IdleAnimation = LoadObject<UAnimSequence>(nullptr,Idle);
    WalkAnimation = Walk;
    if (!IdleAnimation || IdleAnimation->GetSkeleton() != Walk->GetSkeleton()) IdleAnimation = Walk;
    RunAnimation = Run;
    ClipSpeed = RunClipSpeed;
    if (auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>())
        Effects->OnGunshotNoise.AddUObject(this, &ThisClass::HearGunshot);
    StartWalking();
}

void ASDBTrafficCitizen::EndPlay(const EEndPlayReason::Type Reason)
{
    if (UWorld* World = GetWorld())
        if (auto* Effects = World->GetSubsystem<USDBWeaponEffectsSubsystem>())
            Effects->OnGunshotNoise.RemoveAll(this);
    Super::EndPlay(Reason);
}

void ASDBTrafficCitizen::Gesture(bool Calling,bool Counter,float Duration)
{
    Body->SetAnimInstanceClass(USDBCitizenGesture::StaticClass());
    if (auto* Anim=Cast<USDBCitizenGesture>(Body->GetAnimInstance()))
        Anim->Start(*IdleAnimation,Calling,Counter,Duration);
    WalkVelocity=FVector::ZeroVector;
}

void ASDBTrafficCitizen::BeginCall(double Seconds)
{
    CancelRoutine();
    State=ESDBCitizenState::Calling;
    Gesture(true,false,Seconds);
    ShowPhone();
}

void ASDBTrafficCitizen::ShowPhone()
{
    if (!Phone)
    {
        Phone=NewObject<UStaticMeshComponent>(this);
        Phone->SetStaticMesh(LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Cube.Cube")));
        if (auto* Case = LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Street/M_StreetGrip.M_StreetGrip")))
            Phone->SetMaterial(0,Case);
        Phone->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Phone->SetCanEverAffectNavigation(false);
        Phone->ComponentTags.Add(TEXT("SDB.Phone"));
        Phone->SetupAttachment(Body,TEXT("hand_r"));
        Phone->SetRelativeLocation(FVector(-4,0,0));
        Phone->SetRelativeScale3D(FVector(.14,.072,.012));
        Phone->RegisterComponent();
    }
    Phone->SetVisibility(true);
}

void ASDBTrafficCitizen::EndCall()
{
    if (Phone) Phone->SetVisibility(false);
    if (State!=ESDBCitizenState::Calling) return;
    State=ActorHasTag(TEXT("Displaced")) ? ESDBCitizenState::Leaving : ESDBCitizenState::Walking;
    StartWalking();
}

void ASDBTrafficCitizen::React(APawn& Player,bool Attacked)
{
    const double Now=GetWorld()->GetTimeSeconds();
    if (!Identity || IsDown() || IsInImpact() || IsDriving() || IsEscaping() || State == ESDBCitizenState::Fighting || Now<NextReaction) return;
    CancelRoutine();
    EndCall();
    NextReaction=Now+2.5;
    if (Identity->Disposition==ESDBDisposition::Timid || Health->GetHealth()<35.f)
    {
        HearGunshot(Player.GetActorLocation());
        return;
    }
    const bool Bold=Attacked && Identity->Disposition==ESDBDisposition::Bold;
    State=Bold ? ESDBCitizenState::Confronting : ESDBCitizenState::Defending;
    Threat=&Player;
    ReactionUntil=Now+(Bold ? 1.4 : .9);
    CounterAt=Bold && Attacked ? Now+.48 : 0.;
    Gesture(false,CounterAt>0.,ReactionUntil-Now);
    SetActorTickEnabled(true);
}

void ASDBTrafficCitizen::ReactToMelee(APawn& Player, bool bCounter)
{
    // Damage and any incident have already been recorded. Only a confirmed
    // on-foot strike can escalate a civilian reaction into a sustained fight.
    if (!Identity || !Health->IsAlive() || IsInImpact() || IsDriving() || IsEscaping() || GetAttachParentActor()) return;
    if (Identity->Disposition == ESDBDisposition::Timid || Health->GetHealth() < 35.f)
    {
        HearGunshot(Player.GetActorLocation());
        return;
    }
    if (Identity->Disposition != ESDBDisposition::Bold)
    {
        React(Player, true);
        return;
    }
    const double Now = GetWorld()->GetTimeSeconds();
    if (State != ESDBCitizenState::Fighting)
    {
        CancelRoutine();
        EndCall();
        SetPoseInterval(0.f);
        StartWalking();
        if (const auto* PC = Cast<ASDBPlayerController>(Player.GetController()))
            Health->ConfigureHitReaction(PC->WeaponOverlayClass);
        State = ESDBCitizenState::Fighting;
        Threat = &Player;
        SetActorTickEnabled(true);
    }
    ReactionUntil = Now + 6.;
    CounterAt = 0.;
    NextPunchAt = Now + (bCounter ? .85 : .45);
    USDBFightComponent::FindOrAdd(*this)->PlayEnemyMove(ESDBFightMove::Hit);
}

bool ASDBTrafficCitizen::FightPlayer(float Dt, double Now)
{
    APawn* Player = Threat.Get();
    auto* PC = Player ? Cast<ASDBPlayerController>(Player->GetController()) : nullptr;
    auto* Rival=Cast<ASDBTrafficCitizen>(Player);
    if (Rival && (Rival->IsDown() || Rival->Threat.Get()!=this || Rival->State!=ESDBCitizenState::Fighting || Now>=ReactionUntil)) return false;
    if (!Rival && (!PC || !PC->Fight || !PC->CanUseOnFootActions() || PC->IsArrested() ||
        Player->GetAttachParentActor() || Now >= ReactionUntil)) return false;

    const FVector Origin = GetActorLocation();
    const FVector Delta = Player->GetActorLocation() - Origin;
    const double Distance = Delta.Size2D();
    if (Distance > 475. || FMath::Abs(Delta.Z) > 65.) return false;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(CitizenPunch), false, this);
    Query.AddIgnoredActor(Player);
    const FVector Chest = Origin + FVector(0., 0., 32.);
    if (GetWorld()->LineTraceTestByChannel(Chest, Chest + Delta, ECC_Visibility, Query)) return false;

    const FVector Direction = Delta.GetSafeNormal2D();
    const FRotator Facing(0., FMath::FixedTurn(GetActorRotation().Yaw, Direction.Rotation().Yaw, 450.*Dt), 0.);
    const bool bFacing = Facing.Vector().Dot(Direction) >= .8;
    SetActorRotation(Facing);
    WalkVelocity = FVector::ZeroVector;
    if (CounterAt == 0. && bFacing && Distance > 100. && Now >= PauseUntil)
    {
        const FVector Next = Origin + Direction * FMath::Min(Distance - 100., 165.*Dt);
        FHitResult Floor;
        if (GetWorld()->LineTraceSingleByObjectType(Floor, Next, Next - FVector(0,0,120),
                FCollisionObjectQueryParams(ECC_WorldStatic), Query) && Floor.ImpactNormal.Z > .75 &&
            FMath::Abs(Floor.ImpactPoint.Z + CitizenHeight + CitizenSole - Origin.Z) < 22.)
            MoveOnFoot(Floor.ImpactPoint + FVector(0,0,CitizenHeight + CitizenSole), Facing);
        WalkVelocity = (GetActorLocation() - Origin) / Dt;
    }
    UpdateStride();
    if (CounterAt == 0. && Now >= NextPunchAt && bFacing && Distance <= 112. && ReactionUntil - Now > 1.15)
    {
        if (!Rival && !PC->Fight->TryBeginStrike(*this, Now + .55)) return true;
        CounterAt = Now + .55;
        bRightPunch = !bRightPunch;
        USDBFightComponent::FindOrAdd(*this)->PlayEnemyMove(bRightPunch ? ESDBFightMove::Hook : ESDBFightMove::LeftHook);
    }
    if (CounterAt > 0. && Now >= CounterAt)
    {
        const double Contact = CounterAt;
        CounterAt = 0.;
        NextPunchAt = Now + .95;
        PauseUntil = Now + .58;
        if (bFacing)
        {
            if (Rival)
            {
                if (Distance<=141.)
                {
                    UGameplayStatics::ApplyDamage(Rival,6.f,nullptr,this,nullptr);
                    if (!Rival->IsDown()) USDBFightComponent::FindOrAdd(*Rival)->PlayEnemyMove(ESDBFightMove::Hit);
                }
                return true;
            }
            const float Damage = PC->Fight->ReceiveStrike(*this, 12.f, Contact, 145.f);
            if (Damage > 0.f) UGameplayStatics::ApplyDamage(Player, Damage, nullptr, this, nullptr);
        }
    }
    return true;
}

void ASDBTrafficCitizen::HearGunshot(const FVector& Origin)
{
    if (IsDown() || IsInImpact() || IsDriving() || !RunAnimation || IsProne(GetWorld()->GetTimeSeconds())) return;
    const double Distance = FVector::Dist(GetActorLocation(),Origin);
    if (Distance > 6500.) return;

    const double Now = GetWorld()->GetTimeSeconds();
    CancelRoutine();
    EndCall();
    ReactionUntil=CounterAt=0.;
    const float Near = 1.f - float(Distance/6500.);
    Danger = Origin;
    if (!IsEscaping())
    {
        State = ESDBCitizenState::Startled;
        PauseUntil = FMath::Max(PauseUntil,Now + FMath::FRandRange(.09f,.34f) + Distance/24000.);
        Side = FMath::RandBool() ? 1.f : -1.f;
        RunSpeed = FMath::FRandRange(410.f,505.f) + 38.f*Near;
        NextSteer = 0;
        CurrentSpeed = 0;
        EscapeDirection = FVector::ZeroVector;
        SeekShelter(Origin,Now);
        if (ActorHasTag(TEXT("Displaced"))) SetActorTickEnabled(true);
    }
    // Repeated noise extends the flight without restarting the flinch or the running cycle.
    EscapeUntil = FMath::Max(EscapeUntil, Now + 4. + 3.*Near + FMath::FRandRange(0.f,1.6f));
}

FVector ASDBTrafficCitizen::ChooseEscapePath(const FVector& Preferred) const
{
    const FVector Start = GetActorLocation();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(CivilianEscape),false,this);
    const auto Shape = FCollisionShape::MakeCapsule(CitizenRadius+3.f,CitizenHeight-21.f);
    const FVector Away = (Start-Danger).GetSafeNormal2D();
    FVector Best = Preferred;
    double Score = -DBL_MAX;
    for (const float Offset : {0.f,35.f,-35.f,73.f,-73.f,110.f,-110.f})
    {
        const FVector Dir = Preferred.RotateAngleAxis(Offset*Side,FVector::UpVector);
        FHitResult Hit;
        const bool Blocked = GetWorld()->SweepSingleByChannel(Hit,Start,Start+Dir*245.,
            FQuat::Identity,ECC_Pawn,Shape,Query);
        const double Value = (Blocked ? Hit.Time : 1.f)*3. + FVector::DotProduct(Preferred,Dir)
            + .45*FVector::DotProduct(Away,Dir) + .35*FVector::DotProduct(EscapeDirection,Dir);
        if (Value > Score) { Best = Dir; Score = Value; }
        if (!Blocked && Offset==0.f) break;
    }
    return Best;
}

void ASDBTrafficCitizen::Escape(float Dt, const FVector& Street, const FVector& ExitDirection)
{
    if (!IsEscaping() || Dt<=0.f) return;
    const double Now = GetWorld()->GetTimeSeconds();
    const FVector Previous = GetActorLocation();
    WalkVelocity = FVector::ZeroVector;
    if (bHasCover && FVector::DistSquared2D(Previous,CoverPoint)<FMath::Square(72.))
    {
        bHasCover = false;
        PauseUntil = DuckUntil = Now + 1.4;
        FlinchFrom = Now;
        State = ESDBCitizenState::Startled;
        NextSteer = 0.;
    }
    if (Now > CoverUntil) bHasCover = false;
    if (Now < PauseUntil)
    {
        UpdateStride();
        return;
    }
    if (State != ESDBCitizenState::Fleeing)
    {
        State = ESDBCitizenState::Fleeing;
        Body->PlayAnimation(RunAnimation,true);
        Body->SetPosition(FMath::FRand()*RunAnimation->GetPlayLength(),false);
    }
    if (Now >= NextSteer)
    {
        const FVector Away = (Previous-Danger).GetSafeNormal2D();
        const double Along = FVector::DotProduct(Away,Street);
        const double Sign = FMath::Abs(Along) < .08 ? Side : FMath::Sign(Along);
        // Clear the crossing before following the pavement. Avoid cutting diagonally into traffic.
        const FVector Preferred = bHasCover ? (CoverPoint-Previous).GetSafeNormal2D() :
            ExitDirection.IsNearlyZero() ? Street*Sign : ExitDirection;
        EscapeDirection = ChooseEscapePath(Preferred);
        NextSteer = Now + FMath::FRandRange(.12f,.21f);
    }

    const double Yaw = FMath::FixedTurn(GetActorRotation().Yaw,EscapeDirection.Rotation().Yaw,620.*Dt);
    const FRotator Rotation(0,Yaw,0);
    const float TargetSpeed = Now < EscapeUntil-.55 ? (Now<LimpUntil ? RunSpeed*.58f : RunSpeed) : 140.f;
    CurrentSpeed = FMath::FInterpConstantTo(CurrentSpeed,TargetSpeed,Dt,1060.f);
    const double Alignment = FMath::Max(0.,FVector::DotProduct(Rotation.Vector(),EscapeDirection));
    FVector Next = Previous+Rotation.Vector()*(CurrentSpeed*Dt*Alignment);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(CivilianFloor),false,this);
    FHitResult Floor;
    if (GetWorld()->LineTraceSingleByObjectType(Floor,FVector(Next.X,Next.Y,48.),FVector(Next.X,Next.Y,-10.),
            FCollisionObjectQueryParams(ECC_WorldStatic),Query) && Floor.ImpactNormal.Z>.8 &&
            FMath::Abs(Floor.ImpactPoint.Z+CitizenHeight+CitizenSole-Previous.Z)<22.)
    {
        Next.Z = Floor.ImpactPoint.Z+CitizenHeight+CitizenSole;
        MoveOnFoot(Next,Rotation);
    }
    else
    {
        SetActorRotation(Rotation);
        EscapeDirection = EscapeDirection.RotateAngleAxis(75.f*Side,FVector::UpVector);
    }
    WalkVelocity = (GetActorLocation()-Previous)/Dt;
    UpdateStride(true);
    if (Now >= EscapeUntil)
    {
        EscapeUntil = 0;
        const bool Displaced = ActorHasTag(TEXT("Displaced"));
        State = Displaced ? ESDBCitizenState::Leaving : ESDBCitizenState::Walking;
        if (Displaced) Retreat = EscapeDirection;
        StartWalking();
    }
}

void ASDBTrafficCitizen::StartWalking()
{
    // Both demo meshes face local +Y. The actor's forward direction is +X.
    Body->SetRelativeTransform(FTransform(FRotator(0,-90,0), FVector(0,0,-CitizenHeight)));
    WalkVelocity = FVector::ZeroVector;
    BlockedFor = DetourUntil = NextDetour = 0.;
    Body->PlayAnimation(IdleAnimation, true);
}

void ASDBTrafficCitizen::UpdateStride(bool bRunning)
{
    const float Speed = WalkVelocity.Size2D();
    auto* Instance = Body->GetSingleNodeInstance();
    const bool Idle = Speed < (Instance && Instance->GetCurrentAsset() == IdleAnimation ? 23.f : 11.f);
    UAnimSequence* Clip = Idle ? IdleAnimation.Get() : bRunning ? RunAnimation.Get() : WalkAnimation.Get();
    if (!Instance || Instance->GetCurrentAsset() != Clip) Body->PlayAnimation(Clip,true);
    Body->SetPlayRate(Idle ? 1.f : FMath::Clamp(Speed / (bRunning ? ClipSpeed : 140.f), .42f, 1.55f));
}

bool ASDBTrafficCitizen::TryDetour(const FVector& From, const FVector& Toward)
{
    const double Now = GetWorld()->GetTimeSeconds();
    NextDetour = Now + .36;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(CitizenDetour),false,this);
    // Check body clearance and foot support. Stay on the same sidewalk, never
    // step over a ledge or through a blocked corner to catch up to a lane.
    for (double Turn : {68., -68., 92., -92., 125., -125.})
    {
        const FVector Step = Toward.RotateAngleAxis(Turn * BypassSide,FVector::UpVector);
        const FVector Candidate = From + Step*104.;
        FHitResult Ground;
        if (!GetWorld()->LineTraceSingleByObjectType(Ground, Candidate, Candidate - FVector(0,0,120),
                FCollisionObjectQueryParams(ECC_WorldStatic), Query) || Ground.ImpactNormal.Z < .85 ||
            FMath::Abs(Ground.ImpactPoint.Z + CitizenHeight + CitizenSole - From.Z) > 12.) continue;
        if (GetWorld()->SweepTestByChannel(From, Candidate, FQuat::Identity, ECC_Pawn,
                FCollisionShape::MakeCapsule(CitizenRadius-2,CitizenHeight-12), Query)) continue;
        Detour = Ground.ImpactPoint + FVector(0,0,CitizenHeight+CitizenSole);
        DetourUntil = Now + 1.;
        if (Turn < 0.) BypassSide *= -1.f;
        return true;
    }
    BypassSide *= -1.f;
    return false;
}

bool ASDBTrafficCitizen::Sit(ASDBDrivableVehicle& Vehicle)
{
    if (!Vehicle.DriveAnimation || !AttachToComponent(Vehicle.GetMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale))
        return false;
    State = ESDBCitizenState::Driving;
    SetPoseInterval(0.f);
    Identity->SetSeated(true);
    Capsule->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Capsule->SetCollisionResponseToAllChannels(ECR_Ignore);
    Health->ConfigureNpcHitDetection();
    Capsule->SetCapsuleSize(23.f, 43.f);
    const FTransform Center(Vehicle.DriverAnimationOrigin.GetTranslation()+FVector(0,0,87));
    SetActorRelativeTransform(Center);
    Body->SetRelativeTransform(Vehicle.DriverAnimationOrigin.GetRelativeTransform(Center));
    Body->SetAnimInstanceClass(USDBCitizenGesture::StaticClass());
    if (auto* Anim=Cast<USDBCitizenGesture>(Body->GetAnimInstance())) Anim->Drive(*Vehicle.DriveAnimation);
    else Body->PlayAnimation(Vehicle.DriveAnimation,true);
    return true;
}

bool ASDBTrafficCitizen::CanRemoveBody() const
{
    return IsDown() && Health->IsSeatedDeath() && !Health->IsSeatReactionPlaying();
}

void ASDBTrafficCitizen::RemoveBody(const FVector& Center)
{
    if (!CanRemoveBody()) return;
    DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
    Identity->SetSeated(false);
    Tags.Remove(TEXT("Driver"));
    SetActorLocation(Center, false, nullptr, ETeleportType::TeleportPhysics);
    Health->ReleaseSeatBody();
}

bool ASDBTrafficCitizen::FindStepOut(const ASDBDrivableVehicle& Vehicle, bool bRight, FVector& OutCenter) const
{
    if ((!IsDriving() && !CanRemoveBody()) || GetAttachParentActor()!=&Vehicle) return false;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(CitizenStepOut), false, this);
    const auto Shape = FCollisionShape::MakeCapsule(CitizenRadius,CitizenHeight);
    const FVector Door = bRight ? Vehicle.PassengerDoor : Vehicle.DriverDoor;
    const FVector Outside = Vehicle.GetActorTransform().TransformPosition(Door + FVector(0,0,CitizenHeight + CitizenSole));
    for (const double Along : {-92., -135., -55., -175.})
    {
        const FVector Local = Door + FVector(Along, bRight ? 58. : -62., 0);
        const FVector Point = Vehicle.GetActorTransform().TransformPosition(Local);
        FHitResult Floor;
        if (!GetWorld()->LineTraceSingleByChannel(Floor,Point+FVector(0,0,70),Point-FVector(0,0,145),
                ECC_Visibility,Query) || Floor.ImpactNormal.Z<.75 || Cast<APawn>(Floor.GetActor())) continue;
        OutCenter = Floor.ImpactPoint + FVector(0,0,CitizenHeight+CitizenSole);
        if (GetWorld()->OverlapBlockingTestByChannel(OutCenter,FQuat::Identity,ECC_Pawn,Shape,Query)) continue;
        FCollisionQueryParams Path = Query;
        Path.AddIgnoredActor(UGameplayStatics::GetPlayerPawn(this, 0));
        FVector Start = Outside;
        Start.Z = OutCenter.Z;
        if (!GetWorld()->SweepTestByChannel(Start, OutCenter, FQuat::Identity, ECC_Pawn,
            FCollisionShape::MakeCapsule(CitizenRadius - 2.f, CitizenHeight - 12.f), Path)) return true;
    }
    return false;
}

bool ASDBTrafficCitizen::CanReuseWalker() const
{
    return State == ESDBCitizenState::Walking && !IsEscaping() && !IsReacting() &&
        (!Phone || !Phone->IsVisible()) && !GetAttachParentActor() && !GetController() && NextReaction == 0. &&
        Health->GetHealth() >= Health->GetMaxHealth();
}

bool ASDBTrafficCitizen::RelocateWalker(const FVector& Center, const FRotator& Facing)
{
    CancelRoutine();
    if (!SetActorLocationAndRotation(Center, Facing, false, nullptr, ETeleportType::TeleportPhysics))
        return false;
    WalkVelocity = FVector::ZeroVector;
    return true;
}

void ASDBTrafficCitizen::SetPoseInterval(float Seconds)
{
    if (IsInImpact() && Seconds > 0.f) { SavedPoseInterval = Seconds; return; }
    // The close-up outfit needs all arm twist bones even before the first reaction frame.
    Body->SetForcedLOD(Seconds > 0.f ? 3 : 1);
    if (Body->GetComponentTickInterval() != Seconds)
        Body->SetComponentTickIntervalAndCooldown(Seconds);
}

void ASDBTrafficCitizen::SetExtractionPose(UAnimSequence& Clip, float Time, const FTransform& Origin)
{
    // Evaluate at the player clip's clock, even if the traffic LOD was skipping animation frames.
    const bool bNewClip = !Body->GetSingleNodeInstance() || Body->GetSingleNodeInstance()->GetAnimationAsset() != &Clip;
    if (bNewClip)
    {
        SetPoseInterval(0.f);
        Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
        Body->PlayAnimation(&Clip, false);
        Body->SetPlayRate(0.f);
    }
    const FTransform Center(Origin.TransformPosition(SDBVehiclePose::GetBonePosition(Clip, TEXT("pelvis"), Time)));
    SetActorRelativeTransform(Center);
    Body->SetRelativeTransform(Origin.GetRelativeTransform(Center));
    Body->SetPosition(Time, false);
    if (bNewClip)
    {
        // Publish the new pose before rendering in a different clip's coordinate frame.
        Body->TickAnimation(0.f, false);
        Body->RefreshBoneTransforms();
    }
}

void ASDBTrafficCitizen::StepOut(const FVector& Center, bool bRight, bool bFlee)
{
    SetPoseInterval(0.f);
    Identity->SetSeated(false);
    Retreat = GetActorRightVector().GetSafeNormal2D() * (bRight ? 1. : -1.);
    DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
    SetActorLocationAndRotation(Center, Retreat.Rotation(), false, nullptr, ETeleportType::TeleportPhysics);
    Capsule->SetCapsuleSize(CitizenRadius, CitizenHeight);
    Capsule->SetCollisionProfileName(TEXT("Pawn"));
    Capsule->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Health->ConfigureNpcHitDetection();
    Capsule->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Block);
    Capsule->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
    Capsule->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
    Tags.Remove(TEXT("Driver"));
    Tags.Add(TEXT("Displaced"));
    State = ESDBCitizenState::Leaving;
    StartWalking();
    // Recoil away from the open door before fleeing along the pavement.
    PauseUntil = GetWorld()->GetTimeSeconds() + .32;
    if (bFlee) HearGunshot(Center - Retreat * 160.);
    SetActorTickEnabled(true);
    SetLifeSpan(35.f);
}

void ASDBTrafficCitizen::MoveOnFoot(const FVector& Target, const FRotator& Facing)
{
    const FVector Start = GetActorLocation();
    FHitResult Hit;
    SetActorLocationAndRotation(Target,Facing,true,&Hit);
    // A descending diagonal sweep can hit the landing still under the trailing
    // half of the capsule. Retry only low, static contacts, never pawns or cars.
    constexpr double StepHeight = 22.;
    if (!Hit.IsValidBlockingHit() || !Hit.GetComponent() ||
        Hit.GetComponent()->GetCollisionObjectType()!=ECC_WorldStatic ||
        Hit.ImpactPoint.Z > Start.Z-CitizenHeight+StepHeight ||
        FVector::DistSquared2D(GetActorLocation(),Target)<.01) return;

    const FVector Contact = GetActorLocation();
    const double RaisedZ = Start.Z+StepHeight;
    SetActorLocation(FVector(Contact.X,Contact.Y,RaisedZ),true);
    const double ClearZ = GetActorLocation().Z;
    if (ClearZ >= RaisedZ-.1)
        SetActorLocation(FVector(Target.X,Target.Y,ClearZ),true);
    const FVector Over = GetActorLocation();
    const double FloorZ = FVector::DistSquared2D(Over,Target)<.01 ? Target.Z : Contact.Z;
    SetActorLocation(FVector(Over.X,Over.Y,FloorZ),true);
}

void ASDBTrafficCitizen::WalkTo(const FVector& Feet, const FVector& Direction, float Dt)
{
    if (IsDown() || IsDriving() || Dt<=0.f || IsReacting() || State==ESDBCitizenState::Calling) return;
    const FVector Previous = GetActorLocation();
    WalkVelocity = FVector::ZeroVector;
    if (GetWorld()->GetTimeSeconds()<IdleUntil)
    {
        if (Partner.IsValid() || bRecording)
        {
            const double Facing = ((Partner.IsValid()? Partner->GetActorLocation() : LookAtPoint)-Previous).Rotation().Yaw;
            SetActorRotation(FRotator(0,FMath::FixedTurn(GetActorRotation().Yaw,Facing,215.*Dt),0));
        }
        UpdateStride();
        return;
    }
    if (GetWorld()->GetTimeSeconds()<PauseUntil)
    {
        UpdateStride();
        return;
    }
    if (State==ESDBCitizenState::Startled) State=ESDBCitizenState::Walking;
    const double Now = GetWorld()->GetTimeSeconds();
    FVector Target = Feet+FVector(0,0,CitizenHeight+CitizenSole);
    if (Now < AvoidUntil) Target += Separation;
    if (BlockedFor > .16 && Now >= NextDetour)
        TryDetour(Previous,(Target-Previous).GetSafeNormal2D(UE_SMALL_NUMBER, Direction));
    if (Now < DetourUntil && FVector::DistSquared2D(Previous,Detour) > 36.) Target = Detour;
    else DetourUntil = 0.;
    // Sweep from the actual capsule even if a crossing phase progressed while blocked.
    FVector Delta = (Target-Previous).GetClampedToMaxSize(205.*Dt);
    Delta.Z = FMath::Clamp(Target.Z-Previous.Z,-20.,20.);
    const FVector Heading = Delta.SizeSquared2D()>0.05 ? Delta.GetSafeNormal2D() : Direction;
    const double Yaw = FMath::FixedTurn(GetActorRotation().Yaw,Heading.Rotation().Yaw,490.*Dt);
    MoveOnFoot(Previous+Delta,FRotator(0,Yaw,0));
    WalkVelocity = (GetActorLocation()-Previous)/Dt;
    BlockedFor = Delta.Size2D() > 40.*Dt && WalkVelocity.Size2D() < 16. ? BlockedFor+Dt : 0.;
    UpdateStride();
}

void ASDBTrafficCitizen::HealthChanged(float Remaining)
{
    if (Remaining<=0)
    {
        CancelRoutine();
        if (Phone) Phone->SetVisibility(false);
        SetPoseInterval(0.f);
        State = ESDBCitizenState::Down;
        SetActorTickEnabled(false);
        if (Health->IsSeatedDeath()) return;
        if (AActor* Parent = GetAttachParentActor())
        {
            if (auto* Vehicle = Cast<ASDBDrivableVehicle>(Parent)) Vehicle->Park();
            DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
        }
        return;
    }
    if (Remaining<70.f) LimpUntil=GetWorld()->GetTimeSeconds()+15.;
    if (State==ESDBCitizenState::Walking) State=ESDBCitizenState::Startled;
    PauseUntil = FMath::Max(RiseAt,GetWorld()->GetTimeSeconds()+.45);
}

void ASDBTrafficCitizen::BeginVehicleImpact()
{
    CancelRoutine();
    if (Phone) Phone->SetVisibility(false);
    State = ESDBCitizenState::VehicleImpact;
    ReactionUntil = CounterAt = EscapeUntil = RiseAt = DuckUntil = 0.;
    Threat.Reset();
    bHasCover = false;
    WalkVelocity = FVector::ZeroVector;
    SavedPoseInterval = Body->GetComponentTickInterval();
    SetPoseInterval(0.f);
    SetActorTickEnabled(false);
}

void ASDBTrafficCitizen::EndVehicleImpact()
{
    if (!IsInImpact()) return;
    const bool Displaced = ActorHasTag(TEXT("Displaced"));
    State = Displaced ? ESDBCitizenState::Leaving : ESDBCitizenState::Walking;
    StartWalking();
    SetPoseInterval(SavedPoseInterval);
    SetActorTickEnabled(Displaced);
    PauseUntil = GetWorld()->GetTimeSeconds() + .3;
}

void ASDBTrafficCitizen::Tick(float Dt)
{
    Super::Tick(Dt);
    if (IsDown() || State==ESDBCitizenState::Calling) return;
    if (IsReacting())
    {
        const double Now=GetWorld()->GetTimeSeconds();
        if (State == ESDBCitizenState::Fighting)
        {
            if (Dt <= 0.f || FightPlayer(Dt, Now)) return;
            ReactionUntil = 0.;
            WalkVelocity = FVector::ZeroVector;
        }
        else if (Threat.IsValid())
        {
            const FVector Diff=Threat->GetActorLocation()-GetActorLocation();
            const FVector Facing=Diff.GetSafeNormal2D();
            const double Yaw = FMath::FixedTurn(GetActorRotation().Yaw,Facing.Rotation().Yaw,500.*Dt);
            SetActorRotation(FRotator(0,Yaw,0));
            if (CounterAt>0. && Now>=CounterAt)
            {
                CounterAt=0.;
                if (Diff.Size()<165. && !Threat->GetAttachParentActor())
                    UGameplayStatics::ApplyDamage(Threat.Get(),5.f,GetController(),this,nullptr);
            }
        }
        if (Now<ReactionUntil) return;
        const bool Flee=State==ESDBCitizenState::Defending;
        ReactionUntil=0.;
        CounterAt=0.;
        State=ActorHasTag(TEXT("Displaced")) ? ESDBCitizenState::Leaving : ESDBCitizenState::Walking;
        StartWalking();
        if (Flee && Threat.IsValid()) HearGunshot(Threat->GetActorLocation());
    }
    if (!ActorHasTag(TEXT("Displaced"))) { SetActorTickEnabled(false); return; }
    if (IsEscaping())
    {
        Escape(FMath::Min(Dt,.08f),Retreat,FVector::ZeroVector);
        return;
    }
    if (State!=ESDBCitizenState::Leaving) return;
    const FVector Target=GetActorLocation()+Retreat*150.*Dt;
    FHitResult Floor;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(CitizenRetreat),false,this);
    if (GetWorld()->LineTraceSingleByChannel(Floor,Target,Target-FVector(0,0,120),ECC_WorldStatic,Query)
        && Floor.ImpactNormal.Z>.75 && GetLifeSpan()>30.f)
        WalkTo(Floor.ImpactPoint,Retreat,Dt);
    else
    {
        WalkVelocity=FVector::ZeroVector;
        UpdateStride();
        SetActorTickEnabled(false);
    }
}
