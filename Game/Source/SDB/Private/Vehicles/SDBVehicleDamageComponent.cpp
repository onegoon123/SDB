#include "Vehicles/SDBVehicleDamageComponent.h"
#include "World/SDBStreetEvents.h"

#include "ChaosVehicleWheel.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "Combat/SDBHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundWave.h"
#include "MaterialShared.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "Particles/ParticleSystem.h"
#include "Particles/ParticleSystemComponent.h"
#include "Player/SDBPlayerController.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "SDBCascadeFunctionLibrary.h"
#include "TimerManager.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Vehicles/SDBVehicleQueryMeshComponent.h"
#include "Weapons/SDBWeaponEffectsSubsystem.h"

namespace
{
TAutoConsoleVariable<int32> TrafficParts(TEXT("sdb.Hanbit.TrafficParts"), 1,
    TEXT("Use lightweight hidden parts and lazy occluders on new Hanbit traffic and patrol cars."));

constexpr float CrashRepeatSeconds = 0.28f;
constexpr float DentedDamage = 12.0f;
constexpr float CrushedDamage = 34.0f;
constexpr float EndRegionStart = 120.0f;
constexpr float MinChainDelay = 0.65f;
constexpr float ChainDelayByDistance = 0.45f;
constexpr float VehicleFullDamageRadius = 175.0f;
constexpr float PuncturedRadiusScale = 0.79f;
constexpr float PuncturedGripScale = 0.30f;
constexpr float PuncturedBrakeScale = 0.55f;
constexpr float PuncturedDragAcceleration = 105.0f; // cm/s² per loaded tire
const FName FrontBody(TEXT("DamageFrontBody"));
const FName FrontGlass(TEXT("DamageFrontGlass"));
const FName FixedGlass(TEXT("SM_All_Trans"));
const FName WindowPaneTag(TEXT("SDB.Vehicle.WindowPane"));

FName CombinedWindowSource(FName Component)
{
    return Component == FrontGlass ? FixedGlass : Component;
}

void FindCloserSurface(UStaticMeshComponent* Mesh, const FVector& Start, const FVector& End,
        const FCollisionQueryParams& Query, FHitResult& Closest)
{
    FHitResult SurfaceHit;
    if (Mesh && FMath::LineBoxIntersection(Mesh->Bounds.GetBox(), Start, End, End - Start) &&
        Mesh->LineTraceComponent(SurfaceHit, Start, End, Query) &&
        (!Closest.bBlockingHit || SurfaceHit.Distance < Closest.Distance))
    {
        // A component-local Chaos cast marks its intersections as overlaps.
        SurfaceHit.bBlockingHit = true;
        Closest = SurfaceHit;
    }
}

struct FBlastVictim
{
    TWeakObjectPtr<APawn> Pawn;
    float Damage;
    FVector LaunchVelocity;
};

FVector BlastDirection(const FVector& Origin, const FVector& Target, const FVector& Fallback)
{
    const FVector Horizontal = (Target - Origin).GetSafeNormal2D();
    return Horizontal.IsNearlyZero() ? Fallback : Horizontal;
}

void PushChassis(USkeletalMeshComponent& Chassis, const FVector& Origin, float HorizontalSpeed, float LiftSpeed)
{
    if (!Chassis.IsSimulatingPhysics()) return;
    const FVector Direction = BlastDirection(Origin, Chassis.GetComponentLocation(), -Chassis.GetForwardVector());
    Chassis.WakeAllRigidBodies();
    Chassis.AddImpulse(Direction * HorizontalSpeed + FVector::UpVector * LiftSpeed, NAME_None, true);
}

ESDBVehicleDamageRegion GetDamageRegion(const FVector& LocalImpact)
{
    if (LocalImpact.X > EndRegionStart) return ESDBVehicleDamageRegion::Front;
    if (LocalImpact.X < -EndRegionStart) return ESDBVehicleDamageRegion::Rear;
    return LocalImpact.Y < 0.0 ? ESDBVehicleDamageRegion::DriverSide : ESDBVehicleDamageRegion::PassengerSide;
}

FVector GetPanelCompressionDirection(ESDBVehicleDamageRegion Region)
{
    // The authored damage meshes pull the ends and sides inward and down (Setup-SedanDamage / Setup-FleetDamage).
    switch (Region)
    {
    case ESDBVehicleDamageRegion::Front: return FVector(-1.0, 0.0, -.25);
    case ESDBVehicleDamageRegion::Rear: return FVector(1.0, 0.0, -.25);
    case ESDBVehicleDamageRegion::DriverSide: return FVector(0.0, 1.0, -.12);
    case ESDBVehicleDamageRegion::PassengerSide: return FVector(0.0, -1.0, -.12);
    default: return FVector::ZeroVector;
    }
}
}

