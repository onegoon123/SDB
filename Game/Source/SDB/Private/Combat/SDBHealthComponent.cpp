#include "Combat/SDBHealthComponent.h"
#include "World/SDBStreetEvents.h"
#include "Combat/SDBRagdollPhysics.h"
#include "AI/SDBWantedComponent.h"

#include "Animation/AnimInstance.h"
#include "CollisionQueryParams.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "ConvexVolume.h"
#include "DefaultMovementSet/NavMoverComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "MoverComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "Player/SDBPlayerController.h"
#include "SceneView.h"
#include "TimerManager.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleFatalHit.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Vehicles/SDBVehicleSeatMode.h"
#include "Weapons/SDBWeaponActor.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"

namespace
{
constexpr float RegenerationDelay = 10.0f;
constexpr double FullRegenerationSeconds = 30.0;
constexpr float HitReactionSeconds = .33f;
constexpr double DeathPushSpeed = 90.0;
constexpr double PointImpactSpeed = 155.0;
constexpr double PoseVelocityWeight = .55;
constexpr double MaxLimbSpeed = 190.0;
constexpr double MaxLimbAngularSpeed = 4.0;
constexpr float MinDeathLinearDamping = .45f;
constexpr float MinDeathAngularDamping = 1.8f;
constexpr float MaxDeathOverlapSpeed = 260.0f;
constexpr float DeathDriveSpring = 100.0f;
constexpr float DeathDriveDamping = 8.0f;
const FName DeathThighBones[] = {TEXT("thigh_l"), TEXT("thigh_r")};
const FName DeathTorsoBone(TEXT("spine_03"));
constexpr double RiderReleaseTimeout = .5;
constexpr double CorpseCleanupDistance = 3500.0;

void SetReactionOverlay(USkeletalMeshComponent& Mesh, TSubclassOf<UAnimInstance> Class)
{
    // The default setter also restarts locomotion and clears the linked GASP
    // instances. Only spawn the changed post process, keeping the live stride.
    Mesh.SetOverridePostProcessAnimBP(Class, false);
    Mesh.InitializeAnimScriptInstance(false);
}

void SeedDeathRagdollMotion(USkeletalMeshComponent& Mesh, const FVector& InheritedVelocity, double DeltaSeconds)
{
    const auto& Current = Mesh.GetComponentSpaceTransforms();
    const auto& Previous = Mesh.GetPreviousComponentTransformsArray();
    const bool bHasRecentPose = Current.Num() == Previous.Num() &&
        Mesh.GetBoneTransformRevisionNumber() - Mesh.GetPreviousBoneTransformRevisionNumber() == 1 &&
        static_cast<uint32>(GFrameCounter) - Mesh.GetCurrentBoneTransformFrame() <= 1;
    const double PoseRate = PoseVelocityWeight / FMath::Clamp(DeltaSeconds, 1.0 / 120.0, .05);
    const FTransform MeshTransform = Mesh.GetComponentTransform();

    // The previous evaluated pose captures limb swing without ticking living pawns for ragdoll.
    for (const USkeletalBodySetup* Setup : Mesh.GetPhysicsAsset()->SkeletalBodySetups)
    {
        if (!Setup) continue;
        FBodyInstance* Body = Mesh.GetBodyInstance(Setup->BoneName, false);
        if (!Body || !Body->IsInstanceSimulatingPhysics()) continue;

        FVector Linear = InheritedVelocity;
        FVector Angular = FVector::ZeroVector;
        const int32 Index = Mesh.GetBoneIndex(Setup->BoneName);
        if (bHasRecentPose && Current.IsValidIndex(Index))
        {
            const FTransform& Now = Current[Index];
            const FTransform& Before = Previous[Index];
            Linear += (MeshTransform.TransformVector(Now.GetTranslation() - Before.GetTranslation()) * PoseRate)
                .GetClampedToMaxSize(MaxLimbSpeed);
            FQuat Turn = (Now.GetRotation() * Before.GetRotation().Inverse()).GetNormalized();
            Turn.EnforceShortestArcWith(FQuat::Identity);
            Angular = (MeshTransform.TransformVectorNoScale(Turn.ToRotationVector()) * PoseRate)
                .GetClampedToMaxSize(MaxLimbAngularSpeed);
        }

        Body->LinearDamping = FMath::Max(Body->LinearDamping, MinDeathLinearDamping);
        Body->AngularDamping = FMath::Max(Body->AngularDamping, MinDeathAngularDamping);
        Body->UpdateDampingProperties();
        Body->SetMaxDepenetrationVelocity(MaxDeathOverlapSpeed);
        Body->SetLinearVelocity(Linear, false);
        Body->SetAngularVelocityInRadians(Angular, false);
    }
}

FBodyInstance* FindDeathImpactBody(USkeletalMeshComponent& Mesh, FName Bone)
{
    while (!Bone.IsNone())
    {
        FBodyInstance* Body = Mesh.GetBodyInstance(Bone, false);
        if (Body && Body->IsInstanceSimulatingPhysics()) return Body;
        Bone = Mesh.GetParentBone(Bone);
    }
    return nullptr;
}

const FBodyInstance* ApplyDeathPointImpulse(USkeletalMeshComponent& Mesh, FName Bone,
                                          const TOptional<FVector>& HitPoint, FVector Direction)
{
    if (Bone.IsNone() && HitPoint.IsSet())
    {
        FClosestPointOnPhysicsAsset Closest;
        if (Mesh.GetClosestPointOnPhysicsAsset(HitPoint.GetValue(), Closest, true)) Bone = Closest.BoneName;
    }

    FBodyInstance* Body = FindDeathImpactBody(Mesh, Bone);
    if (!Body) Body = FindDeathImpactBody(Mesh, DeathTorsoBone);
    if (!Body) return nullptr;

    Direction.Z = FMath::Clamp(Direction.Z, -.35, .15);
    const FVector Center = Body->GetCOMPosition();
    const FVector Offset = (HitPoint.Get(Center) - Center).GetClampedToMaxSize(16.0);
    Body->AddImpulseAtPosition(Direction * (Body->GetBodyMass() * PointImpactSpeed), Center + Offset);
    return Body;
}
}

