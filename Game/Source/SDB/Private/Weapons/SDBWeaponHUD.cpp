#include "Weapons/SDBWeaponHUD.h"
#include "World/SDBStreetEvents.h"
#include "Player/SDBFreeRoam.h"
#include "AI/SDBCityAI.h"
#include "AI/SDBWantedComponent.h"
#include "AI/SDBEnemyComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Player/SDBNavigationComponent.h"
#include "Missions/SDBMissionComponent.h"
#include "UI/SDBHUDLayout.h"
#include "Combat/SDBHealthComponent.h"
#include "Combat/SDBFightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Player/SDBPlayerController.h"
#include "GameFramework/Pawn.h"
#include "Engine/Canvas.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "SceneView.h"
#include "UObject/ConstructorHelpers.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Widgets/SLeafWidget.h"

namespace
{
using namespace SDBHUD;

constexpr float CashRowHeight = 58.f;

void DrawObstruction(UCanvas& Canvas, const FVector2D& Point, float Scale)
{
    // Canvas lines are opaque. Rotate two translucent white tiles around the impact point.
    const FVector2D Size(28.f * Scale, 3.f * Scale);
    const FLinearColor White(1.f, 1.f, 1.f, .75f);
    for (float Angle : {-45.f, 45.f})
    {
        Canvas.K2_DrawTexture(nullptr, Point - Size * .5, Size, FVector2D::ZeroVector,
            FVector2D::UnitVector, White, BLEND_Translucent, Angle);
    }
}

void DrawIncomingStrike(const FHUDLayout& UI, const ASDBPlayerController& PC, const APawn& Pawn)
{
    const double Remaining = PC.Fight->TimeToImpact();
    if (!PC.Fight->IsInStance() || Remaining <= 0.) return;
    const APawn* Source = PC.Fight->IncomingAttacker();
    if (!Source) return;

    // Camera-relative even when the character turns to parry an off-screen swing.
    FVector Eye;
    FRotator View;
    PC.GetPlayerViewPoint(Eye, View);
    const FVector Relative = FRotator(0., View.Yaw, 0.).UnrotateVector(
        Source->GetActorLocation() - Pawn.GetActorLocation()).GetSafeNormal2D();
    const float X = UI.Width * .5f + float(Relative.Y) * 320.f;
    const float Y = UI.Height * .50f - float(Relative.X) * 260.f;
    const FLinearColor Color = Remaining <= USDBFightComponent::PerfectGuardSeconds ? Danger : Amber;
    // Direction and parry window without a gauge or a key legend.
    UI.Capsule(AmmoShadow, X - 7, Y - 7, 14, 14);
    UI.Capsule(Color, X - 5, Y - 5, 10, 10);
}

void DrawWanted(const FHUDLayout& UI, const USDBWantedComponent& Wanted)
{
    if (Wanted.Level == ESDBWantedLevel::Clear) return;
    const int32 Level = static_cast<int32>(Wanted.Level);
    const float Pulse = Wanted.IsSearching() ? .63f + .37f * FMath::Cos(Wanted.GetWorld()->GetTimeSeconds()*5.f) : 1.f;
    const FLinearColor Lit = FLinearColor(1.f,.74f,.17f,Pulse);
    const FLinearColor Dim(.16f,.19f,.23f,.8f);
    const float Top = Margin + CashRowHeight + 9.f;
    UI.GlassPill(UI.Width - Margin - 114.f, Top, 114.f, 38.f);
    for (int32 Index = 0; Index < 3; ++Index)
        UI.Icon(EGlyph::Star,UI.Width-Margin-89.f+Index*32.f,Top+19,24,Index<Level ? Lit : Dim);
}

void DrawHealthBar(const FHUDLayout& UI, const USDBHealthComponent& Health)
{
    const float Fraction=Health.GetMaxHealth()>0.f ? FMath::Clamp(Health.GetHealth()/Health.GetMaxHealth(),0.f,1.f) : 0.f;
    const float Y=UI.Height-Margin-58.f;
    const bool Armor=Health.GetArmor()>0 && Health.MaxArmor>0;
    const auto Color=Fraction<=.25f ? Danger : Aqua;
    UI.Panel(Margin,Y,236,58,22);
    UI.Icon(EGlyph::Pulse,Margin+30,Y+29,28,Color);
    UI.Capsule(RimColor,Margin+55,Y+(Armor ? 18 : 25),162,8);
    UI.Capsule(Color,Margin+55,Y+(Armor ? 18 : 25),162*Fraction,8);
    if (Armor)
    {
        UI.Capsule(RimColor,Margin+55,Y+35,162,6);
        UI.Capsule(FLinearColor(.31f,.66f,1.f),Margin+55,Y+35,162*Health.GetArmor()/Health.MaxArmor,6);
    }
}

void DrawWeaponAmmo(const FHUDLayout& UI, const USDBWeaponComponent& Combat, const USDBWeaponDefinition& Definition)
{
    constexpr float IconWidth=152, IconHeight=76, NumberWidth=60;
    const float X=UI.Width-Margin-266, Y=UI.Height-Margin-94;
    const float Center=X+219;
    UI.Panel(X,Y,266,94,29);
    if (Definition.HUDIcon)
    {
        FSlateBrush Silhouette;
        Silhouette.SetResourceObject(Definition.HUDIcon.Get());
        Silhouette.DrawAs=ESlateBrushDrawType::Image;
        UI.Fill(Silhouette,PrimaryColor,X+14,Y+9,IconWidth,IconHeight);
    }
    else UI.Icon(EGlyph::Pistol,X+90,Y+47,53);
    UI.Capsule(RimColor,X+178,Y+19,1,56);
    const int32 Ammo = Combat.GetAmmo();
    const FLinearColor MagazineColor = Ammo <= Definition.MagazineSize / 4 ? Amber : FLinearColor::White;
    UI.Text(FText::AsNumber(Ammo), Center, Y + 32.f, 30.f, MagazineColor, true, NumberWidth, HAlign_Center, true);
    UI.Text(FText::AsNumber(Combat.GetReserveAmmo()), Center, Y + 70.f, 15.f, PrimaryColor, true, NumberWidth, HAlign_Center, true);
}

class SSDBStatusOverlay : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SSDBStatusOverlay) {}
    SLATE_END_ARGS()

    void Construct(const FArguments&, ASDBWeaponHUD* InHUD)
    {
        HUD = InHUD;
        ForceVolatile(true);
    }

    FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

    int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Elements,
        int32 LayerId, const FWidgetStyle&, bool) const override
    {
        const ASDBWeaponHUD* Owner = HUD.Get();
        if (!Owner || !Owner->bShowHUD || Owner->bShowDebugInfo) return LayerId;
        const APlayerController* Player = Owner->GetOwningPlayerController();
        APawn* Pawn = Player ? Player->GetPawn() : nullptr;
        const FVector2D Size = Geometry.GetLocalSize();
        if (!Pawn || Size.X <= 0.0 || Size.Y <= 0.0) return LayerId;
        const float Scale = FMath::Min3(float(Size.Y / 1080.0), float(Size.X / 930.0), 2.f);
        const FHUDLayout UI{Geometry, Elements, LayerId, Scale, float(Size.X / Scale), float(Size.Y / Scale), CanBlur()};
        PaintStatus(UI, *Player, *Pawn);
        return LayerId + MapTopLayer;
    }

