#include "Weapons/SDBWeaponComponent.h"
#include "AI/SDBEnemyComponent.h"
#include "AI/SDBWantedComponent.h"
#include "Combat/SDBHealthComponent.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDamageComponent.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Weapons/SDBWeaponActor.h"
#include "Weapons/SDBWeaponEffectsSubsystem.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#include "Weapons/SDBWeaponTarget.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "CollisionQueryParams.h"
#include "Components/AudioComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "MoverComponent.h"
#include "MoverDataModelTypes.h"
#include "MoveLibrary/BasedMovementUtils.h"
#include "Player/SDBPlayerController.h"
#include "Combat/SDBFightComponent.h"
#include "UObject/UnrealType.h"

namespace
{
constexpr float ActionPoseEntrySeconds = .24f;
constexpr float SwitchLowerSeconds = .28f;
const FName TraversingMode(TEXT("Traversing"));

bool IsCoverHit(const FHitResult& Hit)
{
    const AActor* Actor = Hit.GetActor();
    return Hit.bBlockingHit && Actor && !Actor->IsA<ASDBWeaponTarget>() &&
        (!Actor->IsA<APawn>() || Actor->IsA<ASDBDrivableVehicle>());
}

// GASP derives rotation mode, gait and directional locomotion from this input
// before packing its Mover custom data. Scope the override to that producer
// call so hip-fire uses the same selection as ADS without latching mouse input.
struct FScopedGASPAimInput
{
    FBoolProperty* Property = nullptr;
    void* InputState = nullptr;
    bool bOriginalValue = false;

    FScopedGASPAimInput(APawn* Pawn, bool bForceAim)
    {
        if (!Pawn || !bForceAim) return;
        FStructProperty* StateProperty = FindFProperty<FStructProperty>(Pawn->GetClass(), TEXT("PlayerInputState"));
        if (!StateProperty || StateProperty->Struct->GetFName() != FName(TEXT("S_PlayerInputState"))) return;
        for (TFieldIterator<FBoolProperty> It(StateProperty->Struct); It; ++It)
        {
            if (!It->GetName().StartsWith(TEXT("WantsToAim_"))) continue;
            Property = *It;
            InputState = StateProperty->ContainerPtrToValuePtr<void>(Pawn);
            bOriginalValue = Property->GetPropertyValue_InContainer(InputState);
            Property->SetPropertyValue_InContainer(InputState, true);
            break;
        }
    }

    ~FScopedGASPAimInput()
    {
        if (Property) Property->SetPropertyValue_InContainer(InputState, bOriginalValue);
    }
};
}

USDBWeaponComponent::USDBWeaponComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

bool USDBWeaponComponent::Resupply(ESDBWeaponType Type, bool bSingleMagazine)
{
    EnsureAmmo();
    for (int32 I = 0; I < WeaponDefinitions.Num(); ++I)
    {
        const auto* Def = WeaponDefinitions[I].Get();
        if (!Def || Def->WeaponType != Type) continue;
        const int32 Limit = FMath::Max(Def->StartingReserve, Def->MagazineSize * 2);
        if (ReserveAmmo[I] >= Limit) return false;
        ReserveAmmo[I] = bSingleMagazine ? FMath::Min(Limit, ReserveAmmo[I] + Def->MagazineSize) : Limit;
        return true;
    }
    return false;
}

void USDBWeaponComponent::EnsureAmmo()
{
    while (MagazineAmmo.Num() < WeaponDefinitions.Num())
    {
        const USDBWeaponDefinition* Definition = WeaponDefinitions[MagazineAmmo.Num()];
        MagazineAmmo.Add(Definition ? FMath::Max(1, Definition->MagazineSize) : 0);
        ReserveAmmo.Add(Definition ? FMath::Max(0, Definition->StartingReserve) : 0);
    }
}

USDBWeaponDefinition* USDBWeaponComponent::GetDefinition() const
{
    return WeaponDefinitions.IsValidIndex(SelectedIndex) ? WeaponDefinitions[SelectedIndex].Get() : nullptr;
}

int32 USDBWeaponComponent::GetAmmo() const { return MagazineAmmo.IsValidIndex(SelectedIndex) ? MagazineAmmo[SelectedIndex] : 0; }
int32 USDBWeaponComponent::GetReserveAmmo() const { return ReserveAmmo.IsValidIndex(SelectedIndex) ? ReserveAmmo[SelectedIndex] : 0; }

bool USDBWeaponComponent::IsAiming() const
{
    if (IsInputSuspended()) return false;
    if (IsDrivingWeaponMode()) return IsVehicleAiming();
    const APlayerController* PC = Cast<APlayerController>(GetOwner());
    return PC ? (PC->IsInputKeyDown(EKeys::RightMouseButton) || PC->IsInputKeyDown(EKeys::Gamepad_LeftTrigger))
              : AITarget.IsValid() || bAimingAtPoint;
}

float USDBWeaponComponent::GetRecoveredBloom(float Now) const
{
    const USDBWeaponDefinition* Definition = GetDefinition();
    return Definition ? SpreadBloom * FMath::Exp(-(Now - LastShotTime) / FMath::Max(.01f, Definition->SpreadRecoverySeconds)) : 0.f;
}

float USDBWeaponComponent::GetSpreadDegrees() const
{
    const USDBWeaponDefinition* Definition = GetDefinition();
    if (!Definition || !GetWorld()) return 0.f;
    float MovementAlpha = 0.f;
    if (ControlledPawn && !IsDrivingWeaponMode())
    {
        const FVector Velocity = CharacterMover ? CharacterMover->GetVelocity() : ControlledPawn->GetVelocity();
        MovementAlpha = FMath::SmoothStep(30.0, 550.0, Velocity.Size2D());
    }
    const float Movement = FMath::Lerp(1.f, Definition->MovingSpreadMultiplier, MovementAlpha);
    const float Aim = IsAiming() ? Definition->AimSpreadMultiplier : 1.f;
    return FMath::Clamp(Definition->SpreadDegrees * Aim * Movement * (1.f + GetRecoveredBloom(GetWorld()->GetTimeSeconds())), 0.f, 15.f);
}

bool USDBWeaponComponent::IsPassengerRifle() const
{
    return bPassengerSeat && IsDrivingWeaponMode() && WeaponState != ESDBWeaponState::Holstered &&
        GetDefinition() && GetDefinition()->WeaponType == ESDBWeaponType::Rifle;
}

bool USDBWeaponComponent::IsVehicleAiming() const
{
    const auto* PC = Cast<APlayerController>(GetOwner());
    if (!PC || !IsDrivingWeaponMode() || IsInputSuspended() || WeaponState != ESDBWeaponState::Ready ||
        !GetDefinition() || !(PC->IsInputKeyDown(EKeys::RightMouseButton) ||
        PC->IsInputKeyDown(EKeys::Gamepad_LeftShoulder))) return false;
    if (!IsPassengerRifle()) return GetDefinition()->WeaponType == ESDBWeaponType::Pistol;

    // Keep the window pose on the passenger side instead of twisting through the driver.
    FVector Eye;
    FRotator View;
    PC->GetPlayerViewPoint(Eye, View);
    const double Yaw = DrivingVehicle->GetActorTransform().InverseTransformVectorNoScale(View.Vector()).Rotation().Yaw;
    return Yaw >= -12. && Yaw <= 165.;
}