USDBHealthComponent* USDBHealthComponent::FindOrAdd(AActor& Owner)
{
    if (USDBHealthComponent* Existing = Owner.FindComponentByClass<USDBHealthComponent>()) return Existing;
    USDBHealthComponent* Component = NewObject<USDBHealthComponent>(&Owner);
    Owner.AddInstanceComponent(Component);
    Component->RegisterComponent();
    return Component;
}

void USDBHealthComponent::BeginPlay()
{
    Super::BeginPlay();
    Health = MaxHealth;
    GetOwner()->SetCanBeDamaged(true);
    GetOwner()->OnTakeAnyDamage.AddDynamic(this, &ThisClass::HandleDamage);
    GetOwner()->OnTakePointDamage.AddDynamic(this, &ThisClass::HandlePointDamage);
}

void USDBHealthComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    GetWorld()->GetTimerManager().ClearTimer(RegenerationTimer);
    GetWorld()->GetTimerManager().ClearTimer(HitReactionTimer);
    GetWorld()->GetTimerManager().ClearTimer(DeathTimer);
    GetWorld()->GetTimerManager().ClearTimer(SettleTimer);
    GetWorld()->GetTimerManager().ClearTimer(DeathDriveTimer);
    GetWorld()->GetTimerManager().ClearTimer(CorpseCleanupTimer);
    if (Reason == EEndPlayReason::Destroyed || Reason == EEndPlayReason::RemovedFromWorld)
        if (ASDBWeaponActor* Weapon = DroppedWeapon.Get()) Weapon->Destroy();
    GetOwner()->OnTakeAnyDamage.RemoveDynamic(this, &ThisClass::HandleDamage);
    GetOwner()->OnTakePointDamage.RemoveDynamic(this, &ThisClass::HandlePointDamage);
    Super::EndPlay(Reason);
}

void USDBHealthComponent::ApplyPlayerVitals()
{
    if (MaxHealth == 200.f) return;
    // Possession can be repeated without spawning a fresh pawn.
    Health = 200.f * FMath::Clamp(Health / MaxHealth, 0.f, 1.f);
    MaxHealth = 200.f;
}

bool USDBHealthComponent::RefillArmor()
{
    if (!IsAlive() || Armor >= MaxArmor) return false;
    Armor = MaxArmor;
    return true;
}

bool USDBHealthComponent::RestoreHealth()
{
    if (!IsAlive() || Health >= MaxHealth) return false;
    GetWorld()->GetTimerManager().ClearTimer(RegenerationTimer);
    Health = MaxHealth;
    OnHealthChanged.Broadcast(Health);
    return true;
}

