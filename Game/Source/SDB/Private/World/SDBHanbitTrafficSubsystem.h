#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SDBHanbitTrafficSubsystem.generated.h"

namespace HanbitRoad
{
struct FHanbitTraffic;
}

/** Single-player Hanbit road traffic with physical vehicles and citizen pawns. */
UCLASS()
class USDBHanbitTrafficSubsystem final : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;
    virtual void OnWorldBeginPlay(UWorld& World) override;
    virtual void OnWorldEndPlay(UWorld& World) override;
    virtual void Tick(float DeltaTime) override;
    virtual bool IsTickable() const override { return Traffic.IsValid(); }
    virtual TStatId GetStatId() const override;

private:
    TSharedPtr<HanbitRoad::FHanbitTraffic> Traffic;
};
