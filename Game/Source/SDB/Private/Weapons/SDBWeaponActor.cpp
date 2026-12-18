#include "Weapons/SDBWeaponActor.h"
#include "Weapons/SDBWeaponDefinition.h"
#include "Weapons/SDBWeaponEffectsSubsystem.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundWave.h"
#include "Materials/MaterialInterface.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
const FName MuzzleMarker(TEXT("SDB_Muzzle"));
const FName EjectionMarker(TEXT("SDB_Ejection"));
}

ASDBWeaponActor::ASDBWeaponActor()
{
    PrimaryActorTick.bCanEverTick = false;
    Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    SetRootComponent(Root);
    Mesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("WeaponMesh"));
    Mesh->SetupAttachment(Root);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PrototypeBody"));
    Barrel = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PrototypeBarrel"));
    Grip = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PrototypeGrip"));
    for (UStaticMeshComponent* Part : {Body.Get(), Barrel.Get(), Grip.Get()})
    {
        Part->SetupAttachment(Root);
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->SetCastShadow(true);
    }
    Body->SetStaticMesh(Cube.Object);
    Grip->SetStaticMesh(Cube.Object);
    Barrel->SetStaticMesh(Cylinder.Object);
    Barrel->SetRelativeRotation(FRotator(90, 0, 0));
    Muzzle = CreateDefaultSubobject<USceneComponent>(TEXT("Muzzle"));
    Muzzle->SetupAttachment(Root);
    MuzzleLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("MuzzleFlash"));
    MuzzleLight->SetupAttachment(Muzzle);
    MuzzleLight->SetIntensity(0);
    MuzzleLight->SetAttenuationRadius(140);
    MuzzleLight->SetLightColor(FLinearColor(1.f, 0.65f, 0.15f));
    MuzzleLight->SetCastShadows(false);
}

void ASDBWeaponActor::Configure(const USDBWeaponDefinition* Definition)
{
    if (!Definition) return;
    WeaponType = Definition->WeaponType;
    GripOffset = Definition->GripTransform.GetLocation();
    if (Definition->TaserModel)
    {
        Tags.AddUnique(TEXT("SDB.Police.Taser"));
        Body->SetStaticMesh(Definition->TaserModel);
        Barrel->SetVisibility(false);
        Grip->SetVisibility(false);
        Muzzle->SetRelativeLocation(FVector(11.3,0,2.49));
        MuzzleLight->SetLightColor(FLinearColor(.19,.62,1.));
        return;
    }
    const bool bHasMesh = Definition->WeaponMesh != nullptr;
    Mesh->SetSkeletalMeshAsset(bHasMesh ? Definition->WeaponMesh.Get() : nullptr);
    Mesh->SetVisibility(bHasMesh);
    for (UStaticMeshComponent* Part : {Body.Get(), Barrel.Get(), Grip.Get()}) Part->SetVisibility(!bHasMesh);
    const bool bPistol = Definition->WeaponType == ESDBWeaponType::Pistol;
    const bool bShotgun = Definition->WeaponType == ESDBWeaponType::Shotgun;
    const float Length = bPistol ? 22.f : (bShotgun ? 80.f : 62.f);
    Body->SetRelativeLocation(FVector(bPistol ? 6 : 14, 0, 2));
    Body->SetRelativeScale3D(FVector(bPistol ? .18f : .38f, .045f, .07f));
    Barrel->SetRelativeLocation(FVector(Length * .55f, 0, 3));
    Barrel->SetRelativeScale3D(FVector(bShotgun ? .027f : .018f, bShotgun ? .027f : .018f, Length * .006f));
    Grip->SetRelativeLocation(FVector(0, 0, -4));
    Grip->SetRelativeRotation(FRotator(-15, 0, 0));
    Grip->SetRelativeScale3D(FVector(.045f, .04f, .12f));
    if (bHasMesh && Mesh->DoesSocketExist(MuzzleMarker))
    {
        Muzzle->AttachToComponent(Mesh, FAttachmentTransformRules::SnapToTargetNotIncludingScale, MuzzleMarker);
        Muzzle->SetRelativeTransform(FTransform::Identity);
    }
    else
    {
        Muzzle->AttachToComponent(Root, FAttachmentTransformRules::KeepRelativeTransform);
        Muzzle->SetRelativeTransform(FTransform(FVector(Length, 0, 3)));
    }
}

FVector ASDBWeaponActor::GetMuzzleLocation() const { return Muzzle->GetComponentLocation(); }

