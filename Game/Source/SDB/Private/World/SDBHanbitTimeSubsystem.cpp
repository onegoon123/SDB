#include "World/SDBHanbitTimeSubsystem.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CommandLine.h"
#include "World/SDBHanbitRoads.h"
#include "World/SDBHanbitWeather.h"
#include "Player/SDBPlayerController.h"

namespace
{
struct FLook
{
    const TCHAR* Name;
    float Altitude, Azimuth, Kelvin, Lux, Diameter, Fill, Bounce;
    float Fog, ClearMeters, Rayleigh, Mie;
    float Bias, Saturation, Contrast, Gamma, Toe, Bloom, Vignette;
    float Red, Green, Blue;
    float Strength = 8500000.f;
    float R0 = 1, G0 = .51f, B0 = .2f;
    float R1 = 1, G1 = .77f, B1 = .49f;
    float R2 = .57f, G2 = .78f, B2 = 1;
};

constexpr FLook Looks[] = {
#include "HanbitLooks.inl"
};
constexpr int32 NumLooks = UE_ARRAY_COUNT(Looks);

// Leave the solar orbit alone when grading a scene. Changes in grade must
// not swing shadows across the city or invalidate the sky every frame.
FLook CityLook(float H, float Cloud, float Rain)
{
    FLook L = Looks[0];
    auto Mix = [&L](int32 Index, float Weight)
    {
        if (Weight <= 0.f) return;
        const FLook& Target = Looks[Index];
        for (float FLook::*Field : {&FLook::Kelvin, &FLook::Lux, &FLook::Diameter, &FLook::Fill, &FLook::Bounce, &FLook::Fog, &FLook::ClearMeters, &FLook::Rayleigh, &FLook::Mie, &FLook::Bias, &FLook::Saturation, &FLook::Contrast, &FLook::Gamma, &FLook::Toe, &FLook::Bloom, &FLook::Vignette, &FLook::Red, &FLook::Green, &FLook::Blue})
            L.*Field = FMath::Lerp(L.*Field, Target.*Field, Weight);
    };
    auto Window = [H](float Start, float In, float Out, float End)
    {
        return FMath::SmoothStep(Start, In, H) * (1.f - FMath::SmoothStep(Out, End, H));
    };
    Mix(1, Window(8, 10, 14, 16) * (1.f - Cloud) * .72f);
    Mix(5, Window(16, 17.5f, 18.2f, 19.4f) * (1.f - Cloud * .7f));
    Mix(10, Window(4, 5.5f, 6.2f, 8) * (.38f + .32f * Cloud));
    Mix(12, Rain * .45f);
    Mix(11, Window(0, 1, 3, 4) * Rain * .25f);
    return L;
}

struct FLamp
{
    FVector Position;
    float Radius;
    int32 Channel;
};

// Real shop fronts and entrances around Hanbit Station. World coordinates in cm.
const FLamp Station[] = {
    {{-4700,1020,360},900,0}, {{-3920,1060,340},900,1}, {{-3000,1000,300},800,2},
    {{-6200,1000,380},1200,2}, {{-2100,-1160,295},500,1}, {{-1800,-900,320},600,0},
    {{-3800,-650,470},1100,2}, {{-6000,-640,500},1100,0}, {{-1200,940,320},1000,1},
    {{1000,-1000,380},1200,0}, {{1200,1100,340},900,2}, {{-500,-640,570},1200,1},
    {{-8500,640,530},1200,0}, {{-10400,-650,480},1300,2}, {{-13500,700,500},1500,1}
};

double WrapHour(double Value)
{
    const double Wrapped = FMath::Fmod(Value, 24.);
    return Wrapped < 0. ? Wrapped + 24. : Wrapped;
}

FIntPoint Cell(const FVector& V)
{
    return FIntPoint(FMath::FloorToInt(V.X / 12000.), FMath::FloorToInt(V.Y / 12000.));
}
}

struct FHanbitDaylight
{
    TWeakObjectPtr<UDirectionalLightComponent> Sun, Fill;
    TWeakObjectPtr<USkyLightComponent> Sky;
    TWeakObjectPtr<UExponentialHeightFogComponent> Fog;
    TWeakObjectPtr<USkyAtmosphereComponent> Air;
    TWeakObjectPtr<APostProcessVolume> Volume;
    TWeakObjectPtr<AActor> LampOwner;
    TArray<TWeakObjectPtr<UPointLightComponent>> Pool;
    TArray<FLamp> Lamps;
    TMap<FIntPoint, TArray<int32>> Cells;
    TArray<int32> Nearby;
    TArray<int32, TInlineAllocator<32>> PoolLamps;
    FVector LastEye = FVector::ZeroVector;
    int32 LastStyle = INDEX_NONE;
    float LastPower = -1;