void USDBWeaponComponent::SetPassengerWindow(bool bOpen)
{
    auto* Car = DrivingVehicle.Get();
    if (!Car || !bPassengerSeat) return;
    if (auto* Damage = Car->FindComponentByClass<USDBVehicleDamageComponent>())
        PassengerWindow = Damage->SetPassengerWindowOpen(bOpen);
    if (!bOpen) PassengerWindow.Init();
}

FVector USDBWeaponComponent::GetPassengerWindowCenter() const
{
    const auto* Car = DrivingVehicle.Get();
    if (!Car) return FVector::ZeroVector;
    const FVector Center = PassengerWindow.IsValid ? PassengerWindow.GetCenter() :
        Car->PassengerAnimationOrigin.GetLocation() + FVector(12., 45., 120.);
    return Car->GetActorTransform().TransformPosition(Center);
}

FVector USDBWeaponComponent::GetDrivingForward() const
{
    const ASDBDrivableVehicle* Vehicle = DrivingVehicle.Get();
    return Vehicle ? Vehicle->GetActorForwardVector() : FVector::ForwardVector;
}

void USDBWeaponComponent::DestroyVisual()
{
    if (PassengerWindow.IsValid) SetPassengerWindow(false);
    if (WeaponActor) WeaponActor->Destroy();
    WeaponActor = nullptr;
    bAttachedToHand = false;
}

bool USDBWeaponComponent::ShouldUseAimPose() const
{
    if (WeaponState != ESDBWeaponState::Ready || !GetDefinition() || !GetWorld()) return false;
    if (IsDrivingWeaponMode()) return IsVehicleAiming();
    const UAnimSequence* Fire = GetDefinition()->FireAnimation;
    const float HoldTime = FMath::Max(.45f, Fire ? Fire->GetPlayLength() : 0.f);
    return IsAiming() || bPendingShot || GetWorld()->GetTimeSeconds() - LastShotTime < HoldTime;
}

bool USDBWeaponComponent::IsUsingMovingPose() const
{
    return ControlledPawn && GetDefinition() && GetDefinition()->MovingAnimation &&
        WeaponState == ESDBWeaponState::Ready && !ShouldUseAimPose() && ControlledPawn->GetVelocity().SizeSquared2D() > 100.f;
}

void USDBWeaponComponent::RestoreMoverInput()
{
    if (IsValid(CharacterMover))
    {
        CharacterMover->OnMovementModeChanged.RemoveDynamic(this, &USDBWeaponComponent::OnMovementModeChanged);
        if (CharacterMover->InputProducers.Num() == 1 && CharacterMover->InputProducers[0] == this)
            CharacterMover->InputProducers = OriginalInputProducers;
    }
    CharacterMover = nullptr;
    OriginalInputProducers.Reset();
}

void USDBWeaponComponent::InstallMoverInput()
{
    if (CharacterMover && CharacterMover->HasBegunPlay() && !CharacterMover->InputProducers.Contains(this))
    {
        OriginalInputProducers = CharacterMover->InputProducers;
        CharacterMover->InputProducers.Reset();
        CharacterMover->InputProducers.Add(this);
    }
}

FVector USDBWeaponComponent::GetAimTargetWorld() const
{
    const APlayerController* PC = Cast<APlayerController>(GetOwner());
    if (!PC)
    {
        const APawn* Target = AITarget.Get();
        if (!Target) return LastAIAimPoint;
        return AITargetAimPoint.Get(Target->GetActorLocation() + FVector(0.0, 0.0, 22.0));
    }
    if (!GetWorld()) return FVector::ZeroVector;
    FVector Location;
    FRotator Rotation;
    PC->GetPlayerViewPoint(Location, Rotation);
    return TraceCameraAim(Location, Location + Rotation.Vector() * (GetDefinition() ? GetDefinition()->Range : 15000.f));
}

FHitResult USDBWeaponComponent::TracePlayerLine(const FVector& Start, const FVector& End) const
{
    // The reticle, obstruction preview and shot all ignore only the currently occupied car.
    const AActor* Ignored = DrivingVehicle.Get();
    if (!Ignored) Ignored = WeaponActor.Get();
    return USDBVehicleDamageComponent::TraceWeapon(this, Start, End, ControlledPawn, Ignored);
}

FVector USDBWeaponComponent::TraceCameraAim(const FVector& Start, const FVector& End) const
{
    const FHitResult Hit = TracePlayerLine(Start, End);
    return Hit.bBlockingHit ? Hit.ImpactPoint : End;
}

FHitResult USDBWeaponComponent::TracePlayerShot(const FVector& VisualMuzzle, const FVector& AimPoint, FVector& Direction) const
{
    // In a cabin the visual muzzle may already be beyond a window.
    const bool bInVehicle = IsDrivingWeaponMode();
    const FVector Origin = bInVehicle ? WeaponActor->GetActorLocation() : VisualMuzzle;
    Direction = (AimPoint - Origin).GetSafeNormal();
    const FHitResult Direct = TracePlayerLine(Origin, AimPoint + Direction * 5.f);
    if (bInVehicle || !IsCoverHit(Direct) || Direct.bStartPenetrating ||
        FVector::DistSquared(Direct.ImpactPoint, AimPoint) <= FMath::Square(5.) || !IsAiming()) return Direct;

    // Resolve shoulder-camera parallax without advancing along the view ray
    // or changing the point under the reticle (including spread).
    const APlayerController* PC = Cast<APlayerController>(GetOwner());
    if (!PC || !ControlledPawn || PC->GetViewTarget() != ControlledPawn) return Direct;
    FVector Eye;
    FRotator Rotation;
    PC->GetPlayerViewPoint(Eye, Rotation);
    const FVector ViewRay = (AimPoint - Eye).GetSafeNormal();
    if (FVector::DotProduct(ViewRay, Direction) <= 0.) return Direct;
    // Keep close cover restrictive. Further out, converge onto the actual view
    // line so a gap between several obstacles stays open at every depth.
    const double Blend = FMath::SmoothStep(130., 320., static_cast<double>(Direct.Distance));
    const FVector ToView = FVector::VectorPlaneProject(Eye - Origin, ViewRay);
    const FVector Offset = FMath::Lerp(ToView.GetClampedToMaxSize(24.), ToView.GetClampedToMaxSize(80.), Blend);
    const FVector Adjusted = Origin + Offset;
    if (Offset.IsNearlyZero() || TracePlayerLine(Origin, Adjusted).bBlockingHit) return Direct;

    // A second wall, another pawn or a deep corner must keep the original block.
    const FVector AdjustedDirection = (AimPoint - Adjusted).GetSafeNormal();
    const FHitResult Edge = TracePlayerLine(Adjusted, AimPoint + AdjustedDirection * 5.f);
    if (Edge.bStartPenetrating || (Edge.bBlockingHit &&
        FVector::DistSquared(Edge.ImpactPoint, AimPoint) > FMath::Square(5.))) return Direct;
    Direction = AdjustedDirection;
    return Edge;
}

