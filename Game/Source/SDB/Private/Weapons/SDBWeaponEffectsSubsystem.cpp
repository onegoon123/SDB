#include "Weapons/SDBWeaponEffectsSubsystem.h"

#include "Chaos/TriangleMeshImplicitObject.h"
#include "Components/DecalComponent.h"
#include "Components/StaticMeshComponent.h"
#include "ConvexVolume.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "Particles/ParticleSystem.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/BodySetup.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "SDBCascadeFunctionLibrary.h"
#include "SceneView.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDamageComponent.h"

#include <initializer_list>

namespace
{
constexpr int32 MaxTracers = 32;
constexpr int32 MaxBulletHoles = 256;
constexpr double MinOffscreenEvictionAge = 45.0;
constexpr float BulletHoleScreenFadeSize = .0035f;
constexpr double MergeDistanceSquared = 1.5 * 1.5;
constexpr double VehiclePanelSearchRadius = 105.0;
const FName TracerIntensity(TEXT("Intensity"));
const FName ImpactDecalEmitter(TEXT("LightDecal"));

USoundBase* FindWeaponCue(const TCHAR* Folder, const TCHAR* Prefix, const TCHAR* Section, const TCHAR* Name)
{
    const FString Path = FString::Printf(TEXT("/Game/Audio/FreeWeaponSFX/Cue/%s/%s/sfx_wpn_%s_%s_Cue"),
        Folder, Section, Prefix, Name);
    return ConstructorHelpers::FObjectFinder<USoundBase>(*Path).Object;
}

FSDBWeaponSounds LoadWeaponSounds(const TCHAR* Folder, const TCHAR* Prefix,
    std::initializer_list<TPair<float, const TCHAR*>> ReloadSounds)
{
    FSDBWeaponSounds Sounds;
    for (int32 Variant = 1; Variant <= 3; ++Variant)
    {
        if (USoundBase* Sound = FindWeaponCue(Folder, Prefix, TEXT("Gunshots"),
            *FString::Printf(TEXT("gunshot_%02d"), Variant)))
            Sounds.Shots.Add(Sound);
    }
    for (const auto& [Progress, Name] : ReloadSounds)
    {
        if (USoundBase* Sound = FindWeaponCue(Folder, Prefix, TEXT("Reload"), Name))
        {
            FSDBReloadSound& Beat = Sounds.Reload.AddDefaulted_GetRef();
            Beat.Progress = Progress;
            Beat.Sound = Sound;
        }
    }
    return Sounds;
}

struct FPanelHit
{
    FVector Point = FVector::ZeroVector;
    FVector Normal = FVector::ZeroVector;
    double Fraction = 1.0;
};

bool TraceVehiclePanel(UStaticMeshComponent& Panel, const FVector& Start, const FVector& End, FPanelHit& Closest)
{
    if (!FMath::LineBoxIntersection(Panel.Bounds.GetBox(), Start, End, End - Start)) return false;
    const UBodySetup* Body = Panel.GetBodySetup();
    if (!Body || Body->TriMeshGeometries.IsEmpty()) return false;

    // The render panels have NoCollision. Their cooked triangles can still be queried directly.
    const FTransform& Transform = Panel.GetComponentTransform();
    const FVector LocalStart = Transform.InverseTransformPosition(Start);
    const FVector LocalRay = Transform.InverseTransformPosition(End) - LocalStart;
    const double Length = LocalRay.Size();
    if (Length <= UE_SMALL_NUMBER) return false;
    const FVector Direction = LocalRay / Length;
    const FVector InverseScale = FTransform::GetSafeScaleReciprocal(Transform.GetScale3D());
    bool bFound = false;
    for (const auto& Triangles : Body->TriMeshGeometries)
    {
        Chaos::FReal Time;
        Chaos::FVec3 Position, Normal;
        int32 FaceIndex;
        if (Triangles && Triangles->Raycast(LocalStart, Direction, Length, 0.0, Time, Position, Normal, FaceIndex) &&
            Time > UE_SMALL_NUMBER && Time < Length * Closest.Fraction)
        {
            Closest.Point = Transform.TransformPosition(Position);
            Closest.Normal = Transform.TransformVectorNoScale(Normal * InverseScale).GetSafeNormal();
            if (FVector::DotProduct(Closest.Normal, End - Start) > 0.0) Closest.Normal *= -1.0;
            Closest.Fraction = Time / Length;
            bFound = true;
        }
    }
    return bFound;
}

bool FindNearbyPanelSurface(UStaticMeshComponent& Panel, const FVector& Point, const FVector& Normal, FPanelHit& Hit)
{
    const UBodySetup* Body = Panel.GetBodySetup();
    if (!Body || Body->TriMeshGeometries.IsEmpty()) return false;
    const FTransform& Transform = Panel.GetComponentTransform();
    const FVector Origin = Transform.InverseTransformPosition(Point);
    const FVector Extent = FTransform::GetSafeScaleReciprocal(Transform.GetScale3D()).GetAbs() * VehiclePanelSearchRadius;
    const Chaos::FAABB3 Bounds(Origin - Extent, Origin + Extent);
    double BestScore = FMath::Square(VehiclePanelSearchRadius);
    for (const auto& Triangles : Body->TriMeshGeometries)
    {
        if (!Triangles) continue;
        Triangles->VisitTriangles(Bounds, Chaos::FRigidTransform3::Identity,
            [&](const Chaos::FTriangle& Triangle, int32, int32, int32, int32)
            {
                const FVector A = Transform.TransformPosition(Triangle[0]);
                const FVector B = Transform.TransformPosition(Triangle[1]);
                const FVector C = Transform.TransformPosition(Triangle[2]);
                const FVector FaceNormal = FVector::CrossProduct(B - A, C - A).GetSafeNormal();
                const double Alignment = FVector::DotProduct(FaceNormal, Normal);
                if (FMath::Abs(Alignment) < .25) return;
                const FVector Nearest = FMath::ClosestPointOnTriangleToPoint(Point, A, B, C);
                const FVector Delta = Nearest - Point;
                // Prefer moving into the dent over sliding to a neighbouring face along the panel.
                const FVector Lateral = Delta - Normal * FVector::DotProduct(Delta, Normal);
                const double Score = Delta.SizeSquared() + 3.0 * Lateral.SizeSquared();
                if (Score < BestScore)
                {
                    BestScore = Score;
                    Hit.Point = Nearest;
                    Hit.Normal = Alignment > 0.0 ? FaceNormal : -FaceNormal;
                }
            });
    }
    return !Hit.Normal.IsNearlyZero();
}
}