private:
    TWeakObjectPtr<ASDBWeaponHUD> HUD;
    mutable int64 DisplayedCash = -1;
    mutable FText CashText;
    mutable float CashWidth = 172.f;
    mutable FText DeltaText;
    mutable double ChangedAt = -10.;
    mutable bool bGained = false;
    void DrawCash(const FHUDLayout& UI, int64 Cash, double Now) const
    {
        if (Cash != DisplayedCash)
        {
            if (DisplayedCash >= 0)
            {
                bGained = Cash > DisplayedCash;
                ChangedAt = Now;
                DeltaText = FText::FromString((bGained ? TEXT("+") : TEXT("−")) +
                    SDBRoam::Won(FMath::Abs(Cash - DisplayedCash)));
            }
            DisplayedCash = Cash;
            const FString Amount=SDBRoam::Won(Cash);
            CashWidth=FMath::Clamp(100.f+Amount.Len()*17.f,172.f,298.f);
            CashText=FText::FromString(Amount);
        }
        const float T = (Now - ChangedAt) / 2.2;
        if (T >= 0.f && T < 1.f)
        {
            const auto Tint = bGained ? FLinearColor(.32f,1.f,.69f) : Danger;
            UI.Text(DeltaText, UI.Width - Margin - 310.f, Margin + 34.f - 16.f*T, 17.f,
                Tint.CopyWithNewOpacity(FMath::Min(1.f,(1.f-T)*3.f)), true, 222.f, HAlign_Right, true);
        }
        const float W=CashWidth;
        const float Left=UI.Width-Margin-W;
        UI.GlassPill(Left,Margin,W,CashRowHeight);
        UI.Icon(EGlyph::Wallet,Left+33,Margin+29,28,Aqua);
        UI.Text(CashText,UI.Width-Margin-22,Margin+29,21,PrimaryColor,true,W-80,HAlign_Right);
    }

    void DrawInteractions(const FHUDLayout& UI, const ASDBPlayerController& PC) const
    {
        if (PC.IsPaused() || PC.IsMoveInputIgnored() || !PC.GetWorld()->GetGameViewport() ||
            PC.GetWorld()->GetGameViewport()->IgnoreInput()) return;
        if (HUD.IsValid() && HUD->HasDoorPrompt())
        {
            const FVector2D UV=HUD->DoorScreenPosition();
            UI.Interaction(PC,EGlyph::Car,TEXT("탑승"),UV.X*UI.Width,UV.Y*UI.Height);
            return;
        }
        if (!PC.IsFreeRoaming()) return;
        if (auto* Events=USDBStreetEvents::Find(PC))
        {
            using ETarget=USDBStreetEvents::ETarget;
            const auto Target=Events->AimTarget();
            if (Target==ETarget::Bounty)
            {
                UI.GlassPill(UI.Width*.5f-75,UI.Height*.6f,150,48);
                UI.Icon(EGlyph::Radar,UI.Width*.5f-48,UI.Height*.6f+24,25,Amber);
                UI.Text(FText::FromString(SDBRoam::Won(15000)),UI.Width*.5f-24,UI.Height*.6f+24,16,Amber,true,90);
                return;
            }
            if (Target!=ETarget::None)
            {
                if (Target==ETarget::Closed) UI.Badge(EGlyph::Lock,UI.Width*.5f,UI.Height*.61f,Amber);
                else UI.Interaction(PC,EGlyph::Wallet,TEXT("강탈"),UI.Width*.5f,UI.Height*.61f);
                return;
            }
        }
        if (PC.VehicleDriver->IsSeated() && PC.GetWorld()->GetTimeSeconds()-PC.RadioChangedAt<2.)
            UI.Badge(PC.RadioEnabled() ? EGlyph::Sound : EGlyph::Mute,UI.Width*.5f,UI.Height*.8f);
        else if (const auto* Stop=SDBRoam::Nearby(PC))
        {
            const EGlyph Shape=Stop->Service==SDBRoam::EService::Clinic ? EGlyph::Aid :
                Stop->Service==SDBRoam::EService::Precinct ? EGlyph::Badge :
                Stop->Service==SDBRoam::EService::Supply ? EGlyph::Pistol : EGlyph::Food;
            if (Stop->Service==SDBRoam::EService::Precinct) UI.Badge(Shape,UI.Width*.5f,UI.Height*.8f);
            else UI.Interaction(PC,Shape,TEXT("상점"),UI.Width*.5f,UI.Height*.8f);
        }
    }

    void PaintStatus(const FHUDLayout& UI, const APlayerController& Player, APawn& Pawn) const
    {
        const ASDBPlayerController* PC = Cast<ASDBPlayerController>(&Player);
        if (PC && PC->IsPaused() && !(PC->CityMap && PC->CityMap->bMapOpen)) return;
        const USDBHealthComponent* Health=Pawn.FindComponentByClass<USDBHealthComponent>();
        if ((PC && (PC->IsDefeated() || PC->IsArrested())) || (Health && !Health->IsAlive()))
        {
            const bool Arrest=PC && PC->IsArrested();
            UI.Badge(Arrest ? EGlyph::Badge : EGlyph::Aid,UI.Width*.5f,UI.Height*.7f,Arrest ? Amber : Danger,76);
            return;
        }
        if (PC && PC->Mission && PC->Mission->BlocksInput())
        {
            DrawMission(UI, *PC, Pawn);
            return;
        }
        if (PC && PC->CityMap && PC->CityMap->IsAvailable())
        {
            DrawCityMap(UI, *PC, Pawn);
            if (PC->CityMap->bMapOpen) return;
        }
        if (PC && PC->Mission && PC->Mission->HasPresentation()) DrawMission(UI, *PC, Pawn);
        if (const auto* Progress = UGameInstance::GetSubsystem<USDBHideoutProgress>(Player.GetGameInstance()))
            DrawCash(UI, Progress->Cash, Player.GetWorld()->GetTimeSeconds());
        if (PC) DrawInteractions(UI,*PC);
        if (PC && PC->Wanted) DrawWanted(UI, *PC->Wanted);
        if (Health) DrawHealthBar(UI, *Health);
        if (PC && PC->Fight) DrawIncomingStrike(UI, *PC, Pawn);
        const USDBWeaponComponent* Combat = PC ? PC->Weapons.Get() : Player.FindComponentByClass<USDBWeaponComponent>();
        const USDBWeaponDefinition* Definition = Combat ? Combat->GetDefinition() : nullptr;
        if (Definition && Combat->WeaponState != ESDBWeaponState::Holstered)
            DrawWeaponAmmo(UI, *Combat, *Definition);

        if (PC && PC->VehicleDriver && PC->VehicleDriver->IsSeated() &&
            PC->VehicleDriver->ShouldShowBlockedExit())
            UI.Badge(EGlyph::Lock,UI.Width*.5f,UI.Height*.7f,Amber);
    }
};
}