void USDBVehicleDamageComponent::BeginPlay()
{
    Super::BeginPlay();
    Car = Cast<ASDBDrivableVehicle>(GetOwner());
    if (!Car.IsValid()) return;

    TInlineComponentArray<UStaticMeshComponent*> Components(GetOwner());
    for (UStaticMeshComponent* Component : Components) Meshes.Add(Component->GetFName(), Component);
    if (bChainReceiver) return;
    bLeanTrafficParts = TrafficParts.GetValueOnGameThread() != 0 &&
        (GetOwner()->ActorHasTag(TEXT("SDB.Hanbit.TrafficCar")) || GetOwner()->ActorHasTag(TEXT("SDB.Police.Patrol")));

    USDBWeaponEffectsSubsystem::PrepareEffect(WindowBreakEffect);
    USDBWeaponEffectsSubsystem::PrepareEffect(WarningEffect);
    USDBWeaponEffectsSubsystem::PrepareEffect(EngineFlameEffect);
    USDBWeaponEffectsSubsystem::PrepareEffect(ExplosionEffect);
    USDBWeaponEffectsSubsystem::PrepareEffect(WreckEmberEffect);
    USDBWeaponEffectsSubsystem::PrepareEffect(WreckSmokeEffect);

    if (const UStaticMeshComponent* Front = Meshes.FindRef(FrontBody).Get(); Front && Front->GetStaticMesh())
    {
        // Cache the gameplay zone before crash damage swaps the front panel mesh.
        const FTransform PanelToCar = Front->GetComponentTransform().GetRelativeTransform(Car->GetActorTransform());
        const FBox Panel = Front->GetStaticMesh()->GetBoundingBox().TransformBy(PanelToCar);
        const FVector Center = Panel.GetCenter();
        const FVector Size = Panel.GetSize();
        const double Depth = FMath::Clamp(Size.X * .5, 80.0, 165.0);
        const double HalfWidth = Size.Y * .425;
        EngineShotBounds = FBox(
            FVector(Panel.Max.X - Depth, Center.Y - HalfWidth, Panel.Min.Z),
            FVector(Panel.Max.X, Center.Y + HalfWidth, FMath::Lerp(Panel.Min.Z, Panel.Max.Z, .72)));
        // The driving collision proxy can sit slightly outside the render panel.
        EngineShotBounds = EngineShotBounds.ExpandBy(FVector(25.0, 10.0, 15.0));
    }

    USkeletalMeshComponent* Chassis = Car->GetMesh();
    Chassis->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    Chassis->SetAllBodiesNotifyRigidBodyCollision(true);
    Chassis->OnComponentHit.AddDynamic(this, &ThisClass::OnChassisHit);
    Car->SetCanBeDamaged(true);
    Car->OnTakePointDamage.AddDynamic(this, &ThisClass::OnPointDamage);
    AddTireHitComponents();
    AddWindowPanes();
}

void USDBVehicleDamageComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    GetWorld()->GetTimerManager().ClearTimer(EngineFireTimer);
    GetWorld()->GetTimerManager().ClearTimer(ExplosionTimer);
    GetWorld()->GetTimerManager().ClearTimer(WreckEffectsTimer);
    if (ASDBDrivableVehicle* Vehicle = Car.Get())
    {
        Vehicle->GetMesh()->OnComponentHit.RemoveDynamic(this, &ThisClass::OnChassisHit);
        Vehicle->OnTakePointDamage.RemoveDynamic(this, &ThisClass::OnPointDamage);
    }
    if (IsValid(ActiveWarning)) ActiveWarning->DestroyComponent();
    if (IsValid(ActiveEngineFire)) ActiveEngineFire->DestroyComponent();
    for (UNiagaraComponent* Effect : ActiveWreckEffects)
        if (IsValid(Effect)) Effect->DestroyComponent();
    ActiveWreckEffects.Reset();
    for (const auto& Entry : TireHitComponents)
        if (UStaticMeshComponent* HitMesh = Entry.Key.Get()) HitMesh->DestroyComponent();
    TireHitComponents.Reset();
    for (const auto& Entry : WindowComponents)
        if (UStaticMeshComponent* Pane = Entry.Key.Get()) Pane->DestroyComponent();
    WindowComponents.Reset();
    for (const auto& Entry : WindowOccluderComponents)
        if (UStaticMeshComponent* Mesh = Entry.Get()) Mesh->DestroyComponent();
    WindowOccluderComponents.Reset();
    Super::EndPlay(Reason);
}

UStaticMeshComponent* USDBVehicleDamageComponent::NewQueryMesh(FName Name)
{
    if (bLeanTrafficParts) return NewObject<USDBVehicleQueryMeshComponent>(Car.Get(), Name);
    return NewObject<UStaticMeshComponent>(Car.Get(), Name);
}

void USDBVehicleDamageComponent::AddTireHitComponents()
{
    for (const FSDBVehicleDamageVisual& Visual : Visuals)
    {
        UStaticMeshComponent* Wheel = Meshes.FindRef(Visual.MeshComponent).Get();
        if (!Wheel || !Visual.TireHitMesh || !Visual.WreckMesh) continue;

        UStaticMeshComponent* HitMesh = NewQueryMesh();
        HitMesh->SetupAttachment(Wheel);
        HitMesh->SetMobility(EComponentMobility::Movable);
        HitMesh->SetStaticMesh(Visual.TireHitMesh);
        HitMesh->SetHiddenInGame(true);
        HitMesh->SetCanEverAffectNavigation(false);
        HitMesh->SetGenerateOverlapEvents(false);
        HitMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
        HitMesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
        HitMesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        HitMesh->RegisterComponent();
        TireHitComponents.Add(HitMesh, Visual.MeshComponent);
    }
}

void USDBVehicleDamageComponent::ConfigureChainReceiver(const USDBVehicleDamageComponent& Source)
{
    bChainReceiver = true;
    WarningEffect = Source.WarningEffect;
    EngineFlameEffect = Source.EngineFlameEffect;
    EngineSmokeDuration = Source.EngineSmokeDuration;
    ExplosionEffect = Source.ExplosionEffect;
    ExplosionVisualScale = Source.ExplosionVisualScale;
    WreckEmberEffect = Source.WreckEmberEffect;
    WreckSmokeEffect = Source.WreckSmokeEffect;
    WreckEffectsDuration = FMath::Min(Source.WreckEffectsDuration, 14.0f);
    ScorchedPaint = Source.ScorchedPaint;
    BlastRadius = Source.BlastRadius;
    BlastDamage = Source.BlastDamage;
    OccupantBlastDamage = Source.OccupantBlastDamage;
    VehicleChainRadius = Source.VehicleChainRadius;
    VehicleBlastDamage = Source.VehicleBlastDamage;
    EffectOffset = Source.EffectOffset;
}