bool USDBWeaponComponent::GetAimObstruction(FVector& ImpactPoint) const
{
    ImpactPoint = FVector::ZeroVector;
    const APlayerController* PC = Cast<APlayerController>(GetOwner());
    if (!PC || !WeaponActor || WeaponState != ESDBWeaponState::Ready || !IsAiming() || !ShouldOverlay() ||
        (!IsDrivingWeaponMode() && PC->GetViewTarget() != ControlledPawn)) return false;

    // Preview the centre of the spread cone without consuming randomness or applying any effects.
    const FVector AimPoint = GetAimTargetWorld();
    FVector Direction;
    const FHitResult Hit = TracePlayerShot(WeaponActor->GetMuzzleLocation(), AimPoint, Direction);
    if (!IsCoverHit(Hit)) return false;

    // The camera and shot normally reach the same surface. Only flag that
    // case for close cover, not distant scenery or the ground underfoot.
    const bool bIntercepted = FVector::DistSquared(Hit.ImpactPoint, AimPoint) > FMath::Square(5.);
    const FVector PawnLocation = ControlledPawn->GetActorLocation();
    const bool bNearby = IsDrivingWeaponMode() ? Hit.Distance < 200.f :
        FVector::DistSquared2D(Hit.ImpactPoint, PawnLocation) < FMath::Square(200.);
    const bool bNearCover = bNearby && (Hit.ImpactNormal.Z < .8 ||
        Hit.GetActor()->IsA<ASDBDrivableVehicle>() || Hit.ImpactPoint.Z > PawnLocation.Z - 30.);
    if (!bIntercepted && !bNearCover) return false;
    ImpactPoint = Hit.ImpactPoint;
    return true;
}

void USDBWeaponComponent::ProduceInput_Implementation(int32 SimTimeMs, FMoverInputCmdContext& InputCmdResult)
{
    // Preserve sample input generation, then adapt facing through Mover input.
    const auto* PC = Cast<ASDBPlayerController>(GetOwner());
    const auto* Fight = PC && WeaponState == ESDBWeaponState::Holstered && !IsDrivingWeaponMode() ? PC->Fight.Get() : nullptr;
    const bool bFighting = Fight && Fight->IsInStance();
    const bool bAimLocomotion = bFighting || (!IsDrivingWeaponMode() && ShouldUseAimPose() && ShouldOverlay());
    {
        FScopedGASPAimInput AimInput(ControlledPawn, bAimLocomotion);
        for (UObject* Producer : OriginalInputProducers)
            if (IsValid(Producer) && Producer != this)
                IMoverInputProducerInterface::Execute_ProduceInput(Producer, SimTimeMs, InputCmdResult);
    }
    FCharacterDefaultInputs* Inputs = InputCmdResult.InputCollection.FindMutableDataByType<FCharacterDefaultInputs>();
    if (!Inputs) return;
    if (IsInputSuspended())
    {
        Inputs->SetMoveInput(EMoveInputType::DirectionalIntent, FVector::ZeroVector);
        Inputs->OrientationIntent = FVector::ZeroVector;
        Inputs->SuggestedMovementMode = NAME_None;
        Inputs->bIsJumpJustPressed = false;
        Inputs->bIsJumpPressed = false;
        return;
    }
    // Also clear Mover input left over from a jump held before melee started.
    if (PC && PC->Fight && PC->Fight->BlocksJump())
        Inputs->bIsJumpJustPressed = Inputs->bIsJumpPressed = false;
    if (!bAimLocomotion) return;
    if (bFighting && Fight->LocksMovement())
        Inputs->SetMoveInput(EMoveInputType::DirectionalIntent, FVector::ZeroVector);
    if (!PC && !AITarget.IsValid() && !bAimingAtPoint) return;
    FVector Facing = bFighting ? Fight->Facing() : PC ? PC->GetControlRotation().Vector().GetSafeNormal2D()
        : (GetAimTargetWorld() - ControlledPawn->GetActorLocation()).GetSafeNormal2D();
    if (Inputs->bUsingMovementBase && Inputs->MovementBase)
    {
        FVector BasedFacing;
        if (UBasedMovementUtils::TransformWorldDirectionToBased(Inputs->MovementBase, Inputs->MovementBaseBoneName, Facing, BasedFacing))
            Facing = BasedFacing;
    }
    Inputs->OrientationIntent = Facing;
}

void USDBWeaponComponent::SetPawn(APawn* Pawn)
{
    if (ControlledPawn == Pawn && (!Pawn || CharacterMesh || bPawnDefeated)) return;
    ResetWeapon();
    RestoreMoverInput();
    if (IsValid(CharacterMesh))
    {
        CharacterMesh->RemoveTickPrerequisiteComponent(this);
        if (OriginalMeshTickOption) CharacterMesh->VisibilityBasedAnimTickOption = *OriginalMeshTickOption;
        auto* Health = IsValid(ControlledPawn) ? ControlledPawn->FindComponentByClass<USDBHealthComponent>() : nullptr;
        if (Cast<USDBWeaponOverlayAnimInstance>(CharacterMesh->GetPostProcessInstance()) &&
            (!Health || !Health->RetainHitReactionLayer(CharacterMesh)))
            CharacterMesh->SetOverridePostProcessAnimBP(nullptr);
    }
    OriginalMeshTickOption.Reset();
    MagazineAmmo.Reset();
    ReserveAmmo.Reset();
    SelectedIndex = INDEX_NONE;
    LastShotTime = -100.f;
    RecoilKick = RecoilOffset = AppliedRecoil = FVector2D::ZeroVector;
    ControlledPawn = Pawn;
    bPawnDefeated = false;
    AITarget.Reset();
    LastAIAimPoint = FVector::ZeroVector;
    bAimingAtPoint = false;
    CharacterMesh = nullptr;
    if (!Pawn) return;
    USDBHealthComponent* Health = USDBHealthComponent::FindOrAdd(*Pawn);
    if (!Health->IsAlive())
    {
        bPawnDefeated = true;
        return;
    }
    Health->SetWeaponSource(this);
    CharacterMover = Pawn->FindComponentByClass<UMoverComponent>();
    if (CharacterMover)
        CharacterMover->OnMovementModeChanged.AddUniqueDynamic(this, &USDBWeaponComponent::OnMovementModeChanged);
    InstallMoverInput();
    CharacterMesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*Pawn);
    if (CharacterMesh)
    {
        // A dismounting officer already has a live exit blend. Reinstalling
        // the same class would force a second initialization of the main graph.
        const auto* Layer = CharacterMesh->GetPostProcessInstance();
        if (OverlayClass && (!Layer || Layer->GetClass() != OverlayClass.Get() || !Pawn->ActorHasTag(TEXT("SDB.Police"))))
            CharacterMesh->SetOverridePostProcessAnimBP(OverlayClass);
        CharacterMesh->AddTickPrerequisiteComponent(this);
        if (!GetOwner()->IsA<APlayerController>())
        {
            OriginalMeshTickOption = CharacterMesh->VisibilityBasedAnimTickOption;
            CharacterMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
        }
    }
    EnsureAmmo();
}

