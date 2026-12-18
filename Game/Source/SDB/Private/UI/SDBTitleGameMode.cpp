#include "UI/SDBTitleGameMode.h"

#include "UI/SDBHUDLayout.h"
#include "UI/SDBSettings.h"
#include "Benchmark/SDBBenchmark.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "MoviePlayer.h"
#include "TimerManager.h"
#include "Widgets/SLeafWidget.h"

namespace SDBFrontEnd
{
namespace
{
float LayoutScale(const FGeometry& Geometry)
{
    const FVector2D Size = Geometry.GetLocalSize();
    return FMath::Max(.01, FMath::Min(Size.X / 1920., Size.Y / 1080.));
}

class SSDBFrontEnd final : public SLeafWidget
{
public:
    DECLARE_DELEGATE_OneParam(FAction, int32);
    SLATE_BEGIN_ARGS(SSDBFrontEnd) {}
        SLATE_EVENT(FAction, OnAction)
        SLATE_ATTRIBUTE(bool, SettingsOpen)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Action = Args._OnAction;
        SettingsOpen = Args._SettingsOpen;
        bTitle = Action.IsBound();
        White = FCoreStyle::Get().GetBrush(TEXT("WhiteBrush"));
        ForceVolatile(true);
        SetClipping(EWidgetClipping::ClipToBounds);
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920, 1080); }
    virtual bool SupportsKeyboardFocus() const override { return bTitle; }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&,
        FSlateWindowElementList& Elements, int32 Layer, const FWidgetStyle&, bool) const override
    {
        const float Scale = LayoutScale(G);
        const float W = G.GetLocalSize().X / Scale;
        const float H = G.GetLocalSize().Y / Scale;
        SDBHUD::FHUDLayout UI{G, Elements, Layer, Scale, W, H, false};
        FSlateDrawElement::MakeBox(Elements, Layer, G.ToPaintGeometry(), White, ESlateDrawEffect::None, FLinearColor::Black);
        if (bTitle)
        {
            if (!SettingsOpen.Get(false)) DrawTitle(UI);
        }
        else
        {
            // MoviePlayer can paint on its loading thread. No world access or game-thread font measurement here.
            const float Phase = FMath::Frac(FPlatformTime::Seconds() * 1.25);
            for (int32 Index = 0; Index < 12; ++Index)
            {
                const float Angle = Index * UE_PI / 6.f;
                FLinearColor Color = SDBHUD::Aqua;
                Color.A = 1.f - FMath::Fmod(Phase + 1.f - Index / 12.f, 1.f) * .90f;
                UI.Capsule(Color, W-100 + 17 * FMath::Cos(Angle), H-92 + 17 * FMath::Sin(Angle), 7, 7);
            }
        }
        return Layer + 6;
    }

    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& Event) override
    {
        SDBHUD::ReadMenuKey(Event);
        const FKey Key = Event.GetKey();
        if (Event.IsRepeat()) return FReply::Handled();
        const bool Down = Key == EKeys::Down || Key == EKeys::S || Key == EKeys::Gamepad_DPad_Down ||
            Key == EKeys::Gamepad_LeftStick_Down || Key == EKeys::Right || Key == EKeys::D ||
            Key == EKeys::Gamepad_DPad_Right || Key == EKeys::Gamepad_LeftStick_Right;
        if (Down || Key == EKeys::Up || Key == EKeys::W || Key == EKeys::Gamepad_DPad_Up ||
            Key == EKeys::Gamepad_LeftStick_Up || Key == EKeys::Left || Key == EKeys::A ||
            Key == EKeys::Gamepad_DPad_Left || Key == EKeys::Gamepad_LeftStick_Left)
        {
            const int32 N = bConfirm ? 2 : 3;
            Selected = (Selected + (Down ? 1 : -1) + N) % N;
        }
        else if (Key == EKeys::Enter || Key == EKeys::SpaceBar || Key == EKeys::Gamepad_FaceButton_Bottom)
        {
            Activate();
        }
        else if (Key == EKeys::Escape || Key == EKeys::Gamepad_FaceButton_Right)
        {
            bConfirm = !bConfirm;
            Selected = 0;
        }
        else return FReply::Unhandled();
        return FReply::Handled();
    }

    virtual FReply OnMouseMove(const FGeometry& G, const FPointerEvent& Event) override
    {
        if (!Event.GetCursorDelta().IsNearlyZero())
        {
            SDBHUD::MenuInput = SDBHUD::EMenuInput::Keyboard;
            const int32 Row = HitRow(G, Event);
            if (Row >= 0) Selected = Row;
        }
        return FReply::Handled();
    }

    virtual FReply OnMouseButtonDown(const FGeometry& G, const FPointerEvent& Event) override
    {
        SDBHUD::MenuInput = SDBHUD::EMenuInput::Keyboard;
        Pressed = Event.GetEffectingButton() == EKeys::LeftMouseButton ? HitRow(G, Event) : -1;
        if (Pressed >= 0) Selected = Pressed;
        return FReply::Handled().SetUserFocus(SharedThis(this));
    }

    virtual FReply OnMouseButtonUp(const FGeometry& G, const FPointerEvent& Event) override
    {
        if (Pressed >= 0 && Event.GetEffectingButton() == EKeys::LeftMouseButton && HitRow(G, Event) == Pressed)
        {
            Selected = Pressed;
            Activate();
        }
        Pressed = -1;
        return FReply::Handled();
    }

