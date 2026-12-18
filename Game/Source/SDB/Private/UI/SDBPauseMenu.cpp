#include "Player/SDBFreeRoam.h"
#include "World/SDBStreetEvents.h"
#include "Player/SDBPlayerController.h"
#include "Player/SDBNavigationComponent.h"
#include "AI/SDBCityAI.h"
#include "Combat/SDBHealthComponent.h"
#include "Engine/World.h"
#include "Kismet/KismetSystemLibrary.h"
#include "UI/SDBHUDLayout.h"
#include "Widgets/SLeafWidget.h"

namespace SDBRoam
{
namespace
{
using namespace SDBHUD;
enum class EPage { Home, Shop, Places, Quit };
constexpr EGlyph HomeRows[] = {EGlyph::Play, EGlyph::Store, EGlyph::Map, EGlyph::Sliders, EGlyph::Power};
constexpr const TCHAR* HomeLabels[] = {TEXT("계속"), TEXT("상점"), TEXT("목적지"), TEXT("설정"), TEXT("종료")};
constexpr const TCHAR* ItemLabels[] = {TEXT("권총 탄약"), TEXT("소총 탄약"), TEXT("산탄총 탄약"), TEXT("방탄복"),
    TEXT("차량 수리"), TEXT("음식"), TEXT("차량 판매"), TEXT("의상"), TEXT("세단 구매")};
static_assert(UE_ARRAY_COUNT(ItemLabels)==UE_ARRAY_COUNT(Offers));
constexpr EGlyph Items[] = {EGlyph::Pistol, EGlyph::Rifle, EGlyph::Shotgun, EGlyph::Shield, EGlyph::Tools,
    EGlyph::Food, EGlyph::Car, EGlyph::Shirt, EGlyph::Car};
static_assert(UE_ARRAY_COUNT(Items)==UE_ARRAY_COUNT(Offers));
constexpr EGlyph Places[] = {EGlyph::Base, EGlyph::Pistol, EGlyph::Food, EGlyph::Aid, EGlyph::Badge};
static_assert(UE_ARRAY_COUNT(Places)==UE_ARRAY_COUNT(Stops)+1);
constexpr float Pitch=118, Side=96, Left=714, Width=492, Row=72;
struct FSpace
{
    float Zoom;
    FVector2D Offset;
    explicit FSpace(const FGeometry& G)
    {
        const auto S = G.GetLocalSize();
        Zoom = FMath::Max(.01, FMath::Min(S.X / 1920., S.Y / 1080.));
        Offset = (FVector2D(S) - FVector2D(1920,1080) * Zoom) * .5;
    }
};

class SSDBPause : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SSDBPause) {}
        SLATE_ARGUMENT(ASDBPlayerController*, Player)
        SLATE_EVENT(FSimpleDelegate, Close)
        SLATE_EVENT(FSimpleDelegate, Settings)
        SLATE_ARGUMENT(bool, Shop)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        PC = Args._Player;
        MenuInput = !PC->IsUsingGamepad() ? EMenuInput::Keyboard :
            PC->IsUsingDualSense() ? EMenuInput::DualSense : EMenuInput::Gamepad;
        Close = Args._Close;
        Settings = Args._Settings;
        if (Args._Shop)
        {
            Page = EPage::Shop;
            const auto* Stop = Nearby(*PC);
            if (Stop && Stop->Service != EService::Supply) Selected = int32(EItem::Food);
            HomeIndex = 1;
        }
        ForceVolatile(true);
    }
    virtual bool SupportsKeyboardFocus() const override { return true; }
    virtual FVector2D ComputeDesiredSize(float) const override { return {1920,1080}; }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& List,
        int32 Layer, const FWidgetStyle&, bool) const override
    {
        if (!PC.IsValid()) return Layer;
        const auto& State = Wallet(*PC);
        const FSpace Space(G);
        const auto* White = FCoreStyle::Get().GetBrush(TEXT("WhiteBrush"));
        FSlateDrawElement::MakeBox(List, Layer, G.ToPaintGeometry(), White, ESlateDrawEffect::None,
            FLinearColor(.002f,.009f,.021f,.43f));
        const FGeometry Canvas = G.MakeChild(FVector2D(1920,1080), FSlateLayoutTransform(Space.Zoom, Space.Offset));
        FHUDLayout UI{Canvas,List,Layer,1.f,1920,1080,CanBlur()};
        if (Dock())
        {
            const float Half=Pitch*Count()*.5f+10;
            UI.Panel(960-Half,470,Half*2,140,48);
            for (int32 I=0; I<Count(); ++I)
            {
                const EGlyph Shape=Page==EPage::Home ? HomeRows[I] : I ? EGlyph::Power : EGlyph::Return;
                const TCHAR* Label = Page==EPage::Home ? HomeLabels[I] : I ? TEXT("종료") : TEXT("취소");
                UI.LabeledButton(Shape,Label,Center(I),540,Side,I==Selected,Shape==EGlyph::Power ? Danger : Aqua);
            }
            UI.MenuHint(960,650);
            return Layer+6;
        }

        const bool Shop=Page==EPage::Shop;
        const float Top=ListTop();
        UI.Panel(Left-22,Top-112,Width+44,Row*Count()+130,42);
        UI.Button(EGlyph::Return,Left+32,Top-57,60,false);
        UI.Icon(Shop ? EGlyph::Store : EGlyph::Map,Left+102,Top-57,30,Aqua);
        UI.Text(FText::FromString(Shop ? TEXT("상점") : TEXT("목적지")),Left+133,Top-57,21,PrimaryColor,true);
        UI.MenuHint(960,Top+Row*Count()+55);
        if (Shop)
        {
            UI.Text(FText::FromString(Won(State.Cash)),Left+Width-12,Top-57,23,Aqua,true,212,HAlign_Right);
        }
        const auto* Events = PC->FindComponentByClass<USDBStreetEvents>();
        const auto* Site = Shop ? nullptr : Starter();
        for (int32 I=0; I<Count(); ++I)
        {
            const float Y=Top+I*Row+32;
            const bool Active=Selected==I;
            const FLinearColor Tint=Active ? Deep : PrimaryColor;
            UI.Tile(Left,Y-32,Width,64,20,Active ? Aqua : Frost,Active ? PrimaryColor : FLinearColor::Transparent);
            UI.Icon(Shop ? Items[I] : Places[I],Left+44,Y,36,Tint);
            const TCHAR* Label=Shop ? ItemLabels[I] : I ? Stops[I-1].Name : TEXT("초급 아지트");
            UI.Text(FText::FromString(Label),Left+82,Y,18,Tint,true,Shop ? 145 : 208);
            if (Shop)
            {
                const auto& Offer=Offers[I];
                const bool Owned=Events && ((Offer.Item==EItem::Outfit && Events->HasOutfit()) ||
                    (Offer.Item==EItem::Sedan && Events->HasCar()));
                if (Owned) UI.Icon(EGlyph::Tick,Left+Width-46,Y,30,Tint);
                else
                {
                    const bool Sell=Offer.Price<0;
                    const FString Amount=(Sell ? TEXT("+") : TEXT("")) + Won(FMath::Abs(Offer.Price));
                    UI.Text(FText::FromString(Amount),Left+Width-32,Y,20,Active ? Deep : Sell ? Aqua : PrimaryColor,true,214,HAlign_Right);
                }
                if (Active && Result.IsSet())
                {
                    EGlyph Outcome=EGlyph::Cross;
                    switch (Result.GetValue())
                    {
                    case ETradeResult::Success: Outcome=EGlyph::Tick; break;
                    case ETradeResult::NeedCash: Outcome=EGlyph::Wallet; break;
                    case ETradeResult::NeedCar: Outcome=EGlyph::Car; break;
                    case ETradeResult::Locked: Outcome=EGlyph::Lock; break;
                    case ETradeResult::Full: Outcome=EGlyph::Full; break;
                    case ETradeResult::Unavailable: break;
                    }
                    const bool Success=Result.GetValue()==ETradeResult::Success;
                    UI.Tile(Left+233,Y-19,38,38,19,Deep);
                    UI.Icon(Outcome,Left+252,Y,24,Success ? Aqua : Danger);
                    if (!Success && Outcome!=EGlyph::Cross) UI.Icon(EGlyph::Cross,Left+286,Y,17,Deep);
                }
                else if (Offer.Item==EItem::Food || Offer.Item==EItem::Armor)
                {
                    if (const auto* Health=PC->GetPawn() ? PC->GetPawn()->FindComponentByClass<USDBHealthComponent>() : nullptr)
                    {
                        const int32 Value=FMath::RoundToInt(Offer.Item==EItem::Food ? Health->GetHealth() : Health->GetArmor());
                        UI.Text(FText::AsNumber(Value),Left+232,Y,17,Tint,true,60);
                    }
                }
            }
            else if ((I || Site) && PC->GetPawn())
            {
                const FVector Target=I ? Stops[I-1].Location : Site->GetActorLocation();
                const int32 Meters=FMath::RoundToInt(FVector::Dist2D(Target,PC->GetPawn()->GetActorLocation())/100.);
                UI.Text(FText::AsNumber(Meters),Left+Width-82,Y,19,Tint,true,180,HAlign_Right);
                UI.Icon(EGlyph::Pin,Left+Width-43,Y,27,Tint);
            }
            else UI.Icon(EGlyph::Lock,Left+Width-43,Y,26,Tint);
        }
        return Layer+6;
    }

    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& E) override
    {
        ReadMenuKey(E);
        const FKey K = E.GetKey();
        if (K==EKeys::Up || K==EKeys::W || K==EKeys::Gamepad_DPad_Up || K==EKeys::Gamepad_LeftStick_Up || (Dock() && (K==EKeys::Left || K==EKeys::A || K==EKeys::Gamepad_DPad_Left || K==EKeys::Gamepad_LeftStick_Left))) Move(-1);
        else if (K==EKeys::Down || K==EKeys::S || K==EKeys::Gamepad_DPad_Down || K==EKeys::Gamepad_LeftStick_Down || (Dock() && (K==EKeys::Right || K==EKeys::D || K==EKeys::Gamepad_DPad_Right || K==EKeys::Gamepad_LeftStick_Right))) Move(1);
        else if (!E.IsRepeat())
        {
            if (K==EKeys::Enter || K==EKeys::SpaceBar || K==EKeys::Gamepad_FaceButton_Bottom) Choose();
            else if (K==EKeys::Escape || K==EKeys::Gamepad_FaceButton_Right || K==EKeys::Gamepad_Special_Right) Back();
        }
        return FReply::Handled();
    }
    virtual FReply OnMouseMove(const FGeometry& G, const FPointerEvent& E) override
    {
        if (!E.GetCursorDelta().IsNearlyZero()) { MenuInput=EMenuInput::Keyboard; Hover(G,E); }
        return FReply::Handled();
    }
    virtual FReply OnMouseButtonDown(const FGeometry& G, const FPointerEvent& E) override
    {
        MenuInput=EMenuInput::Keyboard;
        if (E.GetEffectingButton()==EKeys::RightMouseButton) Back();
        else if (E.GetEffectingButton()==EKeys::LeftMouseButton)
        {
            const FSpace Space(G);
            const FVector2D P = (FVector2D(G.AbsoluteToLocal(E.GetScreenSpacePosition()))-Space.Offset)/Space.Zoom;
            if (!Dock() && FMath::Abs(P.X-Left-32)<=30 && FMath::Abs(P.Y-ListTop()+57)<=30) Back();
            else if (Hover(G,E)) Choose();
        }
        return FReply::Handled();
    }