USDBWeaponEffectsSubsystem::USDBWeaponEffectsSubsystem()
{
    static ConstructorHelpers::FObjectFinder<UNiagaraSystem> Flash(
        TEXT("/Game/VFX/NiagaraExamples/FX_Weapons/MuzzleFlashes/NS_MuzzleFlash"));
    static ConstructorHelpers::FObjectFinder<UNiagaraSystem> Concrete(TEXT("/Game/Weapons/Shared/Effects/NS_SDBImpact_Concrete"));
    static ConstructorHelpers::FObjectFinder<UNiagaraSystem> Metal(TEXT("/Game/Weapons/Shared/Effects/NS_SDBImpact_Metal"));
    static ConstructorHelpers::FObjectFinder<UNiagaraSystem> Wood(TEXT("/Game/Weapons/Shared/Effects/NS_SDBImpact_Wood"));
    static ConstructorHelpers::FObjectFinder<UNiagaraSystem> Glass(TEXT("/Game/Weapons/Shared/Effects/NS_SDBImpact_Glass"));
    static ConstructorHelpers::FObjectFinder<UParticleSystem> Blood(
        TEXT("/Game/VFX/Realistic_Starter_VFX_Pack_Vol2/Particles/Blood/P_Blood_Splat_Cone"));
    static ConstructorHelpers::FObjectFinder<UMaterialInterface> Hole(TEXT("/Game/Weapons/Shared/Effects/MI_SDBBulletHole"));
    static ConstructorHelpers::FObjectFinder<UMaterialInterface> GlassMark(TEXT("/Game/VFX/NiagaraExamples/Materials/MI_BulletHole_Glass"));
    static ConstructorHelpers::FObjectFinder<UMaterialInterface> Streak(TEXT("/Game/Weapons/Shared/Effects/M_SDBTracer"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Shell(TEXT("/Game/Weapons/Shotgun/Meshes/SM_SDB_Model12SpentShell"));
    MuzzleFlash = Flash.Object;
    ConcreteImpact = Concrete.Object;
    MetalImpact = Metal.Object;
    WoodImpact = Wood.Object;
    GlassImpact = Glass.Object;
    FleshImpact = Blood.Object;
    BulletHole = Hole.Object;
    GlassHole = GlassMark.Object;
    TracerMaterial = Streak.Object;
    TracerMesh = Sphere.Object;
    ShotgunShellMesh = Shell.Object;

    // Reload cues follow the explicit animation clock used by the overlay.
    WeaponSounds.Add(ESDBWeaponType::Pistol, LoadWeaponSounds(TEXT("Handgun"), TEXT("hgn"), {
        {.11f, TEXT("reload_02_magOut")}, {.29f, TEXT("reload_03_magDraw")},
        {.51f, TEXT("reload_04_magIn")}, {.76f, TEXT("reload_05_charge")}
    }));
    WeaponSounds.Add(ESDBWeaponType::Rifle, LoadWeaponSounds(TEXT("AssaultRifle"), TEXT("ar"), {
        {.20f, TEXT("reload_01_magOut")}, {.32f, TEXT("reload_02_magDraw")},
        {.48f, TEXT("reload_03_magIn")}, {.72f, TEXT("reload_04_charge")}
    }));
    // Shotgun shares the rifle animation, so only use the handling sounds.
    WeaponSounds.Add(ESDBWeaponType::Shotgun, LoadWeaponSounds(TEXT("Shotgun"), TEXT("sgn"), {
        {.62f, TEXT("reload_02_pumpBack")}, {.76f, TEXT("reload_05_pumpForward")}
    }));
    for (int32 Variant = 1; Variant <= 3; ++Variant)
    {
        const FString Path = FString::Printf(TEXT("/Game/Weapons/Shared/Audio/SW_SDBBulletMetal_%02d"), Variant);
        if (USoundBase* Sound = ConstructorHelpers::FObjectFinder<USoundBase>(*Path).Object)
            MetalImpactSounds.Add(Sound);
    }
    static ConstructorHelpers::FObjectFinder<USoundBase> DryFire(TEXT("/Game/Weapons/Shared/Audio/SW_SDBDryFire"));
    DryFireSound = DryFire.Object;

    GunshotAttenuation = CreateDefaultSubobject<USoundAttenuation>(TEXT("GunshotAttenuation"));
    GunshotAttenuation->Attenuation.AttenuationShapeExtents = FVector(350.f, 0.f, 0.f);
    GunshotAttenuation->Attenuation.FalloffDistance = 6500.f;
    CloseSoundAttenuation = CreateDefaultSubobject<USoundAttenuation>(TEXT("HandlingAndImpactAttenuation"));
    CloseSoundAttenuation->Attenuation.AttenuationShapeExtents = FVector(250.f, 0.f, 0.f);
    CloseSoundAttenuation->Attenuation.FalloffDistance = 2200.f;
    SoundRandom.GenerateNewSeed();
}

void USDBWeaponEffectsSubsystem::PrepareEffect(UFXSystemAsset* Effect)
{
    if (!Effect || !FApp::CanEverRender()) return;
    TRACE_CPUPROFILER_EVENT_SCOPE(SDB_PrepareCombatEffect);

#if WITH_EDITORONLY_DATA
    // PIE can defer Niagara graph compilation until the first activation.
    if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Effect))
    {
        System->EnsureFullyLoaded();
        if (System->NeedsRequestCompile()) System->RequestCompile(false);
    }
#endif

    Effect->PrecacheAssetPSOs();
}

void USDBWeaponEffectsSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);

    PrepareEffect(MuzzleFlash);
    PrepareEffect(ConcreteImpact);
    PrepareEffect(MetalImpact);
    PrepareEffect(WoodImpact);
    PrepareEffect(GlassImpact);
    PrepareEffect(FleshImpact);
}

void USDBWeaponEffectsSubsystem::PlayGunshot(ESDBWeaponType WeaponType, const FVector& Location)
{
    // Gameplay hearing is independent of playback and available audio assets.
    OnGunshotNoise.Broadcast(Location);
    const FSDBWeaponSounds* Sounds = WeaponSounds.Find(WeaponType);
    if (!Sounds || Sounds->Shots.IsEmpty()) return;
    USoundBase* Sound = Sounds->Shots[SoundRandom.RandHelper(Sounds->Shots.Num())];
    UGameplayStatics::PlaySoundAtLocation(this, Sound, Location, .78f,
        SoundRandom.FRandRange(.97f, 1.03f), 0.f, GunshotAttenuation);
}

void USDBWeaponEffectsSubsystem::PlayDryFire(const FVector& Location) const
{
    if (DryFireSound)
        UGameplayStatics::PlaySoundAtLocation(this, DryFireSound, Location, .52f, 1.f, 0.f, CloseSoundAttenuation);
}