void USDBHealthComponent::HandleDamage(AActor*, float Amount, const UDamageType*, AController* Instigator, AActor* Causer)
{
    if (!IsAlive() || !FMath::IsFinite(Amount) || Amount <= 0.0f) return;
    const float Absorbed = FMath::Min(Armor, Amount * .75f);
    Armor -= Absorbed;
    Health = FMath::Max(0.f, Health - (Amount - Absorbed));
    FTimerManager& Timers = GetWorld()->GetTimerManager();
    Timers.ClearTimer(RegenerationTimer);
    if (CanRegenerate())
    {
        HealthAfterDamage = Health;
        RegenerationStartTime = GetWorld()->GetTimeSeconds() + RegenerationDelay;
        Timers.SetTimer(RegenerationTimer, this, &ThisClass::UpdateRegeneration, RegenerationDelay);
    }
    USDBWantedComponent::ReportVictim(*GetOwner(), Instigator, Causer, !IsAlive());
    if (!IsAlive() && Instigator && Instigator->IsPlayerController()) GetOwner()->Tags.AddUnique(TEXT("SDB.PlayerKill"));
    if (auto* Person=Cast<APawn>(GetOwner()); Person && !Person->GetAttachParentActor())
        if (auto* Events=USDBStreetEvents::Find(*Person)) Events->Injured(*Person,Causer && Causer->IsA<ASDBWeaponActor>());
    if (!IsAlive())
    {
        GetOwner()->SetCanBeDamaged(false);
        if (APawn* Pawn = Cast<APawn>(GetOwner()))
        {
            // Cache velocity before the health listeners stop AI or release a vehicle seat.
            const UMoverComponent* Mover = Pawn->FindComponentByClass<UMoverComponent>();
            DeathVelocity = Mover ? Mover->GetVelocity() : Pawn->GetVelocity();
            auto* Car = Cast<ASDBDrivableVehicle>(Pawn->GetAttachParentActor());
            if (Car && DeathPointHit.IsSet() && Cast<ASDBWeaponActor>(Causer))
            {
                const APawn* Shooter = Instigator ? Instigator->GetPawn() : nullptr;
                if (!Shooter) Shooter = Causer->GetInstigator();
                if (!Shooter) Shooter = Cast<APawn>(Causer->GetOwner());
                if (Shooter && Shooter != Pawn && Shooter->GetAttachParentActor() != Car &&
                    USDBVehicleFatalHit::Start(*Pawn, *Car, DeathPointHit->Direction))
                {
                    bSeatedDeath = true;
                    SeatReactionEnd = GetWorld()->GetTimeSeconds() + USDBVehicleFatalHit::SettleSeconds;
                    DeathVelocity = Car->GetVelocity();
                }
            }
            if (USDBWeaponComponent* Weapon = WeaponSource.Get(); Weapon && Weapon->IsBoundToPawn(Pawn))
                DroppedWeapon = Weapon->DropOnDeath(DeathVelocity);
            if (!Pawn->IsPlayerControlled())
                GetWorld()->GetTimerManager().SetTimer(CorpseCleanupTimer, this, &ThisClass::CleanupDistantCorpse, .5f, true, 1.0f);
        }
        if (!DeathPointHit.IsSet() && Causer)
            DeathFallbackDirection = (GetOwner()->GetActorLocation() - Causer->GetActorLocation()).GetSafeNormal2D();
        DeathPresentationDeadline = GetWorld()->GetTimeSeconds() + RiderReleaseTimeout;
    }
    OnHealthChanged.Broadcast(Health);
    if (!IsAlive() && !bSeatedDeath && GetOwner()->IsA<APawn>()) StartDeathRagdoll();
}

bool USDBHealthComponent::IsSeatReactionPlaying() const
{
    return bSeatedDeath && GetWorld()->GetTimeSeconds() < SeatReactionEnd;
}

void USDBHealthComponent::ReleaseSeatBody()
{
    if (!bSeatedDeath || GetOwner()->GetAttachParentActor()) return;
    // The impact has already played in the car. Release under gravity only.
    DeathPointHit.Reset();
    DeathVelocity = FVector::ZeroVector;
    StartDeathRagdoll();
    bSeatedDeath = false;
}

bool USDBHealthComponent::CanRegenerate() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    const auto* Player = Pawn ? Cast<ASDBPlayerController>(Pawn->GetController()) : nullptr;
    return Player && !Player->IsDefeated() && IsAlive() && Health < MaxHealth;
}

void USDBHealthComponent::UpdateRegeneration()
{
    if (!CanRegenerate()) return;

    // Measure from the last hit so frame rate and timer delays cannot change the healing rate.
    const double Elapsed = FMath::Max(0.0, GetWorld()->GetTimeSeconds() - RegenerationStartTime);
    const float Recovered = static_cast<float>(MaxHealth * Elapsed / FullRegenerationSeconds);
    const float NewHealth = FMath::Min(MaxHealth, HealthAfterDamage + Recovered);
    if (NewHealth < MaxHealth)
        RegenerationTimer = GetWorld()->GetTimerManager().SetTimerForNextTick(this, &ThisClass::UpdateRegeneration);
    if (NewHealth <= Health) return;
    Health = NewHealth;
    OnHealthChanged.Broadcast(Health);
}