ASDBWeaponActor* USDBWeaponComponent::DropOnDeath(const FVector& InheritedVelocity)
{
    bPawnDefeated = true;
    bRestoreOnFootWeapon = false;
    ASDBWeaponActor* Dropped = nullptr;
    if (IsValid(WeaponActor) && bAttachedToHand && !WeaponActor->IsHidden() && !WeaponActor->ActorHasTag(TEXT("SDB.Police.Taser")))
    {
        Dropped = WeaponActor.Get();
        WeaponActor = nullptr;
        Dropped->Drop(InheritedVelocity, !GetOwner()->IsA<APlayerController>());
    }
    ResetWeapon();
    SetAITarget(nullptr);
    return Dropped;
}

void USDBWeaponComponent::SetVehicleInputSuspended(bool bSuspended)
{
    if (bVehicleInputSuspended == bSuspended) return;
    bVehicleInputSuspended = bSuspended;
    if (bSuspended)
    {
        OnFootWeaponIndex = SelectedIndex;
        bRestoreOnFootWeapon = WeaponState != ESDBWeaponState::Holstered && WeaponState != ESDBWeaponState::Holstering;
        bInitializedDrivingLoadout = false;
        ResetWeapon();
        SelectedIndex = INDEX_NONE;
        return;
    }

    SetDrivingVehicle(nullptr);
    ResetWeapon();
    SelectedIndex = OnFootWeaponIndex;
    if (bRestoreOnFootWeapon && CharacterMesh && GetDefinition())
    {
        BeginEquip(SelectedIndex);
        AttachToHand();
        WeaponState = ESDBWeaponState::Ready;
    }
}

void USDBWeaponComponent::SetDrivingVehicle(ASDBDrivableVehicle* Vehicle, bool bRiding)
{
    ASDBDrivableVehicle* Previous = DrivingVehicle.Get();
    if (Previous == Vehicle && bPassengerSeat == bRiding) return;
    if (Previous && bPassengerSeat) SetPassengerWindow(false);
    PassengerWindow.Init();
    bPassengerSeat = Vehicle && bRiding;
    DrivingVehicle = Vehicle;
    CancelFireRequests();
    CancelReload();
    if (CharacterMesh && ControlledPawn && ControlledPawn->GetAttachParentActor() == (Vehicle ? Vehicle : Previous))
        CharacterMesh->SetDisablePostProcessBlueprint(!Vehicle);
    if (WeaponActor) WeaponActor->SetActorHiddenInGame(!Vehicle || !bAttachedToHand);

    if (!Vehicle || bInitializedDrivingLoadout) return;
    bInitializedDrivingLoadout = true;
    if (bRestoreOnFootWeapon && WeaponDefinitions.IsValidIndex(OnFootWeaponIndex) && WeaponDefinitions[OnFootWeaponIndex] &&
        WeaponDefinitions[OnFootWeaponIndex]->WeaponType == ESDBWeaponType::Pistol)
    {
        BeginEquip(OnFootWeaponIndex);
        AttachToHand();
        WeaponState = ESDBWeaponState::Ready;
    }
}

void USDBWeaponComponent::EquipDrivingPistol()
{
    if (!IsDrivingWeaponMode() || IsInputSuspended()) return;
    const int32 Index = WeaponDefinitions.IndexOfByPredicate([](const USDBWeaponDefinition* Definition)
    {
        return Definition && Definition->WeaponType == ESDBWeaponType::Pistol;
    });
    if (Index != INDEX_NONE) EquipWeapon(Index);
}

void USDBWeaponComponent::EquipWeapon(int32 Index)
{
    EnsureAmmo();
    if (bPawnDefeated || !ControlledPawn || !CharacterMesh || !WeaponDefinitions.IsValidIndex(Index) || !WeaponDefinitions[Index]) return;
    const auto Type = WeaponDefinitions[Index]->WeaponType;
    if (IsDrivingWeaponMode() && Type != ESDBWeaponType::Pistol &&
        !(bPassengerSeat && Type == ESDBWeaponType::Rifle)) return;
    if (WeaponState == ESDBWeaponState::Switching || WeaponState == ESDBWeaponState::Holstering)
    {
        PendingWeaponIndex = Index;
        return;
    }
    if (Index == SelectedIndex && WeaponState != ESDBWeaponState::Holstered) return;
    CancelFireRequests();
    if (WeaponState != ESDBWeaponState::Holstered && SelectedIndex != INDEX_NONE)
    {
        if (GetDefinition() && GetDefinition()->EquipAnimation)
        {
            BeginHolster(Index);
            return;
        }
        // Keep the old gun/definition until its arms have lowered. Repeated
        // selection inputs update the destination without restarting the blend.
        CancelReload();
        PendingWeaponIndex = Index;
        SwitchStartTime = GetWorld()->GetTimeSeconds();
        WeaponState = ESDBWeaponState::Switching;
        return;
    }
    BeginEquip(Index);
}

void USDBWeaponComponent::BeginEquip(int32 Index)
{
    // Reinstancing can leave references to a detached component in editor sessions.
    UWorld* World = GetWorld();
    if (!World) return;
    DestroyVisual();
    SpreadBloom = 0.f;
    PendingWeaponIndex = INDEX_NONE;
    SelectedIndex = Index;
    const USDBWeaponDefinition* Definition = GetDefinition();
    WeaponState = ESDBWeaponState::Equipping;
    if (IsPassengerRifle()) SetPassengerWindow(true);
    ActionStartTime = World->GetTimeSeconds();
    ++ActionRevision;
    ActionDuration = Definition->EquipAnimation ? Definition->EquipAnimation->GetPlayLength() : .5f;
    ActionDuration = FMath::Max(.2f, ActionDuration);
    FActorSpawnParameters Spawn;
    Spawn.Owner = ControlledPawn;
    Spawn.Instigator = ControlledPawn;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    WeaponActor = World->SpawnActor<ASDBWeaponActor>(ASDBWeaponActor::StaticClass(), FTransform::Identity, Spawn);
    if (WeaponActor)
    {
        WeaponActor->Configure(Definition);
        // Reveal the new model at the authored hand attachment moment; it must
        // not appear at the pelvis while the arms still hold the previous gun.
        WeaponActor->SetActorHiddenInGame(true);
        WeaponActor->AttachToComponent(CharacterMesh, FAttachmentTransformRules::SnapToTargetNotIncludingScale, TEXT("pelvis"));
        WeaponActor->SetActorRelativeTransform(FTransform(FRotator(0, 90, 0), FVector(0, 15, 0)));
    }
}