private:
    TWeakObjectPtr<ASDBPlayerController> PC;
    FSimpleDelegate Close, Settings;
    EPage Page = EPage::Home;
    int32 Selected = 0, HomeIndex = 0;
    TOptional<ETradeResult> Result;

    int32 Count() const
    {
        switch (Page)
        {
        case EPage::Home: return UE_ARRAY_COUNT(HomeRows);
        case EPage::Shop: return UE_ARRAY_COUNT(Offers);
        case EPage::Places: return UE_ARRAY_COUNT(Stops)+1;
        default: return 2;
        }
    }
    ASDBHideout* Starter() const
    {
        const APawn* Pawn = PC->GetPawn();
        ASDBHideout* Best = nullptr;
        if (Pawn)
            for (const auto& Weak : PC->GetWorld()->GetSubsystem<USDBPursuitSubsystem>()->GetHideouts())
                if (auto* Site = Weak.Get(); Site && !Site->IsLooted() && Site->CashReward == 30000 &&
                    (!Best || Pawn->GetDistanceTo(Site) < Pawn->GetDistanceTo(Best))) Best = Site;
        return Best;
    }
    void Move(int32 Delta)
    {
        Selected = (Selected+Delta+Count())%Count();
        Result.Reset();
    }
    bool Dock() const { return Page==EPage::Home || Page==EPage::Quit; }
    float Center(int32 I) const { return 960+Pitch*(I-(Count()-1)*.5f); }
    float ListTop() const { return 587-Row*Count()*.5f; }
    bool Hover(const FGeometry& G, const FPointerEvent& E)
    {
        const FSpace Space(G);
        const FVector2D P=(FVector2D(G.AbsoluteToLocal(E.GetScreenSpacePosition()))-Space.Offset)/Space.Zoom;
        for (int32 I=0; I<Count(); ++I)
        {
            const bool Inside=Dock() ? FMath::Abs(P.X-Center(I))<=Side*.5 && FMath::Abs(P.Y-540)<=Side*.5 :
                P.X>=Left && P.X<Left+Width && FMath::Abs(P.Y-ListTop()-I*Row-32)<=32;
            if (!Inside) continue;
            if (I!=Selected) Move(I-Selected);
            return true;
        }
        return false;
    }
    void Back()
    {
        if (Page == EPage::Home) { Close.ExecuteIfBound(); return; }
        Page = EPage::Home;
        Selected = HomeIndex;
        Result.Reset();
    }
    void Choose()
    {
        if (!PC.IsValid()) return;
        switch (Page)
        {
        case EPage::Home:
            HomeIndex = Selected;
            if (Selected==0) { Close.ExecuteIfBound(); return; }
            if (Selected==3) { Settings.ExecuteIfBound(); return; }
            Page = Selected==1 ? EPage::Shop : Selected==2 ? EPage::Places : EPage::Quit;
            Selected = 0;
            break;
        case EPage::Shop:
            Result=Trade(*PC,Selected);
            break;
        case EPage::Places:
            if (Selected) PC->CityMap->SetDestination(Stops[Selected-1].Location);
            else if (auto* Site = Starter()) PC->CityMap->SetDestination(Site->GetActorLocation());
            else return;
            Close.ExecuteIfBound();
            break;
        case EPage::Quit:
            if (Selected) UKismetSystemLibrary::QuitGame(PC.Get(),PC.Get(),EQuitPreference::Quit,false);
            else Back();
            break;
        default: Back(); break;
        }
    }
};
}

TSharedRef<SWidget> MakePauseMenu(ASDBPlayerController& PC, FSimpleDelegate Close, FSimpleDelegate Settings, bool bShop)
{
    return SNew(SSDBPause).Player(&PC).Close(Close).Settings(Settings).Shop(bShop);
}
}