void USDBHealthComponent::SetWeaponSource(USDBWeaponComponent* Weapon)
{
    WeaponSource = Weapon;
}

void USDBHealthComponent::CleanupDistantCorpse()
{
    AActor* Corpse = GetOwner();
    const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
    const APawn* PlayerPawn = Controller ? Controller->GetPawn() : nullptr;
    if (!PlayerPawn || PlayerPawn == Corpse) return;

    const USkeletalMeshComponent* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*Corpse);
    const FBox BodyBounds = Mesh ? Mesh->Bounds.GetBox() : FBox::BuildAABB(Corpse->GetActorLocation(), FVector(90.0));
    const FVector PlayerLocation = PlayerPawn->GetActorLocation();
    const double DistanceSquared = FMath::Square(CorpseCleanupDistance);
    if (BodyBounds.ComputeSquaredDistanceToPoint(PlayerLocation) < DistanceSquared) return;

    FBox WeaponBounds(ForceInit);
    if (const ASDBWeaponActor* Weapon = DroppedWeapon.Get())
    {
        FVector Origin, Extent;
        Weapon->GetActorBounds(false, Origin, Extent);
        WeaponBounds = FBox::BuildAABB(Origin, Extent);
        if (WeaponBounds.ComputeSquaredDistanceToPoint(PlayerLocation) < DistanceSquared) return;
    }

    const ULocalPlayer* Player = Controller->GetLocalPlayer();
    const UGameViewportClient* Viewport = Player ? Player->ViewportClient.Get() : nullptr;
    FSceneViewProjectionData Projection;
    if (!Viewport || !Viewport->Viewport || !Player->GetProjectionData(Viewport->Viewport, Projection)) return;

    FConvexVolume Frustum;
    GetViewFrustumBounds(Frustum, Projection.ComputeViewProjectionMatrix(), true);
    if (Frustum.IntersectBox(BodyBounds.GetCenter(), BodyBounds.GetExtent()) ||
        (WeaponBounds.IsValid && Frustum.IntersectBox(WeaponBounds.GetCenter(), WeaponBounds.GetExtent()))) return;
    Corpse->Destroy();
}

void USDBHealthComponent::StartDeathRagdoll()
{
    APawn* Pawn = CastChecked<APawn>(GetOwner());
    USkeletalMeshComponent* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*Pawn);
    if (!Mesh || Mesh->IsSimulatingPhysics(SDBRagdollPhysics::Pelvis)) return;
    auto* Player = Cast<ASDBPlayerController>(Pawn->GetController());
    if (Pawn->GetAttachParentActor() || USDBVehicleImpactRecoveryComponent::IsRecovering(Pawn) ||
        (Player && Player->VehicleDriver->BlocksOnFootActions()))
    {
        // Wait for the seat or recovery code to release the mesh.
        if (GetWorld()->GetTimeSeconds() < DeathPresentationDeadline)
            DeathTimer = GetWorld()->GetTimerManager().SetTimerForNextTick(this, &ThisClass::StartDeathRagdoll);
        return;
    }

    GetWorld()->GetTimerManager().ClearTimer(HitReactionTimer);
    EndHitReaction();
    LastBulletHitTime = -100.0;
    if (!SDBRagdollPhysics::HasBody(*Mesh))
    {
        Pawn->SetActorEnableCollision(false);
        return;
    }

    const TInlineComponentArray<UPrimitiveComponent*> Primitives(Pawn);
    for (UPrimitiveComponent* Primitive : Primitives)
        if (Primitive != Mesh) Primitive->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    UMoverComponent* Mover = Pawn->FindComponentByClass<UMoverComponent>();
    Pawn->ConsumeMovementInputVector();
    if (UNavMoverComponent* NavMover = Pawn->FindComponentByClass<UNavMoverComponent>())
        NavMover->StopMovementImmediately();
    if (Mover) Mover->SetPrimaryVisualComponent(nullptr);
    Mesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
    Pawn->SetActorEnableCollision(true);
    Mesh->SetCollisionProfileName(TEXT("Ragdoll"));
    Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Mesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
    Mesh->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Ignore);
    Mesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
    Mesh->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
    Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
    Mesh->SetDisablePostProcessBlueprint(true);
    Mesh->PhysicsTransformUpdateMode = EPhysicsTransformUpdateMode::SimulationUpatesComponentTransform;
    if (!SDBRagdollPhysics::SimulateFromCurrentPose(*Mesh)) return;
    if (DeathPointHit.IsSet())
    {
        const FDeathPointHit& Hit = DeathPointHit.GetValue();
        SeedDeathRagdollMotion(*Mesh, DeathVelocity, GetWorld()->GetDeltaSeconds());
        const FBodyInstance* ImpactBody = ApplyDeathPointImpulse(*Mesh, Hit.Bone, Hit.ImpactPoint, Hit.Direction);
        StartDeathDrives(*Mesh, ImpactBody);
    }
    else if (!bSeatedDeath)
    {
        const FVector Direction = DeathFallbackDirection.GetSafeNormal2D(UE_SMALL_NUMBER, -Pawn->GetActorForwardVector());
        Mesh->SetAllPhysicsLinearVelocity(DeathVelocity + Direction * DeathPushSpeed, false);
    }
    Mesh->WakeAllRigidBodies();
    SettlingMesh = Mesh;
    RestSamples = 0;
    GetWorld()->GetTimerManager().SetTimer(SettleTimer,this,&ThisClass::SettleBody,.16f,true,.85f);

    if (Mover)
    {
        auto* Mode = Cast<USDBVehicleSeatMode>(Mover->FindMovementModeByName(USDBVehicleSeatMode::ModeName));
        if (!Mode)
            Mode = Cast<USDBVehicleSeatMode>(Mover->AddMovementModeFromClass(USDBVehicleSeatMode::ModeName,
                                                                            USDBVehicleSeatMode::StaticClass()));
        if (Mode)
        {
            Mode->FollowRagdoll(*Mesh, Pawn->GetActorTransform());
            Mover->bWarnOnExternalMovement = false;
            Mover->QueueNextMode(USDBVehicleSeatMode::ModeName);
        }
    }
    if (Player) Player->StartRagdollCamera(*Mesh);
}