private:
    static constexpr float Pitch = 128.f, Side = 106.f;
    float Offset(int32 I) const { return Pitch * (I - (bConfirm ? .5f : 1.f)); }

    int32 HitRow(const FGeometry& G, const FPointerEvent& Event) const
    {
        const FVector2D P = (FVector2D(G.AbsoluteToLocal(Event.GetScreenSpacePosition())) -
            FVector2D(G.GetLocalSize()) * .5) / LayoutScale(G);
        if (FMath::Abs(P.Y) <= Side*.5)
            for (int32 I=0; I<(bConfirm ? 2 : 3); ++I)
                if (FMath::Abs(P.X-Offset(I)) <= Side*.5) return I;
        return -1;
    }

    void Activate()
    {
        if (!bTitle || bCommitted) return;
        if ((!bConfirm && Selected == 2) || (bConfirm && Selected == 0))
        {
            bConfirm = !bConfirm;
            Selected = 0;
            return;
        }
        const int32 Index = bConfirm ? 2 : Selected;
        bCommitted = Index != 1;
        Action.ExecuteIfBound(Index);
    }

    void DrawTitle(const SDBHUD::FHUDLayout& UI) const
    {
        using namespace SDBHUD;
        const float CX=UI.Width*.5f, CY=UI.Height*.5f;
        const float Width=(bConfirm ? Pitch : Pitch*2) + Side + 44;
        UI.Panel(CX-Width*.5f,CY-75,Width,150,54);
        for (int32 I=0; I<(bConfirm ? 2 : 3); ++I)
        {
            const EGlyph Icon = bConfirm ? (I ? EGlyph::Power : EGlyph::Return) :
                I==0 ? EGlyph::Play : I==1 ? EGlyph::Sliders : EGlyph::Power;
            const TCHAR* Label = bConfirm ? (I ? TEXT("종료") : TEXT("취소")) :
                I==0 ? TEXT("시작") : I==1 ? TEXT("설정") : TEXT("종료");
            UI.LabeledButton(Icon,Label,CX+Offset(I),CY,Pressed==I ? Side-7 : Side,Selected==I,
                Icon==EGlyph::Power ? Danger : Aqua);
        }
        UI.MenuHint(CX,CY+114);
    }

    FAction Action;
    TAttribute<bool> SettingsOpen;
    const FSlateBrush* White = nullptr;
    bool bTitle = false;
    bool bConfirm = false;
    bool bCommitted = false;
    int32 Selected = 0;
    int32 Pressed = -1;
};
}

TSharedRef<SWidget> MakeLoadingScreen()
{
    return SNew(SSDBFrontEnd).Visibility(EVisibility::HitTestInvisible);
}
}

ASDBTitleGameMode::ASDBTitleGameMode()
{
    DefaultPawnClass = nullptr;
    HUDClass = nullptr;
    bStartPlayersAsSpectators = true;
    SpectatorClass = nullptr;
}