void USDBWeaponEffectsSubsystem::EjectShotgunShell(const FTransform& Port, const FVector& HolderVelocity)
{
    if (!ShotgunShellMesh) return;
    FActorSpawnParameters Spawn;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    Spawn.ObjectFlags |= RF_Transient;
    AStaticMeshActor* Shell = GetWorld()->SpawnActor<AStaticMeshActor>(Port.GetLocation(), Port.Rotator(), Spawn);
    if (!Shell) return;

    UStaticMeshComponent* ShellVisual = Shell->GetStaticMeshComponent();
    ShellVisual->SetMobility(EComponentMobility::Movable);
    ShellVisual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ShellVisual->SetStaticMesh(ShotgunShellMesh);
    ShellVisual->SetGenerateOverlapEvents(false);
    ShellVisual->SetCanEverAffectNavigation(false);
    ShellVisual->SetReceivesDecals(false);
    ShellVisual->SetCollisionObjectType(ECC_PhysicsBody);
    ShellVisual->SetCollisionResponseToAllChannels(ECR_Ignore);
    ShellVisual->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
    ShellVisual->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
    ShellVisual->SetEnableGravity(false);
    ShellVisual->SetSimulatePhysics(true);
    const FVector LaunchVelocity = Port.GetRotation().GetForwardVector() * 225.0 + FVector(0, 0, 110.0) + HolderVelocity;
    const FVector Spin = Port.TransformVectorNoScale(FVector(250.0, 430.0, 160.0));
    GetWorld()->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(ShellVisual,
        [ShellVisual, LaunchVelocity, Spin]()
        {
            ShellVisual->SetEnableGravity(true);
            ShellVisual->SetPhysicsLinearVelocity(LaunchVelocity);
            ShellVisual->SetPhysicsAngularVelocityInDegrees(Spin);
            ShellVisual->WakeAllRigidBodies();
        }));
    Shell->SetLifeSpan(2.0f);
}