void USDBHealthComponent::SettleBody()
{
    USkeletalMeshComponent* Mesh = SettlingMesh.Get();
    if (!Mesh || !Mesh->IsSimulatingPhysics(SDBRagdollPhysics::Pelvis) || !Mesh->IsAnyRigidBodyAwake())
    {
        GetWorld()->GetTimerManager().ClearTimer(SettleTimer);
        return;
    }
    const FVector Center = Mesh->GetSocketLocation(SDBRagdollPhysics::Pelvis);
    FHitResult Ground;
    const FVector V = Mesh->GetPhysicsLinearVelocity(SDBRagdollPhysics::Pelvis);
    if (V.SizeSquared() > FMath::Square(110.) ||
        !GetWorld()->LineTraceSingleByObjectType(Ground,Center,Center-FVector(0,0,42),
            FCollisionObjectQueryParams(ECC_WorldStatic),FCollisionQueryParams(SCENE_QUERY_STAT(BodyAtRest),false,GetOwner()))
        || Ground.ImpactNormal.Z < .96)
    {
        RestSamples = 0;
        return;
    }
    // Dissipate each body's own motion. A single correction taken from the
    // pelvis would add energy to limbs moving in the opposite direction.
    if (!RestSamples)
    {
        for (const USkeletalBodySetup* Setup : Mesh->GetPhysicsAsset()->SkeletalBodySetups)
        {
            FBodyInstance* Body = Setup ? Mesh->GetBodyInstance(Setup->BoneName,false) : nullptr;
            if (!Body || !Body->IsInstanceSimulatingPhysics()) continue;
            Body->LinearDamping = FMath::Max(Body->LinearDamping, 9.f);
            Body->AngularDamping = FMath::Max(Body->AngularDamping, 10.f);
            Body->UpdateDampingProperties();
        }
    }
    if (++RestSamples >= 5 && V.SizeSquared() < FMath::Square(38.))
    {
        Mesh->PutAllRigidBodiesToSleep();
        GetWorld()->GetTimerManager().ClearTimer(SettleTimer);
    }
}