void USDBVehicleDamageComponent::AddWindowPanes()
{
    if (!HiddenWindowMaterial || CombinedWindowMaterials.IsEmpty()) return;
    for (const FSDBVehicleWindowPane& Entry : WindowPanes)
    {
        if (UStaticMeshComponent* Pane = AddWindowQueryMesh(Entry.ParentComponent, Entry.Mesh, true))
        {
            Pane->ComponentTags.Add(WindowPaneTag);
            WindowComponents.Add(Pane, Entry.ParentComponent);
        }
    }
    // These extra shells ignore every channel. They are only consulted locally
    // after a pane intersection. Keep real panes and tire contacts registered.
    bOccludersPending = bLeanTrafficParts && !WindowOccluders.IsEmpty();
    if (!bOccludersPending) AddWindowOccluders();
}

FBox USDBVehicleDamageComponent::SetPassengerWindowOpen(bool bOpen)
{
    static const FName PassengerGlass(TEXT("PassengerFrontDoorGlass"));
    auto* Glass = Meshes.FindRef(PassengerGlass).Get();
    if (!Glass || !Car.IsValid() || bExploded) return FBox(ForceInit);
    const FTransform ToCar = Glass->GetComponentTransform().GetRelativeTransform(Car->GetActorTransform());
    FBox Opening = Glass->CalcBounds(ToCar).GetBox();
    if (bPassengerWindowOpen == bOpen) return Opening;

    // Leave shattered panes and the damage material mask alone when closing.
    bPassengerWindowOpen = bOpen;
    Glass->SetHiddenInGame(bOpen, false);
    for (const auto& Entry : WindowComponents)
    {
        auto* Pane = Entry.Key.Get();
        if (!Pane || Entry.Value != PassengerGlass) continue;
        Opening = Pane->CalcBounds(Pane->GetComponentTransform().GetRelativeTransform(Car->GetActorTransform())).GetBox();
        if (Pane->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block) continue;
        Pane->SetCollisionEnabled(bOpen ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryOnly);
        Pane->SetHiddenInGame(bOpen || !SeparatedWindowSources.Contains(PassengerGlass));
    }
    return Opening;
}

void USDBVehicleDamageComponent::AddWindowOccluders()
{
    bOccludersPending = false;
    for (const auto& Entry : WindowOccluders)
        if (UStaticMeshComponent* Mesh = AddWindowQueryMesh(Entry.Key, Entry.Value, false))
            WindowOccluderComponents.Add(Mesh);
}

UStaticMeshComponent* USDBVehicleDamageComponent::AddWindowQueryMesh(FName ParentName, UStaticMesh* Mesh,
        bool bBlockVisibility)
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    UStaticMeshComponent* Parent = Meshes.FindRef(ParentName).Get();
    if (!Vehicle || !Parent || !Mesh) return nullptr;

    const FName Name = MakeUniqueObjectName(Vehicle, UStaticMeshComponent::StaticClass(), Mesh->GetFName());
    UStaticMeshComponent* Surface = NewQueryMesh(Name);
    Surface->SetupAttachment(Parent);
    Surface->SetMobility(EComponentMobility::Movable);
    Surface->SetStaticMesh(Mesh);
    Surface->SetHiddenInGame(true);
    Surface->SetCanEverAffectNavigation(false);
    Surface->SetGenerateOverlapEvents(false);
    Surface->SetCollisionObjectType(ECC_Vehicle);
    Surface->SetCollisionResponseToAllChannels(ECR_Ignore);
    if (bBlockVisibility) Surface->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    Surface->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Surface->RegisterComponent();
    return Surface;
}

FHitResult USDBVehicleDamageComponent::TraceWeapon(const UObject* WorldContextObject, FVector Start, FVector End,
        const AActor* IgnoredActor, const AActor* SecondIgnoredActor)
{
    UWorld* World = WorldContextObject ? WorldContextObject->GetWorld() : nullptr;
    FHitResult Hit;
    if (!World) return Hit;

    FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBWeapon), true, IgnoredActor);
    Query.AddIgnoredActor(SecondIgnoredActor);
    Query.bReturnPhysicalMaterial = true;
    if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Query))
        if (const ASDBDrivableVehicle* Vehicle = Cast<ASDBDrivableVehicle>(Hit.GetActor()))
            if (auto* Damage = Vehicle->FindComponentByClass<USDBVehicleDamageComponent>())
                Damage->RefineWindowTrace(Hit, Start, End, Query);
    return Hit;
}

bool USDBVehicleDamageComponent::UsesCustomWeaponImpact(UPrimitiveComponent* HitComponent) const
{
    auto* Mesh = Cast<UStaticMeshComponent>(HitComponent);
    return Mesh && (WindowComponents.Contains(Mesh) || TireHitComponents.Contains(Mesh));
}

