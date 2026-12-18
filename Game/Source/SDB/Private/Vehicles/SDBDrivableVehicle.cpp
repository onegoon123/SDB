#include "Vehicles/SDBDrivableVehicle.h"

#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraComponent.h"
#include "ChaosVehicleMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "UObject/ConstructorHelpers.h"
#include "Vehicles/SDBVehicleDamageComponent.h"

namespace
{
constexpr float DirectionChangeSpeed = 25.0f; // cm/s (0.9 km/h)
}

ASDBDrivableVehicle::ASDBDrivableVehicle()
{
    PrimaryActorTick.bCanEverTick = true;
    // Sweep the pose Chaos just produced, before this frame's camera update.
    PrimaryActorTick.TickGroup = TG_PostPhysics;
    static ConstructorHelpers::FObjectFinder<UAnimSequence> JumpExit(
        TEXT("/Game/Vehicles/Shared/Animations/SDB_AS_Jump_from_the_Car"));
    static ConstructorHelpers::FObjectFinder<UAnimMontage> ProneGetUp(
        TEXT("/Game/Characters/UEFN_Mannequin/Animations/Ragdoll/AM_M_ragdoll_getup_stand_F"));
    static ConstructorHelpers::FObjectFinder<UAnimMontage> SupineGetUp(
        TEXT("/Game/Characters/UEFN_Mannequin/Animations/Ragdoll/AM_M_ragdoll_getup_stand_B"));
    JumpExitAnimation = JumpExit.Object;
    FaceDownGetUp = ProneGetUp.Object;
    FaceUpGetUp = SupineGetUp.Object;

    ChaseArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("ChaseArm"));
    ChaseArm->SetupAttachment(GetMesh());
    ChaseArm->SetUsingAbsoluteRotation(true);
    ChaseArm->SetRelativeLocation(FVector(0, 0, 130));
    ChaseArm->TargetArmLength = 550.0f;
    ChaseArm->SocketOffset = FVector(0, 0, 25);
    ChaseArm->bEnableCameraLag = true;
    ChaseArm->CameraLagSpeed = 12.0f;

    ChaseCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("ChaseCamera"));
    ChaseCamera->SetupAttachment(ChaseArm, USpringArmComponent::SocketName);
    ChaseCamera->SetFieldOfView(85.0f);

    GetVehicleMovementComponent()->SetRequiresControllerForInputs(false);
}

void ASDBDrivableVehicle::BeginPlay()
{
    Super::BeginPlay();
    DamageComponent = FindComponentByClass<USDBVehicleDamageComponent>();
    UChaosVehicleMovementComponent* Movement = GetVehicleMovementComponent();
    // Chaos's combined pedal mode replaces partial service braking with full braking.
    Movement->bReverseAsBrake = false;
    GetMesh()->SetUseCCD(true);
    InitializePedestrianImpacts();
    AimCamera(0.0f, -12.0f);
    Park();
}

void ASDBDrivableVehicle::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (USDBVehicleDamageComponent* Damage = DamageComponent.Get()) Damage->ApplyPuncturedTireDrag();
    CheckPedestrianImpacts(DeltaSeconds);
}

bool ASDBDrivableVehicle::IsStopped() const
{
    return GetMesh()->GetPhysicsLinearVelocity().SizeSquared() < FMath::Square(45.0f);
}

bool ASDBDrivableVehicle::CanWalkOut() const
{
    return GetMesh()->GetPhysicsLinearVelocity().Size() * 0.036 <= MaxWalkOutSpeedKmh;
}

bool ASDBDrivableVehicle::BrakeForExit(bool bExitAnimationFinished)
{
    if (GetMesh()->GetPhysicsLinearVelocity().SizeSquared() <= FMath::Square(15.0f))
    {
        Park();
        return true;
    }

    ApplyDriveInputs(0.0f, bExitAnimationFinished ? 1.0f : 0.25f, 0.0f, false);
    return false;
}

void ASDBDrivableVehicle::Park()
{
    UChaosVehicleMovementComponent* Movement = GetVehicleMovementComponent();
    Movement->SetParked(true);
    Movement->SetThrottleInput(0.0f);
    Movement->SetBrakeInput(0.0f);
    Movement->SetSteeringInput(0.0f);
    Movement->SetHandbrakeInput(true);
}

bool ASDBDrivableVehicle::CanReduceTrafficDetail() const
{
    const USDBVehicleDamageComponent* Damage = DamageComponent.Get();
    return !GetController() && Damage && Damage->IsUndamagedForTraffic();
}

void ASDBDrivableVehicle::SetTrafficInterval(float Seconds)
{
    if (TrafficInterval == Seconds) return;
    // Keep Chaos, end-physics sync, CCD and the contact guard running every frame.
    // Only the wheel pose and the unused camera's spring-arm sweep can wait.
    if (TrafficInterval == 0.f)
    {
        FullMeshInterval = GetMesh()->GetComponentTickInterval();
        bRestoreChaseArm = ChaseArm->IsComponentTickEnabled();
        ChaseArm->SetComponentTickEnabled(false);
    }
    TrafficInterval = Seconds;
    GetMesh()->SetComponentTickIntervalAndCooldown(FMath::Max(FullMeshInterval, Seconds));
    if (Seconds == 0.f && bRestoreChaseArm) ChaseArm->SetComponentTickEnabled(true);
}