    bool Bind(UWorld& World)
    {
        for (TActorIterator<ADirectionalLight> It(&World); It; ++It)
        {
            auto* Light = It->FindComponentByClass<UDirectionalLightComponent>();
            if (!Light) continue;
            if (Light->IsUsedAsAtmosphereSunLight()) Sun = Light;
            else Fill = Light;
        }
        for (TActorIterator<ASkyLight> It(&World); It; ++It)
            Sky = It->FindComponentByClass<USkyLightComponent>();
        for (TActorIterator<AExponentialHeightFog> It(&World); It; ++It)
            Fog = It->FindComponentByClass<UExponentialHeightFogComponent>();
        for (TActorIterator<ASkyAtmosphere> It(&World); It; ++It)
            Air = It->FindComponentByClass<USkyAtmosphereComponent>();
        for (TActorIterator<APostProcessVolume> It(&World); It; ++It)
            if (It->bUnbound && It->Settings.bOverride_ColorSaturation) Volume = *It;
        if (!Sun.IsValid() || !Fill.IsValid() || !Sky.IsValid() || !Fog.IsValid() ||
            !Air.IsValid() || !Volume.IsValid()) return false;

        Sun->SetMobility(EComponentMobility::Movable);
        Sky->SetMobility(EComponentMobility::Movable);
        Sky->SetRealTimeCapture(true);
        return true;
    }

    void BuildLampGrid()
    {
        Lamps.Append(Station, UE_ARRAY_COUNT(Station));
        const auto& Lanes = HanbitRoad::FNetwork::Get().Lanes;
        // Each road is stored twice. Space fixtures along only one copy of the edge.
        for (int32 I = 0; I < Lanes.Num(); I += 2)
        {
            const auto& Lane = Lanes[I];
            if (Lane.Half < 400) continue;
            for (double D = 1400.; D < Lane.Length; D += 3100.)
            {
                const double Side = Lamps.Num() % 2 == 0 ? 1. : -1.;
                FVector Point = Lane.Origin + Lane.Forward * D + Lane.Right * (Lane.Half - 85.) * Side;
                if (Point.X > -14500 && Point.X < 2000 && FMath::Abs(Point.Y) < 1650) continue;
                Point.Z = 530.;
                Lamps.Add({Point, 1400.f, Lamps.Num() % 3});
            }
        }
        for (int32 I = 0; I < Lamps.Num(); ++I) Cells.FindOrAdd(Cell(Lamps[I].Position)).Add(I);
    }