void ASDBTitleGameMode::BeginPlay()
{
    Super::BeginPlay();
    UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
    APlayerController* PC = GetWorld()->GetFirstPlayerController();
    if (!PC || !Viewport || !FApp::CanEverRender() || IsRunningCommandlet()) return;

    GetGameInstance()->GetSubsystem<USDBSettings>()->Start(*PC);
    Screen = SNew(SDBFrontEnd::SSDBFrontEnd).OnAction_UObject(this, &ThisClass::SelectAction)
        .SettingsOpen_Lambda([this] { return SettingsMenu.IsValid(); });
    Viewport->AddViewportWidgetContent(Screen.ToSharedRef(), 10000);
    PC->SetShowMouseCursor(true);
    PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(Screen).SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
    UE_LOG(LogTemp, Display, TEXT("SDB title shown"));
    if (FApp::IsUnattended() && FParse::Param(FCommandLine::Get(), TEXT("SDBBenchmark")))
        SelectAction(0);
    else if (GetGameInstance()->GetSubsystem<USDBBenchmark>()->Returning()) SelectAction(1);
}

void ASDBTitleGameMode::StartBenchmark()
{
    CloseSettings();
    SelectAction(0);
}

void ASDBTitleGameMode::CloseSettings()
{
    GetWorld()->GetGameViewport()->RemoveViewportWidgetContent(SettingsMenu.ToSharedRef());
    SettingsMenu.Reset();
    GetWorld()->GetFirstPlayerController()->SetInputMode(
        FInputModeUIOnly().SetWidgetToFocus(Screen).SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
}

void ASDBTitleGameMode::SelectAction(int32 Index)
{
    APlayerController* PC = GetWorld()->GetFirstPlayerController();
    if (Index == 1)
    {
        SettingsMenu = SDBOptions::MakeMenu(*PC, FSimpleDelegate::CreateUObject(this, &ThisClass::CloseSettings));
        GetWorld()->GetGameViewport()->AddViewportWidgetContent(SettingsMenu.ToSharedRef(), 10001);
        PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(SettingsMenu).SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
        return;
    }
    if (Index == 2)
    {
        UKismetSystemLibrary::QuitGame(this, PC, EQuitPreference::Quit, false);
        return;
    }

    PC->SetShowMouseCursor(false);
    PC->SetInputMode(FInputModeGameOnly());
    UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
    Viewport->RemoveViewportWidgetContent(Screen.ToSharedRef());
    Screen = SDBFrontEnd::MakeLoadingScreen();
    Viewport->AddViewportWidgetContent(Screen.ToSharedRef(), 10000);
    // Present the cover before blocking travel, including PIE where MoviePlayer is disabled.
    GetWorldTimerManager().SetTimer(TravelTimer, this, &ThisClass::TravelToHanbit, .20f, false);
}

void ASDBTitleGameMode::TravelToHanbit()
{
    if (IsMoviePlayerEnabled())
    {
        FLoadingScreenAttributes Loading;
        Loading.bAutoCompleteWhenLoadingCompletes = true;
        Loading.bMoviesAreSkippable = false;
        Loading.WidgetLoadingScreen = SDBFrontEnd::MakeLoadingScreen();
        GetMoviePlayer()->SetupLoadingScreen(Loading);
    }
    UE_LOG(LogTemp, Display, TEXT("SDB title opening Hanbit: MoviePlayer=%d"), int32(IsMoviePlayerEnabled()));
    UGameplayStatics::OpenLevel(this, TEXT("/Game/Maps/L_SDB_HanbitOpenWorld"));
}

void ASDBTitleGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
    GetWorldTimerManager().ClearTimer(TravelTimer);
    UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
    if (Viewport && SettingsMenu) Viewport->RemoveViewportWidgetContent(SettingsMenu.ToSharedRef());
    SettingsMenu.Reset();
    if (Viewport && Screen) Viewport->RemoveViewportWidgetContent(Screen.ToSharedRef());
    Screen.Reset();
    Super::EndPlay(Reason);
}
