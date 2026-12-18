#include "Player/SDBFreeRoam.h"
#include "World/SDBStreetEvents.h"
#include "Player/SDBPlayerController.h"
#include "Player/SDBNavigationComponent.h"
#include "AI/SDBCityAI.h"
#include "Combat/SDBHealthComponent.h"
#include "Engine/GameInstance.h"
#include "Missions/SDBMissionComponent.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDamageComponent.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Weapons/SDBWeaponComponent.h"

namespace SDBRoam
{
const FStop& ReturnStop(bool bArrest)
{
    return Stops[bArrest ? 3 : 2];
}

const FStop* Nearby(const ASDBPlayerController& PC)
{
    if (!PC.IsFreeRoaming() || !PC.CanUseOnFootActions() || !PC.GetPawn()) return nullptr;
    for (const auto& Stop : Stops)
        if (FVector::DistSquared(PC.GetPawn()->GetActorLocation(), Stop.Location) < FMath::Square(350.))
            return &Stop;
    return nullptr;
}

bool PreferDoor(const ASDBPlayerController& PC, const FStop& Stop, const ASDBDrivableVehicle& Car, bool bRight)
{
    if (Stop.Service == EService::Precinct) return true;
    const FVector Origin = PC.GetPawn()->GetActorLocation();
    const FVector View = PC.GetControlRotation().Vector().GetSafeNormal2D();
    const FVector Door = Car.GetActorTransform().TransformPosition(bRight ? Car.PassengerDoor : Car.DriverDoor);
    const FVector Entry = Stop.Location - FRotator(0., Stop.Yaw, 0.).Vector()*120.;
    // Compare the sidewalk interaction distances. Look towards the building
    // itself, even when standing directly over its interaction point.
    const auto Score = [&](const FVector& Use, const FVector& Look)
    {
        return FVector::Dist2D(Use,Origin) - 125. * View.Dot((Look-Origin).GetSafeNormal2D());
    };
    return Score(Door,Door) <= Score(Stop.Location,Entry);
}

USDBHideoutProgress& Wallet(const ASDBPlayerController& PC)
{
    return *PC.GetGameInstance()->GetSubsystem<USDBHideoutProgress>();
}

FString Won(int64 Value)
{
    return TEXT("₩") + FText::AsNumber(Value).ToString();
}

ETradeResult Trade(ASDBPlayerController& PC, int32 Row)
{
    if (!PC.IsFreeRoaming() || !PC.GetPawn() || PC.IsDefeated() || Row < 0 || Row >= UE_ARRAY_COUNT(Offers))
        return ETradeResult::Unavailable;
    auto* Health = PC.GetPawn()->FindComponentByClass<USDBHealthComponent>();
    if (!Health || !Health->IsAlive()) return ETradeResult::Unavailable;
    if (PC.Wanted->Level != ESDBWantedLevel::Clear || PC.Wanted->IsReportPending() ||
        PC.GetWorld()->GetSubsystem<USDBPursuitSubsystem>()->GangActive())
        return ETradeResult::Locked;
    auto& Progress = Wallet(PC);
    const FOffer& Offer = Offers[Row];
    if (Offer.Item >= EItem::SellCar)
    {
        if (auto* Events=USDBStreetEvents::Find(PC))
            return Events->Shop(Offer);
        return ETradeResult::Unavailable;
    }
    if (Progress.Cash < Offer.Price) return ETradeResult::NeedCash;
    switch (Offer.Item)
    {
    case EItem::Food:
        if (!Health->RestoreHealth()) return ETradeResult::Full;
        break;
    case EItem::Armor:
        if (!Health->RefillArmor()) return ETradeResult::Full;
        break;
    case EItem::Repair:
    {
        auto* Car = PC.VehicleDriver->Vehicle.Get();
        if (!Car || PC.VehicleDriver->State != ESDBVehicleDriverState::Driving || Car->GetVelocity().Size() > 30.)
            return ETradeResult::NeedCar;
        auto* Damage = Car->FindComponentByClass<USDBVehicleDamageComponent>();
        if (!Damage || !Damage->Repair()) return ETradeResult::Unavailable;
        break;
    }
    default:
        if (!PC.Weapons->Resupply(Offer.Item == EItem::Pistol ? ESDBWeaponType::Pistol :
            Offer.Item == EItem::Rifle ? ESDBWeaponType::Rifle : ESDBWeaponType::Shotgun))
            return ETradeResult::Full;
        break;
    }
    Progress.Cash -= Offer.Price;
    return ETradeResult::Success;
}
}

bool ASDBPlayerController::IsFreeRoaming() const
{
    return CityMap && CityMap->IsAvailable() && (!Mission || !Mission->HasPresentation());
}
