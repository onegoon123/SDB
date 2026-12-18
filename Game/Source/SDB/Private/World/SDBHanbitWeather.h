#pragma once

#include "CoreMinimal.h"

enum class ESDBWeather : uint8;

/** Per-world weather state. Only allocate rain geometry when precipitation starts. */
struct FHanbitWeather
{
    float Cloud = 0.f;
    float Rain = 0.f;
    float Wet = 0.f;

    void Bind(UWorld& World);
    void Snap(ESDBWeather Mode);
    void Advance(ESDBWeather Mode, float Seconds);
    void Update(UWorld& World, float Lux);
    void End();

private:
    TWeakObjectPtr<class UMaterialInstanceDynamic> SkyMaterial, RainMaterial, RoadMaterial;
    float ClearCoverage = -.2f, ClearDensity = .008f;
    float LastCloud = 0.f, LastRain = 0.f;
    TWeakObjectPtr<AActor> Owner;
    TWeakObjectPtr<class UInstancedStaticMeshComponent> Drops;
    TWeakObjectPtr<class UDecalComponent> Road;
    TWeakObjectPtr<class UAudioComponent> Sound;
    bool bActive = false;
    void CreateRain(UWorld& World);
};