ASDBWeaponHUD::ASDBWeaponHUD()
{
    static ConstructorHelpers::FObjectFinder<UTexture2D> Crosshair(
        TEXT("/Game/UI/CrosshairFreePack/Textures/T_CH001.T_CH001"));
    static ConstructorHelpers::FObjectFinder<UTexture2D> HitMarker(
        TEXT("/Game/UI/CrosshairFreePack/Textures/T_HM_002.T_HM_002"));
    CrosshairTexture = Crosshair.Object;
    HitMarkerTexture = HitMarker.Object;

}

void ASDBWeaponHUD::UpdateBoardingPrompt(const ASDBPlayerController& PC, APawn& Pawn)
{
    const USDBVehicleDriverComponent* Driver = PC.VehicleDriver.Get();
    if (!Driver || Driver->State != ESDBVehicleDriverState::OnFoot || PC.IsDefeated() ||
        USDBVehicleImpactRecoveryComponent::IsRecovering(&Pawn))
    {
        BoardableVehicle.Reset();
        BoardingDoor.Reset();
        NextBoardingQueryAt = 0.0;
        return;
    }

    // The boarding check includes a capsule sweep. Only the projection needs to run every frame.
    const double Now = Pawn.GetWorld()->GetTimeSeconds();
    if (Now >= NextBoardingQueryAt)
    {
        NextBoardingQueryAt = Now + .10;
        bool bRight = false;
        ASDBDrivableVehicle* Candidate = Driver->FindBoardableVehicle(Pawn, bRight);
        if (Candidate != BoardableVehicle.Get() || bRight != bPassengerDoor)
        {
            bPassengerDoor = bRight;
            BoardableVehicle = Candidate;
            BoardingDoor.Reset();
            if (Candidate)
            {
                const FName DoorName(bRight ? TEXT("PassengerFrontDoor") : TEXT("DriverFrontDoor"));
                TInlineComponentArray<UStaticMeshComponent*> Parts(Candidate);
                for (UStaticMeshComponent* Part : Parts)
                {
                    if (Part->GetFName() != DoorName) continue;
                    BoardingDoor = Part;
                    break;
                }
            }
        }
    }

    const ASDBDrivableVehicle* Car = BoardableVehicle.Get();
    if (!Car || Car->IsDriveDisabled() || !Car->IsStopped()) return;
    if (const auto* Stop = SDBRoam::Nearby(PC); Stop && !SDBRoam::PreferDoor(PC,*Stop,*Car,bPassengerDoor)) return;
    const UStaticMeshComponent* Door = BoardingDoor.Get();
    const FVector Anchor = Door ? Door->Bounds.Origin :
        Car->GetActorTransform().TransformPosition((bPassengerDoor ? Car->PassengerDoor : Car->DriverDoor) + FVector(0, 0, 110));
    const FVector Screen = Canvas->Project(Anchor, true);
    const float Scale = FMath::Clamp(Canvas->ClipY / 1080.f, .75f, 2.f);
    const float Size = 56.f * Scale;
    const float X = FMath::RoundToFloat(Screen.X - Size * .5f);
    const float Y = FMath::RoundToFloat(Screen.Y - Size * .5f);
    if (Screen.Z <= 0.0 || X < 0.f || Y < 0.f || X + Size > Canvas->ClipX || Y + Size > Canvas->ClipY) return;

    DoorUV = FVector2D(Screen.X / Canvas->ClipX, Screen.Y / Canvas->ClipY);
    bDoorPrompt = true;
}