UAudioComponent* USDBWeaponEffectsSubsystem::PlayReloadSound(ESDBWeaponType WeaponType, const FVector& Location,
    float Progress, int32& NextSound) const
{
    const FSDBWeaponSounds* Sounds = WeaponSounds.Find(WeaponType);
    if (!Sounds) return nullptr;
    USoundBase* Sound = nullptr;
    // After a hitch play only the latest cue reached on this tick.
    while (Sounds->Reload.IsValidIndex(NextSound) && Sounds->Reload[NextSound].Progress <= Progress)
        Sound = Sounds->Reload[NextSound++].Sound;
    return Sound ? UGameplayStatics::SpawnSoundAtLocation(this, Sound, Location, FRotator::ZeroRotator,
        .65f, 1.f, 0.f, CloseSoundAttenuation) : nullptr;
}

void USDBWeaponEffectsSubsystem::PlayMetalImpact(const FVector& Location)
{
    const double Now = GetWorld()->GetTimeSeconds();
    if (MetalImpactSounds.IsEmpty() || Now - LastMetalImpactTime < .045) return;
    LastMetalImpactTime = Now;
    USoundBase* Sound = MetalImpactSounds[SoundRandom.RandHelper(MetalImpactSounds.Num())];
    UGameplayStatics::PlaySoundAtLocation(this, Sound, Location, .43f,
        SoundRandom.FRandRange(.94f, 1.06f), 0.f, CloseSoundAttenuation);
}

void USDBWeaponEffectsSubsystem::PlayMuzzleFlash(USceneComponent& Muzzle, ESDBWeaponType WeaponType) const
{
    if (!MuzzleFlash) return;
    if (UNiagaraComponent* Flash = UNiagaraFunctionLibrary::SpawnSystemAttached(MuzzleFlash, &Muzzle, NAME_None,
        FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::SnapToTarget, true, false, ENCPoolMethod::AutoRelease))
    {
        const float Scale = WeaponType == ESDBWeaponType::Pistol ? .25f : (WeaponType == ESDBWeaponType::Rifle ? .4f : .52f);
        Flash->SetVariableFloat(TEXT("User.Global Scale"), Scale);
        Flash->SetVariableBool(TEXT("User.Use Flash Side"), WeaponType == ESDBWeaponType::Rifle);
        Flash->SetVariableBool(TEXT("User.Use Bullet Shell"), false);
        Flash->Activate();
    }
}

void USDBWeaponEffectsSubsystem::PlayTracer(const FVector& Start, const FVector& End, bool bEnemyShot)
{
    const FVector Path = End - Start;
    const double Distance = Path.Size();
    if (!TracerMaterial || !TracerMesh || Distance < (bEnemyShot ? 8.0 : 25.0) || Tracers.Num() >= MaxTracers) return;

    const FName BaseName(bEnemyShot ? TEXT("SDBEnemyBulletTracer") : TEXT("SDBBulletTracer"));
    const FName Name = MakeUniqueObjectName(GetWorld(), UStaticMeshComponent::StaticClass(), BaseName);
    UStaticMeshComponent* Mesh = NewObject<UStaticMeshComponent>(GetWorld(), Name, RF_Transient);
    Mesh->SetMobility(EComponentMobility::Movable);
    Mesh->SetStaticMesh(TracerMesh);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetGenerateOverlapEvents(false);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->SetCastShadow(false);
    Mesh->SetReceivesDecals(false);
    Mesh->SetWorldRotation(Path.Rotation());
    UMaterialInstanceDynamic* Material = Mesh->CreateDynamicMaterialInstance(0, TracerMaterial);
    TracerComponents.Add(Mesh);
    const double Duration = bEnemyShot ? FMath::Clamp(Distance / 19000.0, .115, .22)
                                       : FMath::Clamp(Distance / 75000.0, .045, .16);
    FTracer& Tracer = Tracers.Emplace_GetRef(FTracer{Mesh, Material, Start, Path / Distance, Distance, Duration, bEnemyShot});
    Tracer.UpdateVisual();
    Mesh->RegisterComponentWithWorld(GetWorld());
}