void USDBVehicleDamageComponent::GetWeaponDecalPanels(TArray<UStaticMeshComponent*>& OutPanels) const
{
    static const FName BodyPanels[] = {TEXT("SM_Frame"), FrontBody, TEXT("DriverFrontDoor"), TEXT("PassengerFrontDoor")};
    for (FName Name : BodyPanels)
        if (UStaticMeshComponent* Panel = Meshes.FindRef(Name).Get(); Panel && Panel->IsVisible() && !Panel->bHiddenInGame)
            OutPanels.Add(Panel);
}

void USDBVehicleDamageComponent::RefineWindowTrace(FHitResult& Hit, const FVector& Start, const FVector& End,
        FCollisionQueryParams& Query)
{
    const ASDBDrivableVehicle* Vehicle = Car.Get();
    if (!Vehicle || bExploded || (!bOccludersPending && WindowOccluderComponents.IsEmpty())) return;
    const USkeletalMeshComponent* Chassis = Vehicle->GetMesh();
    const bool bProxyHit = Hit.GetComponent() == Chassis;
    if (!bProxyHit && !WindowComponents.Contains(Cast<UStaticMeshComponent>(Hit.GetComponent()))) return;

    // Give real window openings priority over the driving collision proxy. Retain the
    // opaque shell and other world blockers, including when the first pane is already gone.
    FHitResult PaneHit;
    for (const auto& Entry : WindowComponents) FindCloserSurface(Entry.Key.Get(), Start, End, Query, PaneHit);
    if (!PaneHit.bBlockingHit) return;
    if (bOccludersPending) AddWindowOccluders();
    if (WindowOccluderComponents.IsEmpty()) return;
    FHitResult ShellHit;
    for (const auto& Entry : WindowOccluderComponents) FindCloserSurface(Entry.Get(), Start, End, Query, ShellHit);
    if (ShellHit.bBlockingHit && ShellHit.Distance < PaneHit.Distance)
    {
        if (!bProxyHit) Hit = ShellHit;
        return;
    }

    Query.AddIgnoredComponent(Chassis);
    GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Query);
    if (ShellHit.bBlockingHit && (!Hit.bBlockingHit || ShellHit.Distance < Hit.Distance)) Hit = ShellHit;
}

void USDBVehicleDamageComponent::BreakWindowFromInside(const FVector& Start, const FVector& End)
{
    // Only actual shots shatter glass. This local query never changes the external hit.
    if (bExploded || WindowComponents.IsEmpty()) return;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBCabinGlass), true);
    FHitResult PaneHit;
    for (const auto& Entry : WindowComponents)
    {
        UStaticMeshComponent* Pane = Entry.Key.Get();
        if (Pane && Pane->IsQueryCollisionEnabled() && Pane->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block)
            FindCloserSurface(Pane, Start, End, Query, PaneHit);
    }
    if (auto* Pane = Cast<UStaticMeshComponent>(PaneHit.GetComponent()))
        BreakWindow(*Pane, PaneHit.ImpactPoint, (End - Start).GetSafeNormal());
}

void USDBVehicleDamageComponent::BreakWindow(UStaticMeshComponent& Pane, const FVector& Location,
        const FVector& ShotDirection)
{
    if (Pane.GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block) return;
    Pane.SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
    Pane.SetHiddenInGame(true);

    const FName Source = WindowComponents.FindRef(&Pane);
    if (!SeparatedWindowSources.Contains(Source))
    {
        // Keep the original glass and lights until the first hit, then draw the surviving panes individually.
        SeparatedWindowSources.Add(Source);
        for (const auto& Entry : Meshes)
            if (UStaticMeshComponent* Mesh = Entry.Value.Get(); Mesh && CombinedWindowSource(Entry.Key) == Source)
                MaskCombinedWindows(*Mesh);
        for (const auto& Entry : WindowComponents)
            if (UStaticMeshComponent* Other = Entry.Key.Get(); Other && Entry.Value == Source && Other != &Pane)
                Other->SetHiddenInGame(false);
    }

    if (auto* Glass = LoadObject<USoundWave>(nullptr,TEXT("/Game/Street/S_Glass.S_Glass")))
        UGameplayStatics::PlaySoundAtLocation(this, Glass, Location, .72f);
    if (WindowBreakEffect)
        UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, WindowBreakEffect, Location, (-ShotDirection).Rotation(),
            FVector(1.0), true, true, ENCPoolMethod::AutoRelease);
}

void USDBVehicleDamageComponent::MaskCombinedWindows(UStaticMeshComponent& Mesh)
{
    if (!SeparatedWindowSources.Contains(CombinedWindowSource(Mesh.GetFName())) || !Mesh.GetStaticMesh()) return;
    const TArray<FStaticMaterial>& Slots = Mesh.GetStaticMesh()->GetStaticMaterials();
    for (int32 Index = 0; Index < Slots.Num(); ++Index)
        if (CombinedWindowMaterials.Contains(Slots[Index].MaterialInterface)) Mesh.SetMaterial(Index, HiddenWindowMaterial);
}

void USDBVehicleDamageComponent::ClearWindowMask(UStaticMeshComponent& Mesh)
{
    if (!SeparatedWindowSources.Contains(CombinedWindowSource(Mesh.GetFName()))) return;
    for (int32 Index = 0; Index < Mesh.GetNumOverrideMaterials(); ++Index)
        if (Mesh.OverrideMaterials[Index] == HiddenWindowMaterial) Mesh.SetMaterial(Index, nullptr);
}

float USDBVehicleDamageComponent::GetRegionDamage(ESDBVehicleDamageRegion Region) const
{
    const int32 Index = static_cast<int32>(Region);
    return Index < UE_ARRAY_COUNT(RegionDamage) ? RegionDamage[Index] : 0.0f;
}

