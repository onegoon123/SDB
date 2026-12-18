#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SDBHanbitTimeSubsystem.generated.h"

struct FHanbitDaylight;
struct FHanbitWeather;

UENUM(BlueprintType)
enum class ESDBWeather : uint8
{
    Clear,
    Cloudy,
    Rain
};

/** Local game clock and lighting for the Hanbit open world. */
UCLASS()
class USDBHanbitTimeSubsystem final : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    virtual bool DoesSupportWorldType(EWorldType::Type Type) const override;
    virtual void OnWorldBeginPlay(UWorld& World) override;
    virtual void OnWorldEndPlay(UWorld& World) override;
    virtual void Tick(float DeltaTime) override;
    virtual bool IsTickable() const override { return Lights.IsValid(); }
    virtual TStatId GetStatId() const override;

    UFUNCTION(BlueprintPure, Category="Hanbit|Time", meta=(WorldContext="Context"))
    static USDBHanbitTimeSubsystem* ForWorld(const UObject* Context);

    UFUNCTION(BlueprintCallable, Category="Hanbit|Time")
    void SetHour(double Value);

    UFUNCTION(BlueprintCallable, Category="Hanbit|Time")
    void SetStyle(int32 Index);

    UFUNCTION(BlueprintCallable, Category="Hanbit|Time")
    void SetClockRunning(bool bRun) { bRunning = bRun; }

    UFUNCTION(BlueprintCallable, Category="Hanbit|Time")
    void SetDayMinutes(double Minutes);

    UFUNCTION(BlueprintCallable, Category="Hanbit|Weather")
    void SetWeather(ESDBWeather Mode, bool bInstant = false);

    UPROPERTY(BlueprintReadOnly, Category="Hanbit|Weather")
    ESDBWeather Weather = ESDBWeather::Clear;

    void CycleWeather();
    FString WeatherString() const;

    UPROPERTY(BlueprintReadOnly, Category="Hanbit|Time")
    double Hour = 15.0;

    UPROPERTY(BlueprintReadOnly, Category="Hanbit|Time")
    int32 Style = 0;

    UPROPERTY(BlueprintReadOnly, Category="Hanbit|Time")
    bool bRunning = true;

    UPROPERTY(BlueprintReadOnly, Category="Hanbit|Time")
    double DayMinutes = 48.0;

    FString TimeString() const;
    FString StyleString() const;
    void CycleStyle(int32 Direction);

private:
    bool bAutomaticStyle = true;
    void Refresh();
    double Elapsed = 0;
    TSharedPtr<FHanbitDaylight> Lights;
    TSharedPtr<FHanbitWeather> Atmosphere;
};
