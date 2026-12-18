#include "World/SDBHanbitWeather.h"

#include "World/SDBHanbitTimeSubsystem.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/AudioComponent.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Sound/SoundWave.h"

void FHanbitWeather::Bind(UWorld& World)
{
    for (TActorIterator<AVolumetricCloud> It(&World); It; ++It)
    {
        auto* Layer = It->FindComponentByClass<UVolumetricCloudComponent>();
        if (!Layer || !Layer->GetMaterial()) continue;
        auto* Base = Layer->GetMaterial();
        if (!Base->GetScalarParameterValue(FName(TEXT("Cloud_GlobalCoverage")), ClearCoverage) ||
            !Base->GetScalarParameterValue(FName(TEXT("Cloud_GlobalDensity")), ClearDensity)) continue;
        Layer->SetMobility(EComponentMobility::Movable);
        SkyMaterial = UMaterialInstanceDynamic::Create(Base, Layer);
        Layer->SetMaterial(SkyMaterial.Get());
        if (Layer->GetMaterial() == SkyMaterial.Get()) return;
    }
    UE_LOG(LogTemp, Warning, TEXT("Hanbit weather: no compatible volumetric cloud layer"));
}

void FHanbitWeather::Snap(ESDBWeather Mode)
{
    Cloud = Mode == ESDBWeather::Clear ? 0.f : 1.f;
    Rain = Wet = Mode == ESDBWeather::Rain ? 1.f : 0.f;
}

void FHanbitWeather::Advance(ESDBWeather Mode, float Seconds)
{
    Cloud = FMath::FInterpConstantTo(Cloud, Mode == ESDBWeather::Clear ? 0.f : 1.f, Seconds, .25f);
    Rain = FMath::FInterpConstantTo(Rain, Mode == ESDBWeather::Rain ? 1.f : 0.f, Seconds, .4f);
    Wet = FMath::FInterpConstantTo(Wet, Rain, Seconds, Rain > Wet ? .24f : .1f);
}

void FHanbitWeather::CreateRain(UWorld& World)
{
    FActorSpawnParameters Params;
    Params.ObjectFlags |= RF_Transient;
    Params.OverrideLevel = World.PersistentLevel;
    Owner = World.SpawnActor<AActor>(Params);
    if (!Owner.IsValid()) return;

    auto* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
    auto* Streak = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/World/Hanbit/Weather/M_HB_Rain.M_HB_Rain"));
    auto* Puddle = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/World/Hanbit/Weather/M_HB_WetStreet.M_HB_WetStreet"));
    auto* Loop = LoadObject<USoundWave>(nullptr, TEXT("/Game/World/Hanbit/Weather/A_HB_Rain.A_HB_Rain"));
    if (!Plane || !Streak || !Puddle || !Loop)
    {
        UE_LOG(LogTemp, Error, TEXT("Hanbit weather: missing rain assets"));
        return;
    }

    Drops = NewObject<UInstancedStaticMeshComponent>(Owner.Get(), NAME_None, RF_Transient);
    Drops->SetMobility(EComponentMobility::Movable);
    Drops->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Drops->SetGenerateOverlapEvents(false);
    Drops->SetCanEverAffectNavigation(false);
    Drops->SetCastShadow(false);
    Drops->SetVisibleInRayTracing(false);
    Drops->SetStaticMesh(Plane);
    Drops->SetBoundsScale(4.f);
    RainMaterial = UMaterialInstanceDynamic::Create(Streak, Drops.Get());
    Drops->SetMaterial(0, RainMaterial.Get());
    // The vertex shader positions the streaks around the eye. Give the source planes
    // generous bounds so frustum culling does not discard an entire bank of drops.
    TArray<FTransform> Planes;
    Planes.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector(22.)), 18000);
    Drops->InstancingRandomSeed = 7145;
    Drops->AddInstances(Planes, false, false, false);
    Drops->RegisterComponent();

    Road = NewObject<UDecalComponent>(Owner.Get(), NAME_None, RF_Transient);
    Road->DecalSize = FVector(23., 6400., 6400.);
    Road->SetWorldRotation(FRotator(-90., 0., 0.));
    Road->SetFadeScreenSize(0.f);
    RoadMaterial = UMaterialInstanceDynamic::Create(Puddle, Road.Get());
    Road->SetDecalMaterial(RoadMaterial.Get());
    Road->RegisterComponent();

    Sound = NewObject<UAudioComponent>(Owner.Get(), NAME_None, RF_Transient);
    Sound->bAutoActivate = false;
    Sound->bAllowSpatialization = false;
    Sound->SetSound(Loop);
    Sound->RegisterComponent();
    UE_LOG(LogTemp, Display, TEXT("Hanbit weather: rain ready, instances=%d"), Drops->GetInstanceCount());
}

void FHanbitWeather::Update(UWorld& World, float Lux)
{
    if (SkyMaterial.IsValid() && (Cloud != LastCloud || Rain != LastRain))
    {
        SkyMaterial->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), FMath::Lerp(ClearCoverage, .10f, Cloud) + .23f * Rain);
        SkyMaterial->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), FMath::Lerp(ClearDensity, .009f, Cloud) + .009f * Rain);
        LastCloud = Cloud;
        LastRain = Rain;
    }
    if (!bActive && Wet <= 0.f && Rain <= 0.f) return;
    auto* PC = World.GetFirstPlayerController();
    if (!PC || !PC->PlayerCameraManager) return;
    if (!Owner.IsValid()) CreateRain(World);
    if (!Drops.IsValid() || !Road.IsValid() || !Sound.IsValid()) return;
    bActive = Wet > 0.f || Rain > 0.f;
    const FVector Eye = PC->PlayerCameraManager->GetCameraLocation();
    Road->SetVisibility(Wet > 0.f);
    Road->SetWorldLocation(FVector(Eye.X, Eye.Y, 8.));
    RoadMaterial->SetScalarParameterValue(TEXT("Wetness"), Wet);
    RoadMaterial->SetScalarParameterValue(TEXT("Rain"), Rain);
    Drops->SetVisibility(Rain > 0.f);
    if (Rain <= 0.f)
    {
        if (Sound->IsPlaying()) Sound->Stop();
        return;
    }

    FCollisionQueryParams Query(SCENE_QUERY_STAT(HanbitRainCover), false, PC->GetPawn());
    const bool bCovered = World.LineTraceTestByChannel(Eye, Eye + FVector(0.,0.,5000.), ECC_Visibility, Query);
    // The rain follows the camera on the GPU. Only move the CPU bounds occasionally.
    if (FVector::DistSquared(Eye, Drops->GetComponentLocation()) > FMath::Square(400.))
        Drops->SetWorldLocation(Eye);
    RainMaterial->SetScalarParameterValue(TEXT("Rain"), Rain);
    RainMaterial->SetScalarParameterValue(TEXT("Luminance"), FMath::Max(65.f, Lux * .058f));
    RainMaterial->SetScalarParameterValue(TEXT("Shelter"), bCovered ? 980.f : 55.f);
    Sound->SetVolumeMultiplier(Rain * (bCovered ? .09f : .42f));
    if (!Sound->IsPlaying() && World.AllowAudioPlayback()) Sound->Play();
}

void FHanbitWeather::End()
{
    if (Owner.IsValid()) Owner->Destroy();
}