void ASDBWeaponActor::Drop(const FVector& InheritedVelocity, bool bLootable)
{
    DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
    SetOwner(nullptr);
    SetInstigator(nullptr);
    GetWorldTimerManager().ClearTimer(FlashTimer);
    MuzzleLight->SetIntensity(0);

    FBox ModelBounds(ForceInit);
    if (const USkeletalMesh* Asset = Mesh->GetSkeletalMeshAsset())
        ModelBounds = Asset->GetBounds().GetBox().TransformBy(Mesh->GetRelativeTransform());
    else
        for (const UStaticMeshComponent* Part : {Body.Get(), Barrel.Get(), Grip.Get()})
            ModelBounds += Part->CalcBounds(Part->GetRelativeTransform()).GetBox();

    // A single box lets the complete model fall even when its render mesh has no physics asset.
    const FTransform HeldTransform = GetActorTransform();
    UBoxComponent* Collision = NewObject<UBoxComponent>(this, TEXT("DroppedWeaponCollision"));
    AddInstanceComponent(Collision);
    Collision->InitBoxExtent(ModelBounds.GetExtent().ComponentMax(FVector(2.0)));
    Collision->SetWorldTransform(FTransform(HeldTransform.GetRotation(),
        HeldTransform.TransformPosition(ModelBounds.GetCenter()), HeldTransform.GetScale3D()));
    Collision->SetCollisionObjectType(ECC_PhysicsBody);
    Collision->SetCollisionResponseToAllChannels(ECR_Ignore);
    Collision->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
    Collision->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
    Collision->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
    Collision->SetCanEverAffectNavigation(false);
    Collision->SetLinearDamping(.45f);
    Collision->SetAngularDamping(2.0f);
    Collision->RegisterComponent();
    SetRootComponent(Collision);
    Root->AttachToComponent(Collision, FAttachmentTransformRules::KeepWorldTransform);
    Collision->SetSimulatePhysics(true);
    Collision->SetPhysicsLinearVelocity(InheritedVelocity.GetClampedToMaxSize(800.0));
    Collision->SetPhysicsAngularVelocityInRadians(HeldTransform.GetUnitAxis(EAxis::Y) * 2.0);
    if (bLootable)
        GetWorldTimerManager().SetTimer(PickupTimer, this, &ThisClass::CheckPickup, .15f, true, .6f);
}

void ASDBWeaponActor::CheckPickup()
{
    auto* PC = Cast<ASDBPlayerController>(GetWorld()->GetFirstPlayerController());
    APawn* Pawn = PC ? PC->GetPawn() : nullptr;
    if (!Pawn || PC->IsDefeated() || PC->VehicleDriver->BlocksOnFootActions() || !PC->Weapons) return;
    const FVector Origin = Pawn->GetActorLocation();
    const FVector Item = GetActorLocation();
    if (FVector::DistSquared2D(Origin, Item) > FMath::Square(150.) || FMath::Abs(Origin.Z - Item.Z) > 135.) return;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(AmmoPickup), false, Pawn);
    Query.AddIgnoredActor(this);
    if (GetWorld()->LineTraceTestByChannel(Origin, Item + FVector(0,0,6), ECC_Visibility, Query)) return;
    if (PC->Weapons->Resupply(WeaponType, true))
    {
        GetWorldTimerManager().ClearTimer(PickupTimer);
        Destroy();
    }
}

void ASDBWeaponActor::Flash()
{
    if (GetNetMode() == NM_DedicatedServer) return;
    if (auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>())
    {
        Effects->PlayMuzzleFlash(*Muzzle, WeaponType);
        Effects->PlayGunshot(WeaponType, Muzzle->GetComponentLocation());
        if (WeaponType == ESDBWeaponType::Shotgun && Mesh->DoesSocketExist(EjectionMarker))
        {
            const AActor* Holder = GetAttachParentActor();
            Effects->EjectShotgunShell(Mesh->GetSocketTransform(EjectionMarker), Holder ? Holder->GetVelocity() : FVector::ZeroVector);
        }
    }
    MuzzleLight->SetIntensity(WeaponType == ESDBWeaponType::Pistol ? 900.f : 1500.f);
    GetWorldTimerManager().SetTimer(FlashTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { MuzzleLight->SetIntensity(0); }), .035f, false);
}

void ASDBWeaponActor::Discharge(const USDBWeaponDefinition& Definition, USkeletalMeshComponent& Target)
{
    if (GetNetMode() == NM_DedicatedServer) return;
    if (Definition.DischargeSound)
        UGameplayStatics::PlaySoundAtLocation(this, Definition.DischargeSound, GetMuzzleLocation());
    ShockTarget = &Target;
    PulseStart = GetWorld()->GetTimeSeconds();
    for (int32 I=0; I<2; ++I)
    {
        auto* Wire = NewObject<UStaticMeshComponent>(this);
        Wire->SetMobility(EComponentMobility::Movable);
        Wire->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Wire->SetCanEverAffectNavigation(false);
        Wire->SetCastShadow(false);
        Wire->SetStaticMesh(Barrel->GetStaticMesh());
        Wire->SetMaterial(0, Definition.WireMaterial);
        Wire->RegisterComponent();
        Wires.Add(Wire);
    }
    UpdateWires();
    GetWorldTimerManager().SetTimer(FlashTimer, this, &ThisClass::UpdateWires, .016f, true);
}

void ASDBWeaponActor::UpdateWires()
{
    const double Age = GetWorld()->GetTimeSeconds() - PulseStart;
    if (!ShockTarget.IsValid() || Age > .26)
    {
        GetWorldTimerManager().ClearTimer(FlashTimer);
        MuzzleLight->SetIntensity(0);
        for (UStaticMeshComponent* Wire : Wires) Wire->DestroyComponent();
        Wires.Reset();
        return;
    }
    const double Pulse = FMath::Square(FMath::Cos(Age * 76.));
    MuzzleLight->SetIntensity(340.f * Pulse);
    for (int32 I=0; I<Wires.Num(); ++I)
    {
        const FVector From = GetMuzzleLocation() + GetActorUpVector()*(I ? 1.37 : -1.37);
        const FVector To = ShockTarget->GetSocketLocation(I ? TEXT("spine_04") : TEXT("spine_01"));
        const FVector Delta = To - From;
        const double Width = .0025 + .002 * Pulse;
        Wires[I]->SetWorldTransform(FTransform(FRotationMatrix::MakeFromZ(Delta).ToQuat(),
            (From+To)*.5, FVector(Width,Width,Delta.Size()*.01)));
    }
}