void USDBWeaponComponent::AttachToHand()
{
    if (!WeaponActor || !CharacterMesh || !GetDefinition()) return;
    WeaponActor->AttachToComponent(CharacterMesh, FAttachmentTransformRules::SnapToTargetNotIncludingScale, GetDefinition()->HandBone);
    WeaponActor->SetActorRelativeTransform(GetDefinition()->GripTransform);
    WeaponActor->SetActorHiddenInGame(false);
    bAttachedToHand = true;
}

void USDBWeaponComponent::HolsterWeapon()
{
    if (WeaponState == ESDBWeaponState::Holstering)
    {
        PendingWeaponIndex = INDEX_NONE;
        return;
    }
    BeginHolster();
}

void USDBWeaponComponent::BeginHolster(int32 Destination)
{
    CancelReload();
    const USDBWeaponDefinition* Definition = GetDefinition();
    UAnimSequence* Clip = Definition ? Definition->EquipAnimation.Get() : nullptr;
    if (!Definition || !Clip || !bAttachedToHand || !GetWorld())
    {
        // Nothing visible to put away (or a weapon without a holster clip).
        ResetWeapon();
        if (WeaponDefinitions.IsValidIndex(Destination) && WeaponDefinitions[Destination]) BeginEquip(Destination);
        return;
    }
    const float ReverseFrom = WeaponState == ESDBWeaponState::Equipping
        ? FMath::Clamp(GetActionTime(), 0.f, Clip->GetPlayLength()) : Clip->GetPlayLength();
    CancelFireRequests();
    PendingWeaponIndex = Destination;
    WeaponState = ESDBWeaponState::Holstering;
    ActionStartTime = GetWorld()->GetTimeSeconds();
    ActionDuration = FMath::Max(.001f, ReverseFrom);
    ++ActionRevision;
}

void USDBWeaponComponent::ResetWeapon()
{
    CancelFireRequests();
    CancelReload();
    LastConfirmedHitTime = -1.0;
    LastHitConfirmation = ESDBHitConfirmation::None;
    WeaponState = ESDBWeaponState::Holstered;
    PendingWeaponIndex = INDEX_NONE;
    DestroyVisual();
}

void USDBWeaponComponent::ToggleWeapon()
{
    if (bVehicleInputSuspended && IsInputSuspended()) return;
    if (WeaponState == ESDBWeaponState::Holstering)
    {
        PendingWeaponIndex = PendingWeaponIndex == INDEX_NONE ? SelectedIndex : INDEX_NONE;
        return;
    }
    if (WeaponState == ESDBWeaponState::Holstered && IsDrivingWeaponMode() &&
        !(bPassengerSeat && GetDefinition() && GetDefinition()->WeaponType == ESDBWeaponType::Rifle)) EquipDrivingPistol();
    else if (WeaponState == ESDBWeaponState::Holstered) EquipWeapon(SelectedIndex == INDEX_NONE ? 0 : SelectedIndex);
    else HolsterWeapon();
}

void USDBWeaponComponent::CycleWeapon()
{
    StepWeapon(1);
}

void USDBWeaponComponent::StepWeapon(int32 Direction)
{
    const int32 Count = WeaponDefinitions.Num();
    if (Count == 0) return;
    const int32 Index = PendingWeaponIndex != INDEX_NONE ? PendingWeaponIndex : SelectedIndex;
    if (IsDrivingWeaponMode())
    {
        if (bPassengerSeat && WeaponDefinitions.IsValidIndex(Index) && WeaponDefinitions[Index] &&
            WeaponDefinitions[Index]->WeaponType == ESDBWeaponType::Pistol)
        {
            const int32 Rifle = WeaponDefinitions.IndexOfByPredicate([](const USDBWeaponDefinition* Item)
            {
                return Item && Item->WeaponType == ESDBWeaponType::Rifle;
            });
            if (Rifle != INDEX_NONE) EquipWeapon(Rifle);
        }
        else EquipDrivingPistol();
        return;
    }
    const int32 Next = Index == INDEX_NONE ? (Direction > 0 ? 0 : Count - 1) : (Index + Direction + Count) % Count;
    EquipWeapon(Next);
}

void USDBWeaponComponent::StartFire()
{
    // A blocked press is not queued through equip/reload. Press again when ready.
    if (IsInputSuspended() || (IsDrivingWeaponMode() && !IsVehicleAiming()) ||
        WeaponState != ESDBWeaponState::Ready || !GetDefinition() || !WeaponActor ||
        (CharacterMesh && CharacterMesh->GetAnimInstance() && CharacterMesh->GetAnimInstance()->IsAnyMontagePlaying())) return;
    if (GetAmmo() <= 0)
    {
        if (GetNetMode() != NM_DedicatedServer)
            if (auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>())
                Effects->PlayDryFire(WeaponActor->GetActorLocation());
        return;
    }
    bTriggerHeld = true;
    // One short press survives release while the arms rise. Additional presses
    // coalesce into this one request rather than accumulating a delayed burst.
    bPendingShot = true;
    TryFire();
}

void USDBWeaponComponent::StopFire() { bTriggerHeld = false; }

void USDBWeaponComponent::CancelFireRequests()
{
    bTriggerHeld = false;
    bPendingShot = false;
}

bool USDBWeaponComponent::IsInputSuspended() const
{
    if (const auto* PC = Cast<ASDBPlayerController>(GetOwner()); PC && (PC->IsArrested() || (PC->Wanted && PC->Wanted->IsStunned())))
        return true;
    return bPawnDefeated || (bVehicleInputSuspended && !IsDrivingWeaponMode()) ||
           USDBVehicleImpactRecoveryComponent::IsRecovering(ControlledPawn.Get());
}

void USDBWeaponComponent::Reload()
{
    if ((bVehicleInputSuspended && IsInputSuspended()) || IsTraversing()) return;
    EnsureAmmo();
    const USDBWeaponDefinition* Definition = GetDefinition();
    if (WeaponState != ESDBWeaponState::Ready || !Definition) return;
    CancelFireRequests();
    if (GetAmmo() >= Definition->MagazineSize || GetReserveAmmo() <= 0) return;
    WeaponState = ESDBWeaponState::Reloading;
    NextReloadSound = 0;
    ActionStartTime = GetWorld()->GetTimeSeconds();
    ++ActionRevision;
    ActionDuration = Definition->ReloadAnimation ? Definition->ReloadAnimation->GetPlayLength() : 1.5f;
    ActionDuration = FMath::Max(.2f, ActionDuration);
}

bool USDBWeaponComponent::IsTraversing() const
{
    return IsValid(CharacterMover) && !IsDrivingWeaponMode() &&
        (CharacterMover->GetMovementModeName() == TraversingMode ||
         CharacterMover->GetNextMovementModeName() == TraversingMode);
}

void USDBWeaponComponent::OnMovementModeChanged(const FName&, const FName& NewMode)
{
    if (NewMode == TraversingMode && !IsDrivingWeaponMode()) CancelReload();
}

void USDBWeaponComponent::CancelReload()
{
    if (WeaponState != ESDBWeaponState::Reloading) return;
    WeaponState = ESDBWeaponState::Ready;
    for (const TWeakObjectPtr<UAudioComponent>& Sound : ActiveReloadSounds)
        if (UAudioComponent* Audio = Sound.Get()) Audio->Stop();
    ActiveReloadSounds.Reset();
}