void USDBHealthComponent::StartDeathDrives(USkeletalMeshComponent& Mesh, const FBodyInstance* ImpactBody)
{
    const TArray<FTransform>& Pose = Mesh.GetComponentSpaceTransforms();
    DeathDrives.Reserve(Mesh.GetPhysicsAsset()->ConstraintSetup.Num());
    for (int32 Index = 0; Index < Mesh.GetPhysicsAsset()->ConstraintSetup.Num(); ++Index)
    {
        FConstraintInstance* Joint = Mesh.GetConstraintInstanceByIndex(Index);
        if (!Joint || !Joint->IsValidConstraintInstance()) continue;
        const FName Child = Joint->GetChildBoneName();
        const FName Parent = Joint->GetParentBoneName();
        const int32 ChildIndex = Mesh.GetBoneIndex(Child);
        const int32 ParentIndex = Mesh.GetBoneIndex(Parent);
        if (!Pose.IsValidIndex(ChildIndex) || !Pose.IsValidIndex(ParentIndex)) continue;

        const bool bTwist = Joint->GetAngularTwistMotion() != ACM_Locked;
        const bool bSwing1 = Joint->GetAngularSwing1Motion() != ACM_Locked;
        const bool bSwing2 = Joint->GetAngularSwing2Motion() != ACM_Locked;
        if (!bTwist && !bSwing1 && !bSwing2) continue;
        const bool bSlerp = bTwist && bSwing1 && bSwing2;

        // Capture the evaluated pose between the two constraint frames, matching UpdateRBJointMotors.
        const FQuat ChildFrame = Pose[ChildIndex].GetRotation() * Joint->GetRefFrame(EConstraintFrame::Frame1).GetRotation();
        const FQuat ParentFrame = Pose[ParentIndex].GetRotation() * Joint->GetRefFrame(EConstraintFrame::Frame2).GetRotation();
        Joint->SetAngularOrientationTarget((ParentFrame.Inverse() * ChildFrame).GetNormalized());
        Joint->SetAngularVelocityTarget(FVector::ZeroVector);
        Joint->SetAngularDriveAccelerationMode(true);

        // Let the legs buckle first and leave the joints around the impact free to yield.
        const bool bLeg = Child == DeathThighBones[0] || Child == DeathThighBones[1] ||
            Mesh.BoneIsChildOf(Child, DeathThighBones[0]) || Mesh.BoneIsChildOf(Child, DeathThighBones[1]);
        const bool bArm = Mesh.BoneIsChildOf(Child, TEXT("clavicle_l")) || Mesh.BoneIsChildOf(Child, TEXT("clavicle_r"));
        const bool bNearImpact = ImpactBody &&
            (Mesh.GetBodyInstance(Child, false) == ImpactBody || Mesh.GetBodyInstance(Parent, false) == ImpactBody);
        float Duration = bLeg ? .25f : (bArm ? .32f : .42f);
        float Strength = bLeg ? .40f : (bArm ? .65f : 1.0f);
        if (bNearImpact)
        {
            Duration *= .8f;
            Strength *= .55f;
        }
        Joint->SetAngularDriveParams(DeathDriveSpring * Strength, DeathDriveDamping * Strength, 0.0f);
        if (bSlerp)
        {
            Joint->SetAngularDriveMode(EAngularDriveMode::SLERP);
            Joint->SetOrientationDriveSLERP(true);
            Joint->SetAngularVelocityDriveSLERP(true);
        }
        else
        {
            Joint->SetAngularDriveMode(EAngularDriveMode::TwistAndSwing);
            Joint->SetOrientationDriveTwistAndSwing(bTwist, bSwing1 || bSwing2);
            Joint->SetAngularVelocityDriveTwistAndSwing(bTwist, bSwing1 || bSwing2);
        }
        DeathDrives.Add({Index, Duration, Strength, bSlerp});
    }

    if (DeathDrives.IsEmpty()) return;
    DeathDriveMesh = &Mesh;
    DeathDriveStartTime = GetWorld()->GetTimeSeconds();
    GetWorld()->GetTimerManager().SetTimer(DeathDriveTimer, this, &ThisClass::UpdateDeathDrives, .02f, true);
}

void USDBHealthComponent::UpdateDeathDrives()
{
    USkeletalMeshComponent* Mesh = DeathDriveMesh.Get();
    const float Age = GetWorld()->GetTimeSeconds() - DeathDriveStartTime;
    for (int32 Index = DeathDrives.Num() - 1; Index >= 0; --Index)
    {
        const FDeathDrive& Drive = DeathDrives[Index];
        FConstraintInstance* Joint = Mesh ? Mesh->GetConstraintInstanceByIndex(Drive.ConstraintIndex) : nullptr;
        if (Joint && Joint->IsValidConstraintInstance())
        {
            const float Strength = Drive.Strength * (1.0f - FMath::SmoothStep(0.0f, Drive.Duration, Age));
            Joint->SetAngularDriveParams(DeathDriveSpring * Strength, DeathDriveDamping * Strength, 0.0f);
            if (Age < Drive.Duration) continue;
            if (Drive.bSlerp)
            {
                Joint->SetOrientationDriveSLERP(false);
                Joint->SetAngularVelocityDriveSLERP(false);
            }
            else
            {
                Joint->SetOrientationDriveTwistAndSwing(false, false);
                Joint->SetAngularVelocityDriveTwistAndSwing(false, false);
            }
        }
        DeathDrives.RemoveAtSwap(Index, EAllowShrinking::No);
    }

    if (DeathDrives.IsEmpty())
    {
        DeathDriveMesh.Reset();
        GetWorld()->GetTimerManager().ClearTimer(DeathDriveTimer);
    }
}