void USDBVehicleDamageComponent::OnChassisHit(UPrimitiveComponent* Component, AActor* OtherActor,
        UPrimitiveComponent*, FVector NormalImpulse, const FHitResult& Hit)
{
    if (bExploded || !OtherActor || OtherActor == GetOwner() || FMath::Abs(Hit.ImpactNormal.Z) > 0.65 ||
        (OtherActor->IsA<APawn>() && !OtherActor->IsA<ASDBDrivableVehicle>())) return;

    const float Mass = Component->GetMass();
    if (Mass <= 0.0f) return;
    const float DeltaKmh = NormalImpulse.Size() / Mass * 0.036f;
    if (DeltaKmh <= MinimumCrashDeltaKmh) return;

    const double Now = GetWorld()->GetTimeSeconds();
    const TWeakObjectPtr<AActor> OtherKey(OtherActor);
    double* Previous = LastCrashByActor.Find(OtherKey);
    const bool bRepeatedContact = Previous && Now - *Previous < CrashRepeatSeconds;
    for (auto It = LastCrashByActor.CreateIterator(); It; ++It)
        if (!It.Key().IsValid() || Now - It.Value() >= CrashRepeatSeconds) It.RemoveCurrent();
    LastCrashByActor.Add(OtherKey, Now);
    if (bRepeatedContact) return;

    if (DeltaKmh >= 28.f)
    {
        UStaticMeshComponent* Nearest = nullptr;
        double Best = TNumericLimits<double>::Max();
        for (const auto& Entry : WindowComponents)
        {
            auto* Pane = Entry.Key.Get();
            if (!Pane || Pane->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block) continue;
            const double Dist = FVector::DistSquared(Pane->Bounds.Origin, Hit.ImpactPoint);
            if (Dist < Best) { Best = Dist; Nearest = Pane; }
        }
        if (Nearest) BreakWindow(*Nearest, Nearest->Bounds.Origin, Hit.ImpactNormal);
    }
    if (auto* Damaged=Car.Get())
    {
        if (auto* Events=USDBStreetEvents::Find(*Damaged)) Events->Crash(*Damaged,DeltaKmh);
        // A corner impact also creases the adjoining panel without applying
        // engine damage twice. Repair uses the existing original-panel cache.
        const FVector Local=Damaged->GetActorTransform().InverseTransformPosition(Hit.ImpactPoint);
        if (DeltaKmh>29.f && FMath::Abs(Local.Y)>49. && FMath::Abs(Local.X)>EndRegionStart)
        {
            const auto Side=Local.Y<0. ? ESDBVehicleDamageRegion::DriverSide : ESDBVehicleDamageRegion::PassengerSide;
            RegionDamage[int32(Side)]+=FMath::Min(40.f,(DeltaKmh-10.f)*.72f);
            RefreshVisual(Side);
        }
    }
    AddDamage((DeltaKmh - MinimumCrashDeltaKmh) * CrashDamagePerKmh, Hit.ImpactPoint, ExplosionDelay);
}

void USDBVehicleDamageComponent::OnPointDamage(AActor*, float Damage, AController*, FVector HitLocation,
        UPrimitiveComponent* HitComponent, FName, FVector ShotDirection, const UDamageType*, AActor*)
{
    if (bExploded || !FMath::IsFinite(Damage) || Damage <= 0.0f) return;

    if (UStaticMeshComponent* HitMesh = Cast<UStaticMeshComponent>(HitComponent))
    {
        if (WindowComponents.Contains(HitMesh))
        {
            BreakWindow(*HitMesh, HitLocation, ShotDirection);
            return;
        }
        if (const FName* WheelName = TireHitComponents.Find(HitMesh))
        {
            const FSDBVehicleDamageVisual* Visual = Visuals.FindByPredicate(
                [WheelName](const FSDBVehicleDamageVisual& Entry) { return Entry.MeshComponent == *WheelName; });
            if (Visual) PunctureTire(*HitMesh, *Visual);
            return;
        }
    }
    const ASDBDrivableVehicle* Vehicle = Car.Get();
    if (Vehicle && EngineShotBounds.IsValid &&
        EngineShotBounds.IsInsideOrOn(Vehicle->GetActorTransform().InverseTransformPosition(HitLocation)))
        AddDriveDamage(Damage * GetEngineShotDamageMultiplier(), ExplosionDelay);
}

void USDBVehicleDamageComponent::PunctureTire(const UStaticMeshComponent& HitMesh, const FSDBVehicleDamageVisual& Visual)
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    UStaticMeshComponent* Wheel = Cast<UStaticMeshComponent>(HitMesh.GetAttachParent());
    if (!Vehicle || !Wheel) return;

    UChaosWheeledVehicleMovementComponent* Movement =
        Cast<UChaosWheeledVehicleMovementComponent>(Vehicle->GetVehicleMovementComponent());
    if (!Movement) return;

    const FName Bone = Wheel->GetAttachSocketName();
    const int32 Index = Movement->WheelSetups.IndexOfByPredicate(
        [Bone](const FChaosWheelSetup& Setup) { return Setup.BoneName == Bone; });
    if (!Movement->Wheels.IsValidIndex(Index) || PuncturedWheels.Contains(Index)) return;

    const UChaosVehicleWheel* Settings = Movement->Wheels[Index];
    if (!Settings) return;
    PuncturedWheels.Add(Index);
    OriginalPanels.FindOrAdd(Wheel->GetFName(), Wheel->GetStaticMesh());
    Wheel->SetStaticMesh(Visual.WreckMesh);
    Movement->SetWheelRadius(Index, Settings->WheelRadius * PuncturedRadiusScale);
    Movement->SetWheelFrictionMultiplier(Index, Settings->FrictionForceMultiplier * PuncturedGripScale);
    Movement->SetWheelSlipGraphMultiplier(Index, PuncturedGripScale);
    Movement->SetWheelMaxBrakeTorque(Index, Settings->MaxBrakeTorque * PuncturedBrakeScale);
    Vehicle->GetMesh()->WakeAllRigidBodies();
}