bool USDBWeaponComponent::CanFire(float Now) const
{
    const USDBWeaponDefinition* Definition = GetDefinition();
    if (!Definition || !WeaponActor || IsInputSuspended() ||
        (IsDrivingWeaponMode() && !IsVehicleAiming()) ||
        WeaponState != ESDBWeaponState::Ready || GetAmmo() <= 0 ||
        (CharacterMesh && CharacterMesh->GetAnimInstance() && CharacterMesh->GetAnimInstance()->IsAnyMontagePlaying())) return false;
    const USDBWeaponOverlayAnimInstance* Overlay = CharacterMesh ? Cast<USDBWeaponOverlayAnimInstance>(CharacterMesh->GetPostProcessInstance()) : nullptr;
    return Overlay && Overlay->IsFirePoseReady() && Now - LastShotTime + KINDA_SMALL_NUMBER >= FMath::Max(.03f, Definition->FireInterval);
}

void USDBWeaponComponent::RecordShot(float Now)
{
    bPendingShot = false;
    --MagazineAmmo[SelectedIndex];
    SpreadBloom = FMath::Min(1.6f, GetRecoveredBloom(Now) + GetDefinition()->SpreadBloomPerShot);
    LastShotTime = Now;
    ++ShotsFired;
}

void USDBWeaponComponent::UpdateCameraRecoil(APlayerController& Controller, float DeltaTime)
{
    if (RecoilKick.IsNearlyZero(.001) && RecoilOffset.IsNearlyZero(.001))
        RecoilKick = RecoilOffset = FVector2D::ZeroVector;
    else
    {
        // A short rise and a slower return, integrated alongside player look input.
        const double KickDecay = FMath::Exp(-DeltaTime / .085);
        const double OffsetDecay = FMath::Exp(-DeltaTime / .022);
        RecoilOffset = RecoilOffset * OffsetDecay + RecoilKick * ((KickDecay - OffsetDecay) / (1.0 - .022 / .085));
        RecoilKick *= KickDecay;
    }
    const FVector2D Delta = RecoilOffset - AppliedRecoil;
    if (Delta.IsNearlyZero(UE_SMALL_NUMBER)) return;
    FRotator Rotation = Controller.GetControlRotation().GetNormalized();
    const double Pitch = FMath::Clamp(Rotation.Pitch + Delta.X, -80.0, 80.0);
    // Discard kick that was pushed past the view limit so recovery cannot pull from it.
    RecoilOffset.X = AppliedRecoil.X + Pitch - Rotation.Pitch;
    Rotation.Pitch = Pitch;
    Rotation.Yaw += Delta.Y;
    Controller.SetControlRotation(Rotation);
    AppliedRecoil = RecoilOffset;
}

ESDBHitConfirmation USDBWeaponComponent::ApplyWeaponHit(FHitResult& Hit, const FVector& Direction,
    AController& Shooter, bool bSpawnParticles)
{
    AActor* Actor = Hit.GetActor();
    const auto* Health = Actor ? Actor->FindComponentByClass<USDBHealthComponent>() : nullptr;
    const auto* Target = Cast<ASDBWeaponTarget>(Actor);
    const float HealthBefore = Health ? Health->GetHealth() : (Target ? Target->Health : 0.f);
    if (Health) Health->RefineBulletHit(Hit, Direction);
    auto* Effects = GetNetMode() == NM_DedicatedServer ? nullptr : GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>();
    // Anchor the mark on the current panel before damage can replace its mesh.
    if (Effects && !Health) Effects->PlaySurfaceHit(Hit, Direction, bSpawnParticles);
    // Both the point reaction and the subsequent health event must see the same damage.
    const float BaseDamage = GetDefinition()->Damage;
    const float Amount = Health ? Health->GetBulletDamage(BaseDamage, Hit.BoneName) : BaseDamage;
    const float Damage = Actor ? UGameplayStatics::ApplyPointDamage(Actor, Amount, Direction, Hit, &Shooter, WeaponActor, nullptr) : 0.f;
    if (Effects && Health && Damage > 0.f && bSpawnParticles) Effects->PlayFleshHit(Hit, Direction);
    const float HealthAfter = Health ? Health->GetHealth() : (Target ? Target->Health : 0.f);
    if (HealthAfter >= HealthBefore) return ESDBHitConfirmation::None;
    if (Health && HealthBefore > 0.f && !Health->IsAlive() && Actor->IsA<APawn>() && !CastChecked<APawn>(Actor)->IsPlayerControlled())
        return ESDBHitConfirmation::EnemyKilled;
    return ESDBHitConfirmation::Hit;
}

void USDBWeaponComponent::SetAITarget(APawn* Target, TOptional<FVector> AimPoint)
{
    if (AITarget.IsValid()) LastAIAimPoint = GetAimTargetWorld();
    AITarget = Target;
    AITargetAimPoint = AimPoint;
    bAimingAtPoint = false;
}

void USDBWeaponComponent::SetAIAimPoint(const FVector& Point)
{
    // Keep positional aim independent of the pawn's unseen movement.
    AITarget.Reset();
    AITargetAimPoint.Reset();
    LastAIAimPoint = Point;
    bAimingAtPoint = true;
}

FVector USDBWeaponComponent::GetAIMuzzleLocation() const
{
    return WeaponActor ? WeaponActor->GetMuzzleLocation() : GetOwner()->GetActorLocation();
}

bool USDBWeaponComponent::TryDischargeTaser(APawn& Target)
{
    const auto* Def = GetDefinition();
    const float Now = GetWorld()->GetTimeSeconds();
    if (!Def || !Def->TaserModel || AITarget.Get() != &Target || !CanFire(Now)) return false;
    auto* Body = USDBWeaponOverlayAnimInstance::FindCharacterMesh(Target);
    if (!Body) return false;
    const FVector From = GetAIMuzzleLocation();
    const FVector To = Body->GetSocketLocation(TEXT("spine_03"));
    const FVector Aim = (To-From).GetSafeNormal();
    if (FVector::DistSquared(From,To) > FMath::Square(Def->Range) ||
        FVector::DotProduct(WeaponActor->GetActorForwardVector(),Aim) < .88) return false;
    const FHitResult Block = USDBVehicleDamageComponent::TraceWeapon(this, From, To, ControlledPawn, &Target);
    if (Block.bBlockingHit && Block.GetActor() != &Target) return false;
    if (!USDBVehicleImpactRecoveryComponent::ApplyStun(Target, Aim, 2.5)) return false;
    RecordShot(Now);
    WeaponActor->Discharge(*Def,*Body);
    return true;
}