void USDBWeaponEffectsSubsystem::FTracer::UpdateVisual() const
{
    const double Length = bEnemyShot ? FMath::Clamp(Distance * .36, 45.0, 360.0)
                                     : FMath::Clamp(Distance * .18, 18.0, 200.0);
    const double TracerHead = FMath::Lerp(FMath::Min(Length * .5, Distance), Distance + Length, Age / TravelSeconds);
    const double Tail = FMath::Max(0.0, TracerHead - Length);
    const double ClippedHead = FMath::Min(TracerHead, Distance);
    const double Span = FMath::Max(0.1, ClippedHead - Tail);
    if (UStaticMeshComponent* Streak = Mesh.Get())
    {
        Streak->SetWorldLocation(Start + Direction * (Tail + ClippedHead) * .5);
        const double Width = bEnemyShot ? .035 : .014;
        Streak->SetWorldScale3D(FVector(Span / 100.0, Width, Width));
    }
    if (UMaterialInstanceDynamic* Instance = Material.Get())
    {
        const float Fade = 1.f - .75f * FMath::SmoothStep(.35f, 1.f, float(Age / TravelSeconds));
        Instance->SetScalarParameterValue(TracerIntensity, (bEnemyShot ? 1.8f : 1.f) * Fade);
    }
}

void USDBWeaponEffectsSubsystem::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    for (int32 Index = Tracers.Num() - 1; Index >= 0; --Index)
    {
        FTracer& Tracer = Tracers[Index];
        Tracer.Age += DeltaTime;
        if (Tracer.Mesh.IsValid() && Tracer.Age < Tracer.TravelSeconds)
        {
            Tracer.UpdateVisual();
            continue;
        }
        if (UStaticMeshComponent* Mesh = Tracer.Mesh.Get()) Mesh->DestroyComponent();
        Tracers.RemoveAtSwap(Index, EAllowShrinking::No);
        TracerComponents.RemoveAtSwap(Index, EAllowShrinking::No);
    }
}

TStatId USDBWeaponEffectsSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(USDBWeaponEffectsSubsystem, STATGROUP_Tickables);
}

void USDBWeaponEffectsSubsystem::Deinitialize()
{
    for (UStaticMeshComponent* Mesh : TracerComponents)
        if (IsValid(Mesh)) Mesh->DestroyComponent();
    TracerComponents.Reset();
    Tracers.Reset();
    BulletHoles.Reset();
    Super::Deinitialize();
}

int32 USDBWeaponEffectsSubsystem::FindOffscreenBulletHole(double Now) const
{
    const APlayerController* Controller = UGameplayStatics::GetPlayerController(this, 0);
    const ULocalPlayer* Player = Controller ? Controller->GetLocalPlayer() : nullptr;
    const UGameViewportClient* Viewport = Player ? Player->ViewportClient.Get() : nullptr;
    FSceneViewProjectionData Projection;
    if (!Viewport || !Viewport->Viewport || !Player->GetProjectionData(Viewport->Viewport, Projection)) return INDEX_NONE;

    FConvexVolume Frustum;
    GetViewFrustumBounds(Frustum, Projection.ComputeViewProjectionMatrix(), true);
    int32 Oldest = INDEX_NONE;
    double OldestTime = Now - MinOffscreenEvictionAge;
    for (int32 Index = 0; Index < BulletHoles.Num(); ++Index)
    {
        const FBulletHole& Hole = BulletHoles[Index];
        const UDecalComponent* Decal = Hole.Decal.Get();
        if (Decal && Hole.LastImpactTime <= OldestTime &&
            !Frustum.IntersectSphere(Decal->GetComponentLocation(), static_cast<float>(Decal->DecalSize.Size()) + 12.f))
        {
            Oldest = Index;
            OldestTime = Hole.LastImpactTime;
        }
    }
    return Oldest;
}