    void Illuminate(UWorld& World, int32 Index, float Power)
    {
        if (Power <= 0.f && LastPower <= 0.f) return;
        auto* PC = World.GetFirstPlayerController();
        if (!PC || !PC->PlayerCameraManager) return;
        const FVector Eye = PC->PlayerCameraManager->GetCameraLocation();
        if (Lamps.IsEmpty()) BuildLampGrid();
        const bool bMoved = LastPower <= 0.f || FVector::DistSquared(Eye, LastEye) > FMath::Square(900.);
        if (bMoved)
        {
            LastEye = Eye;
            Nearby.Reset();
            const FIntPoint Center = Cell(Eye);
            for (int32 X = -1; X <= 1; ++X)
            for (int32 Y = -1; Y <= 1; ++Y)
            {
                if (const auto* List = Cells.Find(Center + FIntPoint(X,Y)))
                    for (int32 Id : *List)
                        if (FVector::DistSquared(Eye, Lamps[Id].Position) < FMath::Square(11500.))
                            Nearby.Add(Id);
            }
            Nearby.Sort([&](int32 A, int32 B)
            {
                return FVector::DistSquared(Eye, Lamps[A].Position) < FVector::DistSquared(Eye, Lamps[B].Position);
            });
        }
        const bool bLightingChanged = LastStyle != Index || LastPower != Power;
        if (!bMoved && !bLightingChanged) return;
        LastPower = Power;
        LastStyle = Index;
        const int32 Count = Power > 0.f ? FMath::Min(32, Nearby.Num()) : 0;
        if (Count && !LampOwner.IsValid())
        {
            FActorSpawnParameters Params;
            Params.ObjectFlags |= RF_Transient;
            Params.OverrideLevel = World.PersistentLevel;
            LampOwner = World.SpawnActor<AActor>(Params);
            if (!LampOwner.IsValid()) return;
        }
        const auto& L = Looks[Index];
        const FLinearColor Colors[] = {{L.R0,L.G0,L.B0},{L.R1,L.G1,L.B1},{L.R2,L.G2,L.B2}};
        // Distance selects the same nearest fixtures, but it need not dictate
        // component identity. Keep retained lights in their existing pool slots.
        if (bMoved)
        {
            for (int32 I = 0; I < FMath::Min(Count, PoolLamps.Num()); ++I)
            {
                if (Nearby[I] == PoolLamps[I]) continue;
                for (int32 J = 0; J < Count; ++J)
                {
                    if (Nearby[J] != PoolLamps[I]) continue;
                    Nearby.Swap(I,J);
                    break;
                }
            }
        }
        for (int32 I = 0; I < FMath::Max(Count, Pool.Num()); ++I)
        {
            if (I >= Count)
            {
                if (Pool[I].IsValid()) Pool[I]->SetVisibility(false);
                continue;
            }
            const FLamp& Spec = Lamps[Nearby[I]];
            if (!Pool.IsValidIndex(I)) Pool.AddDefaulted();
            UPointLightComponent* Light = Pool[I].Get();
            if (Light && !bLightingChanged && PoolLamps.IsValidIndex(I) && PoolLamps[I] == Nearby[I]) continue;
            if (!Light)
            {
                Light = NewObject<UPointLightComponent>(LampOwner.Get(), NAME_None, RF_Transient);
                Light->SetMobility(EComponentMobility::Movable);
                Light->SetCastShadows(false);
                Light->SetIntensityUnits(ELightUnits::Unitless);
                Light->SetSourceRadius(55.f);
                Light->SetMaxDrawDistance(10000.f);
                Light->SetIntensity(0);
                Light->RegisterComponent();
                Pool[I] = Light;
            }
            Light->SetWorldLocation(Spec.Position);
            Light->SetAttenuationRadius(Spec.Radius);
            Light->SetLightColor(Colors[Spec.Channel]);
            Light->SetIntensity(Power * L.Strength * FMath::Square(Spec.Radius / 900.f));
            Light->SetVisibility(true);
        }
        PoolLamps.Reset();
        if (Count) PoolLamps.Append(Nearby.GetData(),Count);
    }
};

bool USDBHanbitTimeSubsystem::DoesSupportWorldType(EWorldType::Type Type) const
{
    return Type == EWorldType::Game || Type == EWorldType::PIE;
}

USDBHanbitTimeSubsystem* USDBHanbitTimeSubsystem::ForWorld(const UObject* Context)
{
    UWorld* World = Context ? Context->GetWorld() : nullptr;
    auto* Clock = World ? World->GetSubsystem<USDBHanbitTimeSubsystem>() : nullptr;
    return Clock && Clock->IsTickable() ? Clock : nullptr;
}

void USDBHanbitTimeSubsystem::OnWorldBeginPlay(UWorld& World)
{
    Super::OnWorldBeginPlay(World);
    if (World.GetNetMode() != NM_Standalone ||
        UWorld::RemovePIEPrefix(World.GetPackage()->GetName()) != TEXT("/Game/Maps/L_SDB_HanbitOpenWorld") ||
        FParse::Param(FCommandLine::Get(), TEXT("HanbitStaticLight"))) return;

    Lights = MakeShared<FHanbitDaylight>();
    if (!Lights->Bind(World))
    {
        UE_LOG(LogTemp, Error, TEXT("Hanbit clock: missing daylight actors"));
        Lights.Reset();
        return;
    }
    Atmosphere = MakeShared<FHanbitWeather>();
    Atmosphere->Bind(World);
    FString Forecast;
    FParse::Value(FCommandLine::Get(), TEXT("-HanbitWeather="), Forecast);
    if (Forecast.Equals(TEXT("Rain"), ESearchCase::IgnoreCase)) Weather = ESDBWeather::Rain;
    else if (Forecast.Equals(TEXT("Cloudy"), ESearchCase::IgnoreCase)) Weather = ESDBWeather::Cloudy;
    Atmosphere->Snap(Weather);
    UE_LOG(LogTemp, Display, TEXT("Hanbit weather: %s"), *UEnum::GetValueAsString(Weather));
    int32 StartStyle = INDEX_NONE;
    double StartHour = 15., Duration = 48.;
    FParse::Value(FCommandLine::Get(), TEXT("-HanbitStyle="), StartStyle);
    FParse::Value(FCommandLine::Get(), TEXT("-HanbitHour="), StartHour);
    FParse::Value(FCommandLine::Get(), TEXT("-HanbitDayMinutes="), Duration);
    if (StartStyle >= 0 && StartStyle < NumLooks) SetStyle(StartStyle);
    SetDayMinutes(Duration);
    bRunning = !FParse::Param(FCommandLine::Get(), TEXT("HanbitFreeze"));
    SetHour(FMath::IsFinite(StartHour) ? StartHour : 15.);
    UE_LOG(LogTemp, Display, TEXT("Hanbit clock: %s style=%d day=%.2f min running=%d"),
        *TimeString(), Style, DayMinutes, bRunning);
}