bool USDBWeaponComponent::TryFireAIShot(double AimErrorRadius)
{
    if (GetDefinition() && GetDefinition()->TaserModel) return false;
    APawn* Target = AITarget.Get();
    AController* Shooter = Cast<AController>(GetOwner());
    if ((!Target && !bAimingAtPoint) || !Shooter || Shooter->IsPlayerController() || !GetWorld())
        return false;
    const float Now = GetWorld()->GetTimeSeconds();
    if (!CanFire(Now)) return false;

    const FVector Muzzle = GetAIMuzzleLocation();
    const FVector AimPoint = GetAimTargetWorld();
    const FVector ToAim = AimPoint - Muzzle;
    const FVector AimDirection = ToAim.GetSafeNormal();
    if (FVector::DotProduct(WeaponActor->GetActorForwardVector(), AimDirection) < 0.90) return false;

    const double Angle = FMath::Min(FMath::Atan2(AimErrorRadius, ToAim.Size()), FMath::DegreesToRadians(14.0));
    const FVector ShotDirection = FMath::VRandCone(AimDirection, Angle);
    const FVector End = Muzzle + ShotDirection * GetDefinition()->Range;
    // Compare the target's posed bodies against the first world impact. The
    // movement capsule may ignore Visibility or extend above a low pose.
    FHitResult Hit = USDBVehicleDamageComponent::TraceWeapon(this, Muzzle, End, ControlledPawn, Target);
    if (Target)
    {
        auto* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*Target);
        UPrimitiveComponent* TargetShape = Target->FindComponentByClass<UCapsuleComponent>();
        if (Mesh && Mesh->GetPhysicsAsset() && Mesh->IsPhysicsStateCreated()) TargetShape = Mesh;
        const FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBAIShotTarget), false);
        FHitResult TargetHit;
        if (TargetShape && TargetShape->LineTraceComponent(TargetHit, Muzzle, End, Query) &&
            (!Hit.bBlockingHit || TargetHit.Distance < Hit.Distance))
        {
            Hit = TargetHit;
            Hit.bBlockingHit = true;
        }
    }

    RecordShot(Now);
    WeaponActor->Flash();
    if (Hit.bBlockingHit)
    {
        ++HitsRegistered;
        ApplyWeaponHit(Hit, ShotDirection, *Shooter, true);
    }
    if (GetNetMode() != NM_DedicatedServer)
        if (auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>())
            Effects->PlayTracer(Muzzle, Hit.bBlockingHit ? Hit.ImpactPoint : End, true);
    return true;
}

void USDBWeaponComponent::TryFire()
{
    APlayerController* PC = Cast<APlayerController>(GetOwner());
    if (!PC || !GetWorld()) return;
    const float Now = GetWorld()->GetTimeSeconds();
    if (!CanFire(Now)) return;
    const USDBWeaponDefinition* Definition = GetDefinition();
    const float Spread = FMath::DegreesToRadians(GetSpreadDegrees());
    RecordShot(Now);
    FVector ViewLocation;
    FRotator ViewRotation;
    PC->GetPlayerViewPoint(ViewLocation, ViewRotation);
    ASDBPlayerController* SDBController = Cast<ASDBPlayerController>(PC);
    if (SDBController)
    {
        SDBController->Wanted->ReportPublicGunfire();
        SDBController->PlayWeaponFireFeedback(Definition->WeaponType);
    }
    const FVector VisualMuzzle = WeaponActor->GetMuzzleLocation();
    auto* Effects = GetNetMode() == NM_DedicatedServer ? nullptr : GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>();
    TArray<AActor*, TInlineAllocator<8>> FleshHits;
    ESDBHitConfirmation ShotConfirmation = ESDBHitConfirmation::None;
    WeaponActor->Flash();
    for (int32 Pellet = 0; Pellet < FMath::Clamp(Definition->Pellets, 1, 32); ++Pellet)
    {
        const FVector AimDirection = FMath::VRandCone(ViewRotation.Vector(), Spread);
        const FVector AimPoint = TraceCameraAim(ViewLocation, ViewLocation + AimDirection * Definition->Range);
        FVector ShotDirection;
        FHitResult MuzzleHit = TracePlayerShot(VisualMuzzle, AimPoint, ShotDirection);
        if (ASDBDrivableVehicle* Vehicle = DrivingVehicle.Get())
            if (auto* Damage = Vehicle->FindComponentByClass<USDBVehicleDamageComponent>())
                Damage->BreakWindowFromInside(MuzzleHit.TraceStart, MuzzleHit.bBlockingHit ? MuzzleHit.ImpactPoint : AimPoint);
        if (MuzzleHit.bBlockingHit)
        {
            ++HitsRegistered;
            AActor* HitActor = MuzzleHit.GetActor();
            bool bSpawnParticles = Pellet < 4;
            if (HitActor && HitActor->FindComponentByClass<USDBHealthComponent>())
            {
                bSpawnParticles = !FleshHits.Contains(HitActor);
                if (bSpawnParticles) FleshHits.Add(HitActor);
            }
            const ESDBHitConfirmation PelletConfirmation = ApplyWeaponHit(MuzzleHit, ShotDirection, *PC, bSpawnParticles);
            if (PelletConfirmation != ESDBHitConfirmation::None && ShotConfirmation != ESDBHitConfirmation::EnemyKilled)
                ShotConfirmation = PelletConfirmation;
        }
        const FVector End = MuzzleHit.bBlockingHit ? MuzzleHit.ImpactPoint : AimPoint;
        const FVector TracerStart = IsDrivingWeaponMode() ? VisualMuzzle : MuzzleHit.TraceStart;
        if (Effects && Pellet < 3 && FVector::DotProduct(End - TracerStart, ShotDirection) > 0.0)
            Effects->PlayTracer(TracerStart, End);
    }
    if (ShotConfirmation != ESDBHitConfirmation::None)
    {
        LastConfirmedHitTime = GetWorld()->GetTimeSeconds();
        LastHitConfirmation = ShotConfirmation;
    }
    const double Kick = FMath::Clamp(Definition->RecoilPitch * (IsAiming() ? 1.55 : 2.05), 0.0, 8.0);
    RecoilKick.X = FMath::Min(8.0, RecoilKick.X + Kick);
    RecoilKick.Y = FMath::Clamp(RecoilKick.Y + Kick * FMath::FRandRange(-.34, .34), -3.0, 3.0);
}

float USDBWeaponComponent::GetActionTime() const
{
    // Draw and reverse holster both play during their entry crossfade.
    // Only reload retains its authored preparation interval.
    const float EntryDelay = WeaponState == ESDBWeaponState::Equipping || WeaponState == ESDBWeaponState::Holstering
        ? 0.f : GetActionBlendInTime();
    return GetWorld() ? FMath::Max(0.f, GetWorld()->GetTimeSeconds() - ActionStartTime - EntryDelay) : 0.f;
}

float USDBWeaponComponent::GetActionBlendInTime() const
{
    if (GetDefinition() && GetDefinition()->WeaponType == ESDBWeaponType::Pistol)
    {
        if (WeaponState == ESDBWeaponState::Equipping) return FMath::Max(.01f, PistolEquipBlendInSeconds);
        if (WeaponState == ESDBWeaponState::Holstering) return FMath::Max(.01f, PistolHolsterBlendInSeconds);
    }
    if (WeaponState == ESDBWeaponState::Equipping) return .20f;
    if (WeaponState == ESDBWeaponState::Holstering) return .18f;
    return ActionPoseEntrySeconds;
}