bool USDBVehicleDamageComponent::Repair()
{
    if (!Car.IsValid() || bDriveDisabled || bEngineBurning || bExploded || bChainReceiver ||
        (TotalDamage <= 0.f && PuncturedWheels.IsEmpty() && SeparatedWindowSources.IsEmpty())) return false;

    auto* Movement = Cast<UChaosWheeledVehicleMovementComponent>(Car->GetVehicleMovementComponent());
    for (int32 I : PuncturedWheels)
        if (!Movement || !Movement->Wheels.IsValidIndex(I) || !Movement->Wheels[I]) return false;
    for (int32 I : PuncturedWheels)
    {
        const UChaosVehicleWheel* Wheel = Movement->Wheels[I];
        Movement->SetWheelRadius(I, Wheel->WheelRadius);
        Movement->SetWheelFrictionMultiplier(I, Wheel->FrictionForceMultiplier);
        Movement->SetWheelSlipGraphMultiplier(I, 1.f);
        Movement->SetWheelMaxBrakeTorque(I, Wheel->MaxBrakeTorque);
    }
    PuncturedWheels.Reset();
    for (const auto& Item : Meshes)
        if (auto* Mesh = Item.Value.Get())
        {
            ClearWindowMask(*Mesh);
            if (auto* Original = OriginalPanels.FindRef(Item.Key).Get()) Mesh->SetStaticMesh(Original);
        }
    OriginalPanels.Reset();
    SeparatedWindowSources.Reset();
    for (const auto& Entry : WindowComponents)
        if (auto* Pane = Entry.Key.Get())
        {
            Pane->SetHiddenInGame(true);
            Pane->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
            const bool Open = bPassengerWindowOpen && Entry.Value == TEXT("PassengerFrontDoorGlass");
            Pane->SetCollisionEnabled(Open ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryOnly);
        }
    FMemory::Memzero(RegionDamage);
    TotalDamage = 0.f;
    return true;
}

void USDBVehicleDamageComponent::ApplyPuncturedTireDrag()
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    if (PuncturedWheels.IsEmpty() || bExploded || !Vehicle) return;

    const auto* Movement = Cast<UChaosWheeledVehicleMovementComponent>(Vehicle->GetVehicleMovementComponent());
    USkeletalMeshComponent* Chassis = Vehicle->GetMesh();
    if (!Movement || !Chassis->IsSimulatingPhysics()) return;

    const FVector Forward = Vehicle->GetActorForwardVector();
    const float Mass = Chassis->GetMass();
    for (int32 Index : PuncturedWheels)
    {
        if (Index >= Movement->GetNumWheels()) continue;
        const FWheelStatus& Status = Movement->GetWheelState(Index);
        if (!Status.bInContact) continue;
        const double Speed = FVector::DotProduct(Chassis->GetPhysicsLinearVelocityAtPoint(Status.ContactPoint), Forward);
        const double Drag = -FMath::Clamp(Speed / 750.0, -1.0, 1.0) * PuncturedDragAcceleration;
        Chassis->AddForceAtLocation(Forward * Drag * Mass, Status.ContactPoint);
    }
}

void USDBVehicleDamageComponent::AddDamage(float Damage, const FVector& WorldImpact, float FuseDelay)
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    if (!Vehicle || bExploded || !FMath::IsFinite(Damage) || Damage <= 0.0f) return;

    const ESDBVehicleDamageRegion Region = GetDamageRegion(Vehicle->GetActorTransform().InverseTransformPosition(WorldImpact));
    RegionDamage[static_cast<int32>(Region)] += Damage;
    RefreshVisual(Region);
    AddDriveDamage(Damage, FuseDelay);
}

void USDBVehicleDamageComponent::AddDriveDamage(float Damage, float FuseDelay)
{
    if (bDriveDisabled || !FMath::IsFinite(Damage) || Damage <= 0.f) return;
    TotalDamage += Damage;
    if (TotalDamage >= DisableDriveDamage) ArmExplosion(FuseDelay);
}

void USDBVehicleDamageComponent::ArmExplosion(float Delay)
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    if (!Vehicle || bDriveDisabled) return;
    bDriveDisabled = true;
    Vehicle->CutDrivePower();
    if (WarningEffect)
    {
        ActiveWarning = UNiagaraFunctionLibrary::SpawnSystemAttached(WarningEffect, Vehicle->GetMesh(), NAME_None,
            EffectOffset, FRotator::ZeroRotator, FVector(0.65), EAttachLocation::KeepRelativeOffset, true,
            ENCPoolMethod::None);
    }
    const float Fuse = FMath::Max(0.1f, Delay);
    FTimerManager& Timers = GetWorld()->GetTimerManager();
    Timers.SetTimer(EngineFireTimer, this, &ThisClass::IgniteEngine, FMath::Clamp(EngineSmokeDuration, 0.05f, Fuse * 0.5f));
    Timers.SetTimer(ExplosionTimer, this, &ThisClass::Explode, Fuse);
}