void USDBHanbitTimeSubsystem::OnWorldEndPlay(UWorld& World)
{
    if (Lights && Lights->LampOwner.IsValid()) Lights->LampOwner->Destroy();
    if (Atmosphere) Atmosphere->End();
    Atmosphere.Reset();
    Lights.Reset();
    Super::OnWorldEndPlay(World);
}

TStatId USDBHanbitTimeSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(USDBHanbitTimeSubsystem, STATGROUP_Tickables);
}

void USDBHanbitTimeSubsystem::Tick(float DeltaTime)
{
    if (!Lights || DeltaTime <= 0.f) return;
    if (bRunning) Hour = WrapHour(Hour + DeltaTime * 24. / (DayMinutes * 60.));
    Elapsed += DeltaTime;
    if (Elapsed >= .2)
    {
        Atmosphere->Advance(Weather, Elapsed);
        Elapsed = 0.;
        Refresh();
    }
}

void USDBHanbitTimeSubsystem::SetWeather(ESDBWeather Mode, bool bInstant)
{
    if (!Atmosphere || Mode > ESDBWeather::Rain) return;
    Weather = Mode;
    if (bInstant)
    {
        Atmosphere->Snap(Mode);
        Refresh();
    }
}

void USDBHanbitTimeSubsystem::CycleWeather()
{
    SetWeather(Weather == ESDBWeather::Clear ? ESDBWeather::Cloudy :
        Weather == ESDBWeather::Cloudy ? ESDBWeather::Rain : ESDBWeather::Clear);
}

FString USDBHanbitTimeSubsystem::WeatherString() const
{
    return Weather == ESDBWeather::Rain ? TEXT("비") :
        Weather == ESDBWeather::Cloudy ? TEXT("흐림") : TEXT("맑음");
}

void USDBHanbitTimeSubsystem::SetDayMinutes(double Minutes)
{
    if (FMath::IsFinite(Minutes) && Minutes > 0.) DayMinutes = FMath::Clamp(Minutes, 1., 1440.);
}

void USDBHanbitTimeSubsystem::SetHour(double Value)
{
    if (!FMath::IsFinite(Value)) return;
    Hour = WrapHour(Value);
    Refresh();
}

void USDBHanbitTimeSubsystem::CycleStyle(int32 Direction)
{
    SetStyle((Style + Direction + NumLooks) % NumLooks);
}

void USDBHanbitTimeSubsystem::SetStyle(int32 Index)
{
    if (Index < 0 || Index >= NumLooks) return;
    bAutomaticStyle = false;
    Style = Index;
    Refresh();
}

FString USDBHanbitTimeSubsystem::TimeString() const
{
    const int32 Minutes = FMath::FloorToInt(Hour * 60.);
    return FString::Printf(TEXT("%02d:%02d"), Minutes / 60, Minutes % 60);
}

FString USDBHanbitTimeSubsystem::StyleString() const
{
    return FString::Printf(TEXT("%02d  %s"), Style, Looks[Style].Name);
}

