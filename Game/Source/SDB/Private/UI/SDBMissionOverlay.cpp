#include "UI/SDBHUDLayout.h"
#include "Missions/SDBMissionComponent.h"
#include "Player/SDBPlayerController.h"
#include "GameFramework/Pawn.h"

namespace SDBHUD
{
void DrawMission(const FHUDLayout& UI, const ASDBPlayerController& PC, const APawn& Pawn)
{
    const auto& M = *PC.Mission;
    const float Center = UI.Width * .5f;
    if (M.IsFailed() || M.HasWon())
    {
        UI.Badge(M.IsFailed() ? EGlyph::Cross : EGlyph::Tick, Center, UI.Height*.38f, M.IsFailed() ? Danger : Aqua, 84);
        return;
    }
    if (M.IsScene())
    {
        const auto* Brush = FCoreStyle::Get().GetBrush(TEXT("WhiteBrush"));
        const float H = UI.Height * .095f;
        UI.Fill(*Brush, FLinearColor::Black, 0, 0, UI.Width, H);
        UI.Fill(*Brush, FLinearColor::Black, 0, UI.Height-H, UI.Width, H);
    }
    else
    {
        FVector Goal;
        const bool Show = M.Marker(Goal);
        const double Meters = Show ? FVector::Dist2D(Goal, Pawn.GetActorLocation()) / 100. : 0.;
        if (M.IsAvailable() && Meters > 85.) return;
        if (Show && Meters > 1.)
        {
            int32 W = 0, H = 0;
            PC.GetViewportSize(W, H);
            FVector2D Screen;
            float X = 0, Y = 0;
            if (W && H && PC.ProjectWorldLocationToScreen(Goal + FVector(0,0,108), Screen, true))
            {
                X = FMath::Clamp(float(Screen.X / W) * UI.Width, 67.f, UI.Width - 67.f);
                Y = FMath::Clamp(float(Screen.Y / H) * UI.Height, 154.f, UI.Height - 178.f);
            }
            else
            {
                FVector Eye;
                FRotator View;
                PC.GetPlayerViewPoint(Eye, View);
                X = FVector::DotProduct(Goal-Eye, View.Quaternion().GetRightVector()) < 0. ? 67.f : UI.Width-67.f;
                Y = UI.Height * .5f;
            }
            UI.GlassPill(X-42,Y-21,84,34);
            UI.Icon(EGlyph::Flag,X-24,Y-4,17,Amber);
            UI.Text(FText::AsNumber(FMath::RoundToInt(Meters)),X+9,Y-4,14,PrimaryColor,true,47,HAlign_Center);
            UI.Capsule(Amber, X-5, Y+18, 10, 10);
        }
    }
}
}