void ASDBWeaponHUD::DrawCrosshair(const FVector2D& Center, float UIScale, float SpreadDegrees, const FLinearColor& Color)
{
    if (!CrosshairTexture) return;

    // Project the same cone half-angle used for the shot through the current view.
    FVector2D Gap(2.0 * UIScale, 2.0 * UIScale);
    if (const FSceneView* View = Canvas->SceneView; View && View->IsPerspectiveProjection())
    {
        const FMatrix& Projection = View->ViewMatrices.GetViewToClip();
        const double Radius = .5 * FMath::Tan(FMath::DegreesToRadians(SpreadDegrees)) / Canvas->GetDPIScale();
        Gap.X = FMath::Max(Gap.X, Radius * View->UnscaledViewRect.Width() * Projection.M[0][0]);
        Gap.Y = FMath::Max(Gap.Y, Radius * View->UnscaledViewRect.Height() * Projection.M[1][1]);
    }

    // T_CH001 is a 256px atlas with four isolated arms. Scale their length and width independently.
    constexpr float AtlasSize = 256.f;
    constexpr float ArmPixels = 100.f;
    constexpr float CrossPixels = 56.f;
    constexpr float CrossOffset = (AtlasSize - CrossPixels) * .5f;
    constexpr float FarArmOffset = AtlasSize - ArmPixels;
    const double ArmSize = 11.25 * UIScale;
    const double ArmLength = 20.0 * UIScale;
    const double ArmWidth = ArmSize * CrossPixels / ArmPixels;
    const auto DrawArm = [&](double X, double Y, double Width, double Height, float U, float V, float USize, float VSize)
    {
        DrawTexture(CrosshairTexture, X, Y, Width, Height, U / AtlasSize, V / AtlasSize,
            USize / AtlasSize, VSize / AtlasSize, Color);
    };
    DrawArm(Center.X - Gap.X - ArmLength, Center.Y - ArmWidth * .5, ArmLength, ArmWidth,
        0.f, CrossOffset, ArmPixels, CrossPixels);
    DrawArm(Center.X + Gap.X, Center.Y - ArmWidth * .5, ArmLength, ArmWidth,
        FarArmOffset, CrossOffset, ArmPixels, CrossPixels);
    DrawArm(Center.X - ArmWidth * .5, Center.Y - Gap.Y - ArmLength, ArmWidth, ArmLength,
        CrossOffset, 0.f, CrossPixels, ArmPixels);
    DrawArm(Center.X - ArmWidth * .5, Center.Y + Gap.Y, ArmWidth, ArmLength,
        CrossOffset, FarArmOffset, CrossPixels, ArmPixels);
}