void USDBVehicleDamageComponent::IgniteEngine()
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    if (!Vehicle || bExploded) return;

    bEngineBurning = true;
    if (EngineFlameEffect)
    {
        const FVector FireOffset = EffectOffset + FVector(-15.0, 0.0, 3.0);
        ActiveEngineFire = FSDBCascadeFunctionLibrary::SpawnEmitterAttached(EngineFlameEffect, Vehicle->GetMesh(), NAME_None,
            FireOffset, FRotator::ZeroRotator, FVector(0.85), EAttachLocation::KeepRelativeOffset);
    }
}

void USDBVehicleDamageComponent::RefreshVisual(ESDBVehicleDamageRegion Region)
{
    const float Damage = GetRegionDamage(Region);
    auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>();
    for (const FSDBVehicleDamageVisual& Visual : Visuals)
    {
        if (Visual.Region != Region) continue;
        UStaticMeshComponent* Mesh = Meshes.FindRef(Visual.MeshComponent).Get();
        if (!Mesh) continue;
        UStaticMesh* Replacement = Damage >= CrushedDamage ? Visual.CrushedMesh.Get()
            : Damage >= DentedDamage ? Visual.DentedMesh.Get() : nullptr;
        if (Replacement && Mesh->GetStaticMesh() != Replacement)
        {
            ClearWindowMask(*Mesh);
            OriginalPanels.FindOrAdd(Mesh->GetFName(), Mesh->GetStaticMesh());
            Mesh->SetStaticMesh(Replacement);
            MaskCombinedWindows(*Mesh);
            if (Effects) Effects->ReprojectVehicleDecals(*Mesh, GetPanelCompressionDirection(Visual.Region));
        }
    }
}

void USDBVehicleDamageComponent::Explode()
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    if (!Vehicle || bExploded) return;
    TRACE_CPUPROFILER_EVENT_SCOPE(SDB_VehicleExplosion);
    bExploded = true;
    bEngineBurning = false;
    ExplosionWorldTime = GetWorld()->GetTimeSeconds();
    for (const auto& Entry : TireHitComponents)
        if (UStaticMeshComponent* HitMesh = Entry.Key.Get()) HitMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    for (const auto& Entry : WindowComponents)
    {
        if (UStaticMeshComponent* Pane = Entry.Key.Get())
        {
            Pane->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Pane->SetHiddenInGame(true);
        }
    }

    if (IsValid(ActiveWarning)) ActiveWarning->DestroyComponent();
    ActiveWarning = nullptr;
    if (IsValid(ActiveEngineFire)) ActiveEngineFire->DestroyComponent();
    ActiveEngineFire = nullptr;
    ApplyWreckAppearance();

    USkeletalMeshComponent& Chassis = *Vehicle->GetMesh();
    const FVector Origin = Chassis.GetComponentTransform().TransformPosition(EffectOffset);
    if (ExplosionEffect)
        UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, ExplosionEffect, Origin, FRotator::ZeroRotator,
            FVector(ExplosionVisualScale), true, true);
    if (auto* Player = Cast<ASDBPlayerController>(UGameplayStatics::GetPlayerController(this, 0)))
        Player->PlayVehicleExplosionFeedback(Origin, BlastRadius);
    StartWreckEffects(Chassis);
    PushChassis(Chassis, Origin, 205.0f, 125.0f);
    ApplyBlastDamage(Origin);
}

void USDBVehicleDamageComponent::ApplyWreckAppearance()
{
    TRACE_CPUPROFILER_EVENT_SCOPE(SDB_ApplyWreckAppearance);
    auto* Effects = GetWorld()->GetSubsystem<USDBWeaponEffectsSubsystem>();
    for (const FSDBVehicleDamageVisual& Visual : Visuals)
    {
        if (UStaticMeshComponent* Mesh = Meshes.FindRef(Visual.MeshComponent).Get())
        {
            ClearWindowMask(*Mesh);
            if (Visual.WreckMesh && Mesh->SetStaticMesh(Visual.WreckMesh) && Effects)
                Effects->ReprojectVehicleDecals(*Mesh, GetPanelCompressionDirection(Visual.Region));
            if (ScorchedPaint)
                for (int32 Slot : Visual.ScorchMaterialSlots) Mesh->SetMaterial(Slot, ScorchedPaint);
            MaskCombinedWindows(*Mesh);
        }
    }
    if (!ScorchedPaint) return;

    TMap<UMaterialInterface*, UMaterialInstanceDynamic*> ScorchedGlass;
    for (const auto& Entry : Meshes)
    {
        UStaticMeshComponent* Mesh = Entry.Value.Get();
        if (!Mesh || !Mesh->GetStaticMesh() || Mesh->IsEditorOnly() || Mesh->bHiddenInGame) continue;
        for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
        {
            UMaterialInterface* Material = Mesh->GetMaterial(Slot);
            if (HiddenWindowMaterial && Material == HiddenWindowMaterial) continue;
            if (!Material || !IsTranslucentBlendMode(*Material))
            {
                Mesh->SetMaterial(Slot, ScorchedPaint);
                continue;
            }

            // Reuse the original glass shader to retain its fracture textures and transparency.
            UMaterialInstanceDynamic*& Glass = ScorchedGlass.FindOrAdd(Material);
            if (!Glass)
            {
                Glass = UMaterialInstanceDynamic::Create(Material, this);
                const FLinearColor Soot(0.014f, 0.013f, 0.012f);
                Glass->SetVectorParameterValue(TEXT("Color"), Soot);
                Glass->SetVectorParameterValue(TEXT("Tint"), Soot);
                Glass->SetVectorParameterValue(TEXT("Tint Facing"), Soot);
                Glass->SetVectorParameterValue(TEXT("Tint Edge"), FLinearColor(0.04f, 0.037f, 0.034f));
                Glass->SetScalarParameterValue(TEXT("Opacity Facing"), 0.88f);
                Glass->SetScalarParameterValue(TEXT("Roughness"), 0.34f);
            }
            Mesh->SetMaterial(Slot, Glass);
        }
    }
}