void USDBHanbitTimeSubsystem::Refresh()
{
    if (!Lights) return;
    auto& Rig = *Lights;
    if (!Rig.Sun.IsValid() || !Rig.Volume.IsValid() || !Rig.Sky.IsValid() ||
        !Rig.Fill.IsValid() || !Rig.Air.IsValid() || !Rig.Fog.IsValid()) return;

    const float H = static_cast<float>(Hour);
    const float Solar = FMath::Sin((H - 6.f) * UE_PI / 12.f);
    const float Day = FMath::SmoothStep(-.24f, .25f, Solar);
    const float Twilight = 1.f - FMath::SmoothStep(0.f, .48f, FMath::Abs(Solar));
    const float Night = 1.f - Day;
    const float Cloud = Atmosphere->Cloud;
    const float Rain = Atmosphere->Rain;
    FLook L = bAutomaticStyle ? CityLook(H,Cloud,Rain) : Looks[Style];
    // A short noir fade only on a knockout; normal play keeps colour.
    if (bAutomaticStyle)
    {
        if (const auto* PC = Cast<ASDBPlayerController>(GetWorld()->GetFirstPlayerController());
            PC && PC->IsDefeated() && !PC->IsArrested())
            L.Saturation = Looks[16].Saturation;
    }
    const bool bEveningLook = Style >= 17 && Style <= 21;
    const bool bMoonLook = Style >= 18 && Style <= 21;
    // Keep a single shadow caster. Its arc represents the moon after dusk.
    const float Height = bEveningLook ? 39.f : FMath::Clamp(L.Altitude, 13.f, 59.f);
    const float Altitude = 3.f + FMath::Abs(Solar) * FMath::Lerp(34.f, (Height - 3.f) * 1.414214f, Day);
    const float Azimuth = L.Azimuth + (H - 15.f) * 15.f;
    const float DayTemp = bEveningLook ? 6150.f : L.Kelvin;
    const float NightTemp = bMoonLook ? L.Kelvin : 8700.f;
    const float Lux = FMath::Lerp(bMoonLook ? L.Lux : 360.f, bEveningLook ? 22000.f : L.Lux, Day);
    Rig.Sun->SetWorldRotation(FRotator(-Altitude, Azimuth, 0.f));
    Rig.Sun->SetTemperature(FMath::Lerp(FMath::Lerp(NightTemp, DayTemp, Day), 3900.f, Twilight));
    Rig.Sun->SetIntensity(Lux * (1.f - .5f * Twilight) * (1.f - .66f * Cloud - .23f * Rain));
    Rig.Sun->SetLightSourceAngle(FMath::Lerp(L.Diameter, 16.f, Cloud));
    const float Fill = FMath::Lerp(bMoonLook ? L.Fill : 46.f, bEveningLook ? 780.f : L.Fill, Day);
    Rig.Fill->SetIntensity(FMath::Lerp(Fill, Lux * (.085f - .015f * Rain), Cloud));
    Rig.Sky->SetIntensity(FMath::Lerp(1.6f, L.Bounce, Day) * (1.f + .55f * Cloud));
    Rig.Fog->SetFogDensity(L.Fog * (1.f + .32f * Twilight) + .035f * Cloud + .05f * Rain);
    Rig.Fog->SetStartDistance(L.ClearMeters * 100.f * (1.f - .85f * Cloud));
    Rig.Air->SetRayleighScatteringScale(FMath::Lerp(L.Rayleigh, .012f, Cloud));
    Rig.Air->SetMieScatteringScale(FMath::Lerp(L.Mie, .035f, Cloud) + .025f * Rain);

    FPostProcessSettings& PP = Rig.Volume->Settings;
    const float NightBias = bMoonLook ? L.Bias : -2.05f + (L.Bias + .6f) * .58f;
    PP.AutoExposureBias = FMath::Lerp(NightBias, bEveningLook ? -.65f : L.Bias, Day);
    PP.AutoExposureBias -= (.18f * Cloud + .27f * Rain) * Day;
    PP.ColorSaturation = FVector4(1,1,1,L.Saturation * (1.f - .16f * Cloud - .05f * Rain));
    PP.ColorContrast = FVector4(1,1,1,L.Contrast - .045f * Night);
    PP.ColorGamma = FVector4(1,1.015,1.024,L.Gamma + .048f * Night);
    const float Mix = bEveningLook ? (.28f + .72f * Night) : 1.f;
    const float Cool = bEveningLook ? 0.f : Night;
    PP.ColorGain = FVector4(FMath::Lerp(1.f,L.Red,Mix) * (1.f - .22f * Cool),
        FMath::Lerp(1.f,L.Green,Mix) * (1.f - .105f * Cool),
        FMath::Lerp(1.f,L.Blue,Mix) * (1.f + .14f * Cool), 1);
    PP.FilmToe = L.Toe;
    PP.BloomIntensity = L.Bloom + .15f * Night;
    PP.VignetteIntensity = L.Vignette;
    Rig.Illuminate(*GetWorld(), Style, FMath::Square(Night));
    Atmosphere->Update(*GetWorld(), Lux);
}
