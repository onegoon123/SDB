#pragma once

#include "CoreMinimal.h"

class ASDBPlayerController;
class ASDBDrivableVehicle;
class USDBHideoutProgress;

namespace SDBRoam
{
    enum class EService : uint8 { Supply, Market, Clinic, Precinct };
    struct FStop
    {
        EService Service;
        const TCHAR* Name;
        FVector Location;
        double Yaw;
    };
    // Sidewalks at the station arcade, grocer, clinic and eastern office.
    inline const FStop Stops[] = {
        {EService::Supply, TEXT("한빛 무기점"), {1520, 1110, 0}, -90},
        {EService::Market, TEXT("역전 편의점"), {-1550, -2020, 0}, 90},
        {EService::Clinic, TEXT("한빛의원"), {-4560, 1070, 0}, -90},
        {EService::Precinct, TEXT("역전 지구대"), {5970, 990, 0}, -90}
    };
    const FStop& ReturnStop(bool bArrest);
    bool PreferDoor(const ASDBPlayerController& PC, const FStop& Stop, const ASDBDrivableVehicle& Car, bool bRight);
    const FStop* Nearby(const ASDBPlayerController& PC);

    enum class EItem : uint8 { Pistol, Rifle, Shotgun, Armor, Repair, Food, SellCar, Outfit, Sedan };
    enum class ETradeResult : uint8 { Success, Unavailable, Locked, NeedCash, NeedCar, Full };
    struct FOffer
    {
        EItem Item;
        int32 Price;
    };
    inline constexpr FOffer Offers[] = {
        {EItem::Pistol, 5000},
        {EItem::Rifle, 10000},
        {EItem::Shotgun, 10000},
        {EItem::Armor, 30000},
        {EItem::Repair, 10000},
        {EItem::Food, 3000},
        {EItem::SellCar, -24000},
        {EItem::Outfit, 18000},
        {EItem::Sedan, 85000}
    };
    constexpr int32 Fine = 10000;
    USDBHideoutProgress& Wallet(const ASDBPlayerController& PC);
    FString Won(int64 Value);
    ETradeResult Trade(ASDBPlayerController& PC, int32 Row);
    TSharedRef<SWidget> MakePauseMenu(ASDBPlayerController& PC, FSimpleDelegate Close,
        FSimpleDelegate Settings, bool bShop);
}