void ASDBWeaponHUD::DrawHitMarker(const FVector2D& Center, float UIScale, double LastHitTime, bool bEnemyKilled)
{
    constexpr double HoldSeconds = .06;
    constexpr double VisibleSeconds = .20;
    const double Age = GetWorld()->GetTimeSeconds() - LastHitTime;
    if (!HitMarkerTexture || LastHitTime < 0.0 || Age < 0.0 || Age >= VisibleSeconds) return;

    const float Size = 48.f * UIScale;
    FLinearColor Color = bEnemyKilled ? FLinearColor::Red : FLinearColor::White;
    Color.A = 1.0 - FMath::SmoothStep(HoldSeconds, VisibleSeconds, Age);
    DrawTexture(HitMarkerTexture, Center.X - Size * .5f, Center.Y - Size * .5f,
        Size, Size, 0.f, 0.f, 1.f, 1.f, Color);
}

void ASDBWeaponHUD::DrawPoliceMarkers(const ASDBPlayerController& PC, const APawn& Pawn)
{
    if (!PC.Wanted || PC.Wanted->Level == ESDBWantedLevel::Clear) return;
    const float Scale = FMath::Clamp(Canvas->ClipY / 1080.f, .75f, 2.f);
    for (const auto& Officer : PC.Wanted->GetOfficers())
    {
        if (!Officer.IsValid() || Officer->GetEnemyState() == ESDBEnemyState::Defeated) continue;
        const FVector Position = Officer->GetOwner()->GetActorLocation();
        const FVector Screen = Canvas->Project(Position + FVector(0, 0, 119), true);
        if (Screen.Z <= 0. || Screen.X < 0. || Screen.X > Canvas->ClipX || Screen.Y < 0. || Screen.Y > Canvas->ClipY)
            continue;
        if (FVector::DistSquared(Position, Pawn.GetActorLocation()) > FMath::Square(4200.) || !Officer->CanSee(Pawn))
            continue;
        const FLinearColor Color(.18f, .62f, 1.f);
        for (float Side : {-1.f, 1.f})
        {
            const float X = Screen.X + Side * 8.f * Scale;
            DrawLine(X, Screen.Y, Screen.X, Screen.Y + 5.f * Scale, AmmoShadow, 5.f * Scale);
            DrawLine(X, Screen.Y, Screen.X, Screen.Y + 5.f * Scale, Color, 2.5f * Scale);
        }
    }
}