bool ASDBDrivableVehicle::RepositionTrafficCar(const FVector& Location, const FRotator& Rotation)
{
    UChaosVehicleMovementComponent* Movement = GetVehicleMovementComponent();
    const USDBVehicleDamageComponent* Damage = DamageComponent.Get();
    if (!Movement || !GetMesh()->IsSimulatingPhysics() || GetController() || GetAttachParentActor() ||
        !ActorHasTag(TEXT("SDB.Hanbit.TrafficCar")) || ActorHasTag(TEXT("SDB.Hanbit.Claimed")) ||
        !Damage || !Damage->IsUndamagedForTraffic()) return false;

    if (!SetActorLocationAndRotation(Location, Rotation, false, nullptr, ETeleportType::TeleportPhysics))
        return false;
    // Reset the drivetrain and wheel contacts without recreating the actor or its visual components.
    Movement->ResetVehicle();
    Park();
    GetMesh()->WakeAllRigidBodies();
    // The next pedestrian sweep must start at the new location.
    InitializePedestrianImpacts();
    return true;
}

void ASDBDrivableVehicle::ApplyServiceBrake(float Strength, float Steering, bool bHandbrake)
{
    ApplyDriveInputs(0.0f, Strength, Steering, bHandbrake);
}

void ASDBDrivableVehicle::Drive(float Throttle, float Brake, float Steering, bool bHandbrake)
{
    if (IsDriveDisabled() || (Throttle > 0.0f && Brake > 0.0f))
    {
        ApplyServiceBrake(Brake, Steering, bHandbrake);
        return;
    }
    if (Throttle <= 0.0f && Brake <= 0.0f)
    {
        ApplyDriveInputs(0.0f, 0.0f, Steering, bHandbrake);
        return;
    }

    UChaosVehicleMovementComponent* Movement = GetVehicleMovementComponent();
    const int32 Direction = Brake > 0.0f ? -1 : 1;
    const float Pedal = Brake > 0.0f ? Brake : Throttle;
    const int32 Gear = Movement->GetTargetGear();
    const FVector Velocity = GetMesh()->GetPhysicsLinearVelocity();
    const double ForwardSpeed = FVector::DotProduct(Velocity, GetActorForwardVector());
    const bool bChangingDirection = Direction < 0 ? Gear >= 0 : Gear < 0;
    const bool bMovingTooFastToShift = Velocity.SizeSquared2D() > FMath::Square(DirectionChangeSpeed);
    if (ForwardSpeed * Direction < -DirectionChangeSpeed || (bChangingDirection && bMovingTooFastToShift))
    {
        ApplyServiceBrake(Pedal, Steering, bHandbrake);
        return;
    }

    if (Gear == 0 || bChangingDirection) Movement->SetTargetGear(Direction, true);
    ApplyDriveInputs(Pedal, 0.0f, Steering, bHandbrake);
}

bool ASDBDrivableVehicle::IsDriveDisabled() const
{
    const USDBVehicleDamageComponent* Damage = DamageComponent.Get();
    return Damage && Damage->IsDriveDisabled();
}

USDBVehicleDamageComponent& ASDBDrivableVehicle::GetOrCreateChainDamage(const USDBVehicleDamageComponent& Source)
{
    if (USDBVehicleDamageComponent* Existing = DamageComponent.Get()) return *Existing;

    USDBVehicleDamageComponent* Damage = NewObject<USDBVehicleDamageComponent>(this);
    Damage->ConfigureChainReceiver(Source);
    AddInstanceComponent(Damage);
    DamageComponent = Damage;
    Damage->RegisterComponent();
    return *Damage;
}

void ASDBDrivableVehicle::CutDrivePower()
{
    UChaosVehicleMovementComponent* Movement = GetVehicleMovementComponent();
    Movement->SetThrottleInput(0.0f);
    Movement->SetTargetGear(0, true);
}

void ASDBDrivableVehicle::ApplyDriveInputs(float Throttle, float Brake, float Steering, bool bHandbrake)
{
    UChaosVehicleMovementComponent* Movement = GetVehicleMovementComponent();
    Movement->SetParked(false);
    Movement->SetThrottleInput(Throttle);
    Movement->SetBrakeInput(Brake);
    Movement->SetSteeringInput(Steering);
    Movement->SetHandbrakeInput(bHandbrake);
}

void ASDBDrivableVehicle::AimCamera(double YawOffset, double Pitch)
{
    ChaseArm->SetWorldRotation(FRotator(Pitch, GetActorRotation().Yaw + YawOffset, 0));
}