void USDBHealthComponent::ConfigureNpcHitDetection()
{
    // Let the camera and muzzle traces resolve the same posed bodies, including
    // limbs outside the movement capsule and gaps between them.
    USkeletalMeshComponent* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*GetOwner());
    const UPhysicsAsset* Asset = Mesh ? Mesh->GetPhysicsAsset() : nullptr;
    bNpcHitZones = Asset && Asset->FindBodyIndex(TEXT("head")) != INDEX_NONE;
    if (bNpcHitZones)
    {
        if (Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
        {
            Mesh->SetCollisionResponseToAllChannels(ECR_Ignore);
            Mesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        }
        Mesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    }
    if (auto* Capsule = GetOwner()->FindComponentByClass<UCapsuleComponent>())
        Capsule->SetCollisionResponseToChannel(ECC_Visibility, bNpcHitZones ? ECR_Ignore : ECR_Block);
}

void USDBHealthComponent::ConfigureHitReaction(TSubclassOf<USDBWeaponOverlayAnimInstance> OverlayClass)
{
    if (!OverlayClass) return;
    HitReactionMesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*GetOwner());
    HitReactionOverlayClass = OverlayClass;
}

bool USDBHealthComponent::RetainHitReactionLayer(const USkeletalMeshComponent* Mesh)
{
    if (HitReactionMesh.Get() != Mesh || !GetWorld()->GetTimerManager().IsTimerActive(HitReactionTimer)) return false;
    bTemporaryHitReactionLayer = true;
    return true;
}

void USDBHealthComponent::RefineBulletHit(FHitResult& Hit, const FVector& Direction) const
{
    USkeletalMeshComponent* Mesh = HitReactionMesh.Get();
    if (!Mesh || Hit.GetComponent() == Mesh) return;

    // Movement still uses the capsule. Query the skeletal bodies for the visible wound location.
    FHitResult MeshHit;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBFleshImpact), false);
    if (Mesh->LineTraceComponent(MeshHit, Hit.ImpactPoint - Direction * 55.0, Hit.ImpactPoint + Direction * 65.0, Query)
        && !MeshHit.bStartPenetrating)
    {
        Hit.ImpactPoint = MeshHit.ImpactPoint;
        Hit.ImpactNormal = MeshHit.ImpactNormal;
        Hit.BoneName = MeshHit.BoneName;
    }
}

float USDBHealthComponent::GetBulletDamage(float BaseDamage, FName HitBone) const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    if (!bNpcHitZones || !Pawn || Pawn->IsPlayerControlled() || HitBone.IsNone() || BaseDamage <= 0.f)
        return BaseDamage;

    static const FName Head(TEXT("head"));
    if (HitBone == Head) return FMath::Max(Health, BaseDamage);

    static const TMap<FName, float> LimbScale = {
        {TEXT("upperarm_l"), .7f}, {TEXT("upperarm_r"), .7f},
        {TEXT("lowerarm_l"), .7f}, {TEXT("lowerarm_r"), .7f},
        {TEXT("thigh_l"), .8f}, {TEXT("thigh_r"), .8f},
        {TEXT("calf_l"), .8f}, {TEXT("calf_r"), .8f},
        {TEXT("hand_l"), .5f}, {TEXT("hand_r"), .5f},
        {TEXT("foot_l"), .5f}, {TEXT("foot_r"), .5f}
    };
    const float* Scale = LimbScale.Find(HitBone);
    return Scale ? BaseDamage * *Scale : BaseDamage;
}