void USDBWeaponEffectsSubsystem::ReprojectVehicleDecals(UStaticMeshComponent& Panel, const FVector& LocalCompressionDirection)
{
    const FTransform& Transform = Panel.GetComponentTransform();
    const FVector CompressionRay = Transform.TransformVector(LocalCompressionDirection).GetSafeNormal() * VehiclePanelSearchRadius;
    for (const FBulletHole& Hole : BulletHoles)
    {
        UDecalComponent* Decal = Hole.Decal.Get();
        if (!Decal || Decal->GetAttachParent() != &Panel) continue;

        const FVector Origin = Transform.TransformPosition(Hole.PanelPoint);
        const FQuat Rotation = Transform.TransformRotation(Hole.PanelRotation);
        const FVector Normal = -Rotation.GetAxisX();
        FPanelHit Surface;
        // The crease moves the paint inward and down. Search along that path first to stay on the painted face.
        if (!TraceVehiclePanel(Panel, Origin - CompressionRay, Origin + CompressionRay, Surface) ||
            FVector::DotProduct(Normal, Surface.Normal) < .35)
        {
            const FVector ShotRay = Transform.TransformVector(Hole.PanelShotDirection).GetSafeNormal() * VehiclePanelSearchRadius;
            Surface = FPanelHit{};
            if (!TraceVehiclePanel(Panel, Origin - ShotRay, Origin + ShotRay, Surface))
                if (!FindNearbyPanelSurface(Panel, Origin, Normal, Surface)) continue;
        }
        Decal->SetWorldLocationAndRotation(Surface.Point, FQuat::FindBetweenNormals(Normal, Surface.Normal) * Rotation);
    }
}