void USDBVehicleDamageComponent::StartWreckEffects(USkeletalMeshComponent& Chassis)
{
    if (WreckEffectsDuration <= 0.0f) return;

    const auto Spawn = [this, &Chassis](UNiagaraSystem* System, const FVector& Offset, float Scale)
    {
        if (!System) return;
        if (UNiagaraComponent* Effect = UNiagaraFunctionLibrary::SpawnSystemAttached(System, &Chassis, NAME_None,
                EffectOffset + Offset, FRotator::ZeroRotator, FVector(Scale), EAttachLocation::KeepRelativeOffset,
                true, ENCPoolMethod::None, true, false))
            ActiveWreckEffects.Add(Effect);
    };
    Spawn(WreckEmberEffect, FVector(0, 10, -10), 0.8f);
    Spawn(WreckSmokeEffect, FVector(-28, 12, 34), 0.9f);
    if (!ActiveWreckEffects.IsEmpty())
        GetWorld()->GetTimerManager().SetTimer(WreckEffectsTimer, this, &ThisClass::StopWreckEffects, WreckEffectsDuration);
}

void USDBVehicleDamageComponent::StopWreckEffects()
{
    for (UNiagaraComponent* Effect : ActiveWreckEffects)
        if (IsValid(Effect)) Effect->Deactivate();
    ActiveWreckEffects.Reset();
}

void USDBVehicleDamageComponent::ApplyBlastDamage(const FVector& Origin)
{
    ASDBDrivableVehicle* Vehicle = Car.Get();
    if (!Vehicle) return;
    TArray<AActor*> Occupants;
    Vehicle->GetAttachedActors(Occupants);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(VehicleBlast), false, Vehicle);
    Query.AddIgnoredActors(Occupants);
    const auto IsExposed = [this, &Origin, &Query](const AActor& Target, const FVector& TargetPosition)
    {
        FHitResult Hit;
        return !GetWorld()->LineTraceSingleByChannel(Hit, Origin, TargetPosition, ECC_Visibility, Query)
            || Hit.GetActor() == &Target;
    };

    // Snapshot targets before damage can detach riders or invoke death callbacks.
    TArray<FBlastVictim> Targets;
    for (TActorIterator<APawn> It(GetWorld()); It; ++It)
    {
        APawn* Pawn = *It;
        const USDBHealthComponent* Health = Pawn->FindComponentByClass<USDBHealthComponent>();
        if (!Health || !Health->IsAlive()) continue;
        if (Occupants.Contains(Pawn))
        {
            Targets.Add({Pawn, OccupantBlastDamage, FVector::ZeroVector});
            continue;
        }
        const FVector Target = Pawn->GetActorLocation();
        const float Distance = FVector::Dist(Origin, Target);
        if (Distance >= BlastRadius) continue;
        if (!IsExposed(*Pawn, Target)) continue;
        const float Strength = 1.0f - Distance / BlastRadius;
        const FVector Direction = BlastDirection(Origin, Target, Vehicle->GetActorForwardVector());
        const FVector Velocity = Direction * FMath::Lerp(110.0f, 750.0f, Strength)
            + FVector::UpVector * FMath::Lerp(65.0f, 320.0f, Strength);
        Targets.Add({Pawn, BlastDamage * Strength, Velocity});
    }
    for (const FBlastVictim& Target : Targets)
    {
        APawn* Pawn = Target.Pawn.Get();
        if (!Pawn) continue;
        if (Target.LaunchVelocity.IsNearlyZero())
            UGameplayStatics::ApplyDamage(Pawn, Target.Damage, nullptr, Vehicle, nullptr);
        else
            USDBVehicleImpactRecoveryComponent::ApplyBlast(*Pawn, *Vehicle, Target.Damage, Target.LaunchVelocity);
    }

    for (TActorIterator<ASDBDrivableVehicle> It(GetWorld()); It; ++It)
    {
        ASDBDrivableVehicle* Target = *It;
        if (Target == Vehicle) continue;
        USkeletalMeshComponent& Chassis = *Target->GetMesh();
        const FVector TargetPosition = Chassis.Bounds.Origin;
        const float Distance = FVector::Dist(Origin, TargetPosition);
        if (Distance >= VehicleChainRadius || !IsExposed(*Target, TargetPosition)) continue;
        const float InnerRadius = FMath::Min(VehicleFullDamageRadius, VehicleChainRadius * 0.5f);
        const float Strength = FMath::Clamp((VehicleChainRadius - Distance) / (VehicleChainRadius - InnerRadius), 0.0f, 1.0f);
        const float Damage = VehicleBlastDamage * Strength;
        if (Damage <= 0.0f) continue;

        const float ImpulseStrength = FMath::Sqrt(Strength);
        PushChassis(Chassis, Origin, 620.0f * ImpulseStrength, 365.0f * ImpulseStrength);
        const float Delay = MinChainDelay + ChainDelayByDistance * Distance / VehicleChainRadius;
        const FVector Impact = Chassis.Bounds.GetBox().GetClosestPointTo(Origin);
        Target->GetOrCreateChainDamage(*this).AddDamage(Damage, Impact, Delay);
    }
}