void ASDBWeaponHUD::DrawHUD()
{
    Super::DrawHUD();
    bDoorPrompt = false;
    if (!Canvas || !PlayerOwner) return;
    if (!StatusOverlay)
    {
        if (ULocalPlayer* LocalPlayer = PlayerOwner->GetLocalPlayer(); LocalPlayer && LocalPlayer->ViewportClient)
        {
            StatusPlayer = LocalPlayer;
            StatusOverlay = SNew(SSDBStatusOverlay, this).Visibility(EVisibility::HitTestInvisible);
            LocalPlayer->ViewportClient->AddViewportWidgetForPlayer(LocalPlayer, StatusOverlay.ToSharedRef(), 5);
        }
    }

    APawn* Pawn = PlayerOwner->GetPawn();
    if (!Pawn || Canvas->ClipX <= 0.f || Canvas->ClipY <= 0.f) return;
    if (const USDBHealthComponent* Health = Pawn->FindComponentByClass<USDBHealthComponent>(); Health && !Health->IsAlive()) return;
    const ASDBPlayerController* PC = Cast<ASDBPlayerController>(PlayerOwner);
    if (PC && (PC->IsArrested() || (PC->Mission && PC->Mission->BlocksInput()) || (PC->CityMap && PC->CityMap->bMapOpen))) return;
    if (PC && !bShowDebugInfo) DrawPoliceMarkers(*PC, *Pawn);
    if (PC && PC->Wanted && PC->Wanted->IsStunned()) return;
    if (PC && !bShowDebugInfo) UpdateBoardingPrompt(*PC, *Pawn);
    const USDBWeaponComponent* Combat = PC ? PC->Weapons.Get() : PlayerOwner->FindComponentByClass<USDBWeaponComponent>();
    if (!Combat || !Combat->GetDefinition() || Combat->WeaponState == ESDBWeaponState::Holstered) return;

    const USDBVehicleDriverComponent* Driver = PC ? PC->VehicleDriver.Get() : nullptr;
    const ESDBVehicleDriverState DriverState = Driver ? Driver->State : ESDBVehicleDriverState::OnFoot;
    const bool bOnFoot = DriverState == ESDBVehicleDriverState::OnFoot && !USDBVehicleImpactRecoveryComponent::IsRecovering(Pawn);
    const bool bDriving = Driver && Driver->IsSeated();
    const FVector2D Center(Canvas->ClipX * .5f, Canvas->ClipY * .5f);
    const float ReticleScale = FMath::Clamp(Canvas->ClipY / 1080.f, .75f, 2.f);
    if (bOnFoot || (bDriving && Combat->IsAiming()))
    {
        FVector Impact;
        if (Combat->GetAimObstruction(Impact))
        {
            const FVector Screen = Canvas->Project(Impact, true);
            const float MarginPx = 20.f * ReticleScale;
            const bool bVisible = Screen.Z > 0. && Screen.X >= MarginPx && Screen.X <= Canvas->ClipX - MarginPx &&
                Screen.Y >= MarginPx && Screen.Y <= Canvas->ClipY - MarginPx;
            const FVector2D Point = bVisible ? FVector2D(Screen.X, Screen.Y) : Center;
            if (FVector2D::Distance(Point, Center) > 46.f * ReticleScale)
                DrawCrosshair(Center, ReticleScale, Combat->GetSpreadDegrees(), FLinearColor::White);
            DrawObstruction(*Canvas, Point, ReticleScale);
        }
        else
        {
            const FLinearColor Color = Combat->WeaponState == ESDBWeaponState::Ready ? FLinearColor::White : Amber;
            DrawCrosshair(Center, ReticleScale, Combat->GetSpreadDegrees(), Color);
        }
    }
    if (bOnFoot || bDriving)
        DrawHitMarker(Center, ReticleScale, Combat->GetLastConfirmedHitTime(),
            Combat->GetLastHitConfirmation() == ESDBHitConfirmation::EnemyKilled);
}

void ASDBWeaponHUD::EndPlay(const EEndPlayReason::Type Reason)
{
    if (ULocalPlayer* LocalPlayer = StatusPlayer.Get(); StatusOverlay && LocalPlayer && LocalPlayer->ViewportClient)
        LocalPlayer->ViewportClient->RemoveViewportWidgetForPlayer(LocalPlayer, StatusOverlay.ToSharedRef());
    StatusOverlay.Reset();
    StatusPlayer.Reset();
    Super::EndPlay(Reason);
}