void USDBWeaponEffectsSubsystem::PlaySurfaceHit(const FHitResult& Hit, const FVector& Direction, bool bSpawnParticles)
{
    UPrimitiveComponent* Component = Hit.GetComponent();
    if (!IsValid(Component) || Hit.bStartPenetrating) return;
    const ASDBDrivableVehicle* Vehicle = Cast<ASDBDrivableVehicle>(Hit.GetActor());
    const auto* Damage = Vehicle ? Vehicle->FindComponentByClass<USDBVehicleDamageComponent>() : nullptr;
    if (Damage && Damage->UsesCustomWeaponImpact(Component)) return;

    FVector ImpactPoint = Hit.ImpactPoint;
    FVector Normal = Hit.ImpactNormal.GetSafeNormal(UE_SMALL_NUMBER, -Direction);
    FName Bone = Hit.BoneName;
    if (Damage)
    {
        TArray<UStaticMeshComponent*> Panels;
        Panels.Reserve(4);
        Damage->GetWeaponDecalPanels(Panels);
        const double Backtrack = FMath::Clamp(FVector::DotProduct(ImpactPoint - Hit.TraceStart, Direction), 0.0, VehiclePanelSearchRadius);
        const FVector Start = ImpactPoint - Direction * Backtrack;
        const FVector End = ImpactPoint + Direction * VehiclePanelSearchRadius;
        FPanelHit Surface;
        Component = nullptr;
        Bone = NAME_None;
        for (UStaticMeshComponent* Panel : Panels)
            if (TraceVehiclePanel(*Panel, Start, End, Surface)) Component = Panel;
        if (Component)
        {
            ImpactPoint = Surface.Point;
            Normal = Surface.Normal;
        }
    }

    const UPhysicalMaterial* PhysicsMaterial = Hit.PhysMaterial.Get();
    const FName Surface = PhysicsMaterial ? PhysicsMaterial->GetFName() : NAME_None;
    const bool bGlass = Surface == TEXT("PhysM_Glass");
    const bool bMetal = !bGlass && Surface != TEXT("PhysM_Wood") && (Vehicle || Surface == TEXT("PhysM_Metal"));
    UNiagaraSystem* Impact = ConcreteImpact;
    if (bGlass) Impact = GlassImpact;
    else if (Surface == TEXT("PhysM_Wood")) Impact = WoodImpact;
    else if (bMetal) Impact = MetalImpact;

    if (bSpawnParticles && bMetal) PlayMetalImpact(ImpactPoint);
    if (bSpawnParticles && Impact)
    {
        if (UNiagaraComponent* Particles = UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, Impact,
            ImpactPoint + Normal, Normal.Rotation(), FVector(.7), true, false, ENCPoolMethod::AutoRelease))
        {
            // Keep inherited sample emitters from stamping a second, short-lived decal over the mark.
            Particles->SetEmitterEnable(ImpactDecalEmitter, false);
            Particles->SetVariableVec3(TEXT("User.Hit Direction"), Direction);
            Particles->SetVariableVec3(TEXT("User.Hit Normal"), Normal);
            Particles->SetVariableVec3(TEXT("User.Hit Velocity"), Direction * 1200.0);
            Particles->SetVariableFloat(TEXT("User.Burst Amount"), 14.f);
            Particles->Activate();
        }
    }

    UMaterialInterface* Material = bGlass ? GlassHole.Get() : BulletHole.Get();
    if (!Material || !Component) return;
    BulletHoles.RemoveAllSwap([](const FBulletHole& Hole) { return !Hole.Decal.IsValid(); }, EAllowShrinking::No);
    const double Now = GetWorld()->GetTimeSeconds();
    for (FBulletHole& Hole : BulletHoles)
    {
        const UDecalComponent* Existing = Hole.Decal.Get();
        if (Existing && Existing->GetAttachParent() == Component && Existing->GetAttachSocketName() == Bone &&
            FVector::DistSquared(Existing->GetComponentLocation(), ImpactPoint) <= MergeDistanceSquared &&
            FVector::DotProduct(-Existing->GetForwardVector(), Normal) > .92)
        {
            Hole.LastImpactTime = Now;
            return;
        }
    }
    const bool bAtBudget = BulletHoles.Num() >= MaxBulletHoles;
    const int32 Recycle = bAtBudget ? FindOffscreenBulletHole(Now) : INDEX_NONE;
    if (bAtBudget && Recycle == INDEX_NONE) return;

    FRotator Rotation = (-Normal).Rotation();
    Rotation.Roll = FMath::FRandRange(-180.f, 180.f);
    const float Radius = bGlass ? 7.f : FMath::FRandRange(2.4f, 3.6f);
    if (UDecalComponent* Decal = UGameplayStatics::SpawnDecalAttached(Material, FVector(3.f, Radius, Radius),
        Component, Bone, ImpactPoint, Rotation, EAttachLocation::KeepWorldPosition, 0.f))
    {
        Decal->SetAbsolute(false, false, true);
        Decal->SetWorldScale3D(FVector::OneVector);
        Decal->SetFadeScreenSize(BulletHoleScreenFadeSize);
        if (Recycle != INDEX_NONE)
        {
            if (UDecalComponent* Old = BulletHoles[Recycle].Decal.Get()) Old->DestroyComponent();
            BulletHoles.RemoveAtSwap(Recycle, EAllowShrinking::No);
        }
        BulletHoles.Add({Decal, Now, Decal->GetRelativeLocation(), Decal->GetRelativeRotation().Quaternion(),
            Component->GetComponentTransform().InverseTransformVector(Direction).GetSafeNormal()});
    }
}

void USDBWeaponEffectsSubsystem::PlayFleshHit(const FHitResult& Hit, const FVector& Direction) const
{
    if (!FleshImpact) return;
    const FVector Normal = Hit.ImpactNormal.GetSafeNormal(UE_SMALL_NUMBER, -Direction);
    FSDBCascadeFunctionLibrary::SpawnEmitterAtLocation(this, FleshImpact, Hit.ImpactPoint + Normal * 2.0,
        FRotationMatrix::MakeFromZ((Normal - Direction * .35).GetSafeNormal()).Rotator(), FVector(.42),
        true, EPSCPoolMethod::AutoRelease);
}