void USDBHealthComponent::HandlePointDamage(AActor*, float Amount, AController*, FVector HitLocation,
    UPrimitiveComponent* HitComponent, FName Bone, FVector ShotDirection, const UDamageType*, AActor* Causer)
{
    if (!IsAlive() || !FMath::IsFinite(Amount) || Amount <= 0.f) return;
    const FVector Forward = GetOwner()->GetActorForwardVector();
    const FVector Direction = ShotDirection.GetSafeNormal2D(UE_SMALL_NUMBER, -Forward);
    if (Amount - FMath::Min(Armor, Amount * .75f) >= Health)
    {
        FDeathPointHit& Hit = DeathPointHit.Emplace();
        Hit.Direction = ShotDirection.GetSafeNormal(UE_SMALL_NUMBER, -Forward);
        Hit.Bone = Bone;
        if ((HitComponent || !Bone.IsNone()) && !HitLocation.ContainsNaN()) Hit.ImpactPoint = HitLocation;
        return;
    }
    if (!HitReactionMesh.IsValid() || !Cast<ASDBWeaponActor>(Causer)) return;
    const double Now = GetWorld()->GetTimeSeconds();
    // Pellets fired together share one reaction. A new shot can interrupt the recovery.
    if (Now - LastBulletHitTime < .055) return;
    const FVector Chest = HitReactionMesh->GetSocketLocation(TEXT("spine_03"));
    const double Height = FMath::GetMappedRangeValueClamped(FVector2D(-55.0, 45.0), FVector2D(.8, 1.25), HitLocation.Z - Chest.Z);
    const double Strength = FMath::GetMappedRangeValueClamped(FVector2D(8.0, 35.0), FVector2D(.65, 1.0), Amount);
    PreviousHitReaction = GetBulletHitReaction();
    const auto InChain = [&](FName Root) { return Bone == Root || HitReactionMesh->BoneIsChildOf(Bone, Root); };
    HitZone = InChain(TEXT("neck_01")) ? EHitZone::Head :
              InChain(TEXT("clavicle_r")) ? EHitZone::RightArm :
              InChain(TEXT("clavicle_l")) ? EHitZone::LeftArm :
              InChain(TEXT("thigh_r")) ? EHitZone::RightLeg :
              InChain(TEXT("thigh_l")) ? EHitZone::LeftLeg : EHitZone::Torso;
    HitImpulse = Direction * Height * Strength;
    LastBulletHitTime = Now;
    RequestReactionLayer(HitReactionSeconds);
}

void USDBHealthComponent::RequestReactionLayer(float Seconds)
{
    USkeletalMeshComponent* Mesh = HitReactionMesh.Get();
    if (!Mesh || !HitReactionOverlayClass) return;
    const UAnimInstance* Current = Mesh->GetPostProcessInstance();
    if (!Mesh->GetDisablePostProcessBlueprint() && !Cast<USDBWeaponOverlayAnimInstance>(Current))
    {
        // Unarmed GASP characters normally use their mesh's corrective post process.
        PreviousPostProcessClass = Current ? Current->GetClass() : nullptr;
        if (const USkeletalMesh* Asset = Mesh->GetSkeletalMeshAsset(); Asset && PreviousPostProcessClass.Get() == Asset->GetPostProcessAnimBlueprint().Get())
            PreviousPostProcessClass = nullptr;
        SetReactionOverlay(*Mesh, HitReactionOverlayClass);
        bTemporaryHitReactionLayer = true;
    }
    FTimerManager& Timers = GetWorld()->GetTimerManager();
    if (Timers.GetTimerRemaining(HitReactionTimer) < Seconds)
        Timers.SetTimer(HitReactionTimer, this, &ThisClass::EndHitReaction, Seconds, false);
}

void USDBHealthComponent::EndHitReaction()
{
    if (!bTemporaryHitReactionLayer) return;
    bTemporaryHitReactionLayer = false;
    const APawn* Pawn = Cast<APawn>(GetOwner());
    const AController* Controller = Pawn ? Pawn->GetController() : nullptr;
    const auto* Weapon = Controller ? Controller->FindComponentByClass<USDBWeaponComponent>() : nullptr;
    if (USkeletalMeshComponent* Mesh = HitReactionMesh.Get(); Mesh && (!Weapon || !Weapon->IsBoundToPawn(Pawn)) &&
        Cast<USDBWeaponOverlayAnimInstance>(Mesh->GetPostProcessInstance()))
        SetReactionOverlay(*Mesh, PreviousPostProcessClass);
    PreviousPostProcessClass = nullptr;
}

FVector USDBHealthComponent::GetBulletHitReaction() const
{
    const double Age = GetWorld()->GetTimeSeconds() - LastBulletHitTime;
    if (Age >= HitReactionSeconds) return FVector::ZeroVector;
    const double Attack = FMath::SmoothStep(0.0, .055, Age);
    const double Recovery = 1.0 - FMath::SmoothStep(.065, static_cast<double>(HitReactionSeconds), Age);
    return FMath::Lerp(PreviousHitReaction, HitImpulse, Attack) * Recovery;
}