float USDBWeaponComponent::GetActionPlaybackTime() const
{
    return WeaponState == ESDBWeaponState::Holstering
        ? FMath::Max(0.f, ActionDuration - GetActionTime()) : GetActionTime();
}

float USDBWeaponComponent::GetHandGripWeight() const
{
    if (!WeaponActor || !GetDefinition()) return 0.f;
    if (WeaponState == ESDBWeaponState::Equipping || WeaponState == ESDBWeaponState::Holstering)
    {
        // Close just before attachment. Reverse the same curve as the prop disappears.
        const UAnimSequence* Clip = GetDefinition()->EquipAnimation;
        const float Length = Clip ? Clip->GetPlayLength() : ActionDuration;
        return FMath::SmoothStep(.24f * Length, .4f * Length, GetActionPlaybackTime());
    }
    return bAttachedToHand && !WeaponActor->IsHidden() ? 1.f : 0.f;
}

float USDBWeaponComponent::GetActionWeight() const
{
    if (WeaponState != ESDBWeaponState::Equipping && WeaponState != ESDBWeaponState::Reloading &&
        WeaponState != ESDBWeaponState::Holstering) return 0.f;
    // The proxy owns one continuous pistol return across the end of the clip.
    // Do not multiply it by a second action fade here.
    if (WeaponState == ESDBWeaponState::Equipping && GetDefinition() && GetDefinition()->WeaponType == ESDBWeaponType::Pistol)
        return 1.f;
    // Equip enters through one live GASP/weapon layer crossfade, then returns
    // promptly to the relaxed/aimed upper body at the end of the playing clip.
    const bool bLongGunDraw = WeaponState == ESDBWeaponState::Equipping && GetDefinition() &&
        GetDefinition()->WeaponType != ESDBWeaponType::Pistol;
    const float BlendOut = bLongGunDraw ? FMath::Min(.30f, ActionDuration * .45f) :
        FMath::Min(WeaponState == ESDBWeaponState::Equipping ? .14f : .32f, ActionDuration * .3f);
    const float Out = FMath::Clamp((ActionDuration - GetActionTime()) / BlendOut, 0.f, 1.f);
    const float Alpha = Out;
    return Alpha * Alpha * (3.f - 2.f * Alpha);
}

UAnimSequence* USDBWeaponComponent::GetActionAnimation() const
{
    const USDBWeaponDefinition* Definition = GetDefinition();
    if (!Definition) return nullptr;
    if (WeaponState == ESDBWeaponState::Reloading) return Definition->ReloadAnimation;
    if (WeaponState == ESDBWeaponState::Equipping || WeaponState == ESDBWeaponState::Holstering) return Definition->EquipAnimation;
    return nullptr;
}

bool USDBWeaponComponent::ShouldOverlay() const
{
    if (!ControlledPawn || !CharacterMesh || !GetDefinition() || WeaponState == ESDBWeaponState::Holstered || WeaponState == ESDBWeaponState::Switching ||
        (CharacterMesh->GetAnimInstance() && CharacterMesh->GetAnimInstance()->IsAnyMontagePlaying())) return false;
    return !GetDefinition()->bRelaxedCarry || WeaponState != ESDBWeaponState::Ready || ShouldUseAimPose();
}

void USDBWeaponComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    InstallMoverInput();
    if (APlayerController* PC = Cast<APlayerController>(GetOwner()))
    {
        if (PC->GetPawn() != ControlledPawn || (!CharacterMesh && PC->GetPawn())) SetPawn(PC->GetPawn());
        if (!IsInputSuspended()) UpdateCameraRecoil(*PC, DeltaTime);
        else RecoilKick = RecoilOffset = AppliedRecoil = FVector2D::ZeroVector;
    }
    if (IsInputSuspended())
    {
        CancelFireRequests();
        return;
    }
    if (!GetDefinition()) return;
    if (WeaponState == ESDBWeaponState::Holstering)
    {
        const UAnimSequence* Clip = GetDefinition()->EquipAnimation;
        // Invert the draw's attachment point. Keep following the hand until
        // the gun reaches the authored holster position, then hide it.
        if (bAttachedToHand && Clip && GetActionPlaybackTime() <= Clip->GetPlayLength() * .4f)
        {
            if (WeaponActor) WeaponActor->SetActorHiddenInGame(true);
            bAttachedToHand = false;
        }
        if (GetActionTime() >= ActionDuration)
        {
            const int32 Destination = PendingWeaponIndex;
            ResetWeapon();
            if (WeaponDefinitions.IsValidIndex(Destination) && WeaponDefinitions[Destination]) BeginEquip(Destination);
        }
        return;
    }
    if (WeaponState == ESDBWeaponState::Switching)
    {
        if (GetWorld()->GetTimeSeconds() - SwitchStartTime >= SwitchLowerSeconds)
        {
            const int32 Destination = PendingWeaponIndex;
            if (WeaponDefinitions.IsValidIndex(Destination) && WeaponDefinitions[Destination]) BeginEquip(Destination);
            else ResetWeapon();
        }
        return;
    }
    if (WeaponState == ESDBWeaponState::Equipping)
    {
        if (!bAttachedToHand && GetActionTime() >= ActionDuration * .4f) AttachToHand();
        if (GetActionTime() >= ActionDuration) WeaponState = ESDBWeaponState::Ready;
    }
    else if (WeaponState == ESDBWeaponState::Reloading)
    {
        // GASP queues this mode only after it finds and starts a traversal montage.
        // Check the queued mode before emitting another cue or transferring ammo.
        if (IsTraversing())
        {
            CancelReload();
            return;
        }
        const USDBWeaponDefinition& Definition = *GetDefinition();
        const float Elapsed = GetActionTime();
        if (Elapsed < ActionDuration && WeaponActor && GetNetMode() != NM_DedicatedServer)
        {
            if (auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>())
            {
                if (UAudioComponent* Audio = Effects->PlayReloadSound(Definition.WeaponType, WeaponActor->GetActorLocation(),
                    Elapsed / ActionDuration, NextReloadSound))
                    ActiveReloadSounds.Add(Audio);
            }
        }
        if (Elapsed >= ActionDuration)
        {
            const int32 Transfer = FMath::Min(Definition.MagazineSize - GetAmmo(), GetReserveAmmo());
            MagazineAmmo[SelectedIndex] += Transfer;
            ReserveAmmo[SelectedIndex] -= Transfer;
            WeaponState = ESDBWeaponState::Ready;
            ActiveReloadSounds.Reset();
        }
    }
    if ((IsDrivingWeaponMode() && !IsVehicleAiming()) ||
        (CharacterMesh && CharacterMesh->GetAnimInstance() && CharacterMesh->GetAnimInstance()->IsAnyMontagePlaying()))
        CancelFireRequests();
    if (bPendingShot || (bTriggerHeld && GetDefinition()->bAutomatic)) TryFire();
}

void USDBWeaponComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    ResetWeapon();
    RestoreMoverInput();
    Super::EndPlay(Reason);
}
