#include "UI/SDBSettings.h"
#include "UI/SDBHUDLayout.h"
#include "UI/SDBTitleGameMode.h"
#include "Benchmark/SDBBenchmark.h"

#include "GameFramework/PlayerController.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Widgets/SLeafWidget.h"

namespace SDBOptions
{
namespace
{
constexpr int32 Starts[] = {Window, Preset, Volume, Mouse, Count};
using namespace SDBHUD;
constexpr EGlyph Tabs[]={EGlyph::Screen,EGlyph::Layers,EGlyph::Sound,EGlyph::Pad};
constexpr EGlyph Symbols[]={
    EGlyph::Window,EGlyph::Expand,EGlyph::Scale,EGlyph::Gauge,EGlyph::Sync,
    EGlyph::Sliders,EGlyph::View,EGlyph::Shadow,EGlyph::Grid,EGlyph::Sun,EGlyph::Reflect,
    EGlyph::Spark,EGlyph::Leaf,EGlyph::Edges,EGlyph::Aperture,EGlyph::Cube,EGlyph::Mountain,
    EGlyph::Sound,EGlyph::Radar,EGlyph::Mouse,EGlyph::Stick,EGlyph::Invert,EGlyph::Rumble};
static_assert(UE_ARRAY_COUNT(Symbols)==Count);
constexpr EGlyph FooterIcons[]={EGlyph::Return,EGlyph::Undo,EGlyph::Save,EGlyph::Chart};
constexpr const TCHAR* TabNames[]={TEXT("화면"),TEXT("그래픽"),TEXT("일반"),TEXT("조작")};
constexpr const TCHAR* Labels[]={
    TEXT("화면 모드"),TEXT("해상도"),TEXT("렌더링 비율"),TEXT("최대 FPS"),TEXT("수직 동기화"),
    TEXT("품질 프리셋"),TEXT("시야 거리"),TEXT("그림자"),TEXT("텍스처"),TEXT("전역 조명"),TEXT("반사"),
    TEXT("효과"),TEXT("식생"),TEXT("안티앨리어싱"),TEXT("후처리"),TEXT("셰이딩"),TEXT("지형"),
    TEXT("전체 음량"),TEXT("미니맵"),TEXT("마우스 감도"),TEXT("스틱 감도"),TEXT("상하 반전"),TEXT("진동")};
static_assert(UE_ARRAY_COUNT(Labels)==Count);
constexpr int32 VisibleRows=7;
constexpr float ValueCenter=1070;
constexpr float FooterX[]={648,1158,1272,760};

enum class EPrompt { None, Discard, Display, Benchmark, Results };

struct FCanvasSpace
{
    float Zoom;
    FVector2D Origin;
    explicit FCanvasSpace(const FGeometry& G)
    {
        const FVector2D Size = G.GetLocalSize();
        Zoom = FMath::Max(.01, FMath::Min(Size.X / 1920., Size.Y / 1080.));
        Origin = (Size - FVector2D(1920, 1080) * Zoom) * .5;
    }
};

FString FormatSize(FIntPoint Size)
{
    return FString::Printf(TEXT("%d × %d"), Size.X, Size.Y);
}

class SSDBSettingsMenu final : public SLeafWidget
{
    static constexpr float Pitch=84, Left=600, Width=720;
    int32 Rows() const { return FMath::Min(VisibleRows,Starts[Tab+1]-Starts[Tab]); }
    float RowY() const { return 540.f-Rows()*Pitch*.5f; }
    float Bottom() const { return RowY()+Rows()*Pitch+58; }

public:
    SLATE_BEGIN_ARGS(SSDBSettingsMenu) {}
        SLATE_ARGUMENT(APlayerController*, Player)
        SLATE_EVENT(FSimpleDelegate, OnClose)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        PC = Args._Player;
        Settings = PC->GetGameInstance()->GetSubsystem<USDBSettings>();
        Close = Args._OnClose;
        Original = Draft = Settings->Snapshot();
        Run = PC->GetGameInstance()->GetSubsystem<USDBBenchmark>();
        if (Run->Returning())
        {
            SwitchTab(1);
            Run->Acknowledge();
            if (Run->HasReport()) Prompt = EPrompt::Results;
            else Feedback = EGlyph::Cross;
        }
        SetCanTick(true);
        ForceVolatile(true);
    }

    virtual bool SupportsKeyboardFocus() const override { return true; }
    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920, 1080); }

    virtual void Tick(const FGeometry&, double, float) override
    {
        if (Prompt == EPrompt::Display && FPlatformTime::Seconds() >= Deadline && Settings.IsValid())
            Answer(false);
    }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& List,
        int32 Layer, const FWidgetStyle&, bool) const override
    {
        if (!Settings.IsValid() || !Run.IsValid()) return Layer;
        const auto* White = FCoreStyle::Get().GetBrush(TEXT("WhiteBrush"));
        const FCanvasSpace Space(G);
        const FGeometry Canvas = G.MakeChild(FVector2D(1920,1080), FSlateLayoutTransform(Space.Zoom, Space.Origin));
        FHUDLayout UI{Canvas,List,Layer,1.f,1920,1080,CanBlur()};
        FSlateDrawElement::MakeBox(List,Layer,G.ToPaintGeometry(),White,ESlateDrawEffect::None,FLinearColor(.002f,.007f,.02f,.46f));
        if (Prompt==EPrompt::Results)
        {
            UI.Panel(346,220,1228,640,48);
            constexpr EGlyph Columns[]={EGlyph::Gauge,EGlyph::Low,EGlyph::Pad,EGlyph::Layers,EGlyph::Chip,EGlyph::Timer};
            for (int32 I=0; I<6; ++I)
            {
                constexpr const TCHAR* Headings[]={TEXT("평균 FPS"),TEXT("1% Low"),TEXT("게임 ms"),TEXT("렌더 ms"),TEXT("GPU ms"),TEXT("최대 ms")};
                UI.Icon(Columns[I],650+I*157,279,32,Aqua);
                UI.Text(FText::FromString(Headings[I]),650+I*157,320,16,PrimaryColor,true,142,HAlign_Center);
            }
            for (int32 Row=0; Row<4; ++Row)
            {
                const bool All=Row==3;
                const auto& S=All ? Run->Total : Run->Scenes[Row].Stats;
                const float Y=395+Row*94;
                const FLinearColor Color=All ? Deep : PrimaryColor;
                UI.Tile(378,Y-42,1164,84,24,All ? Aqua : Frost);
                if (All) UI.Icon(EGlyph::Chart,465,Y,36,Deep);
                else UI.Text(FText::AsNumber(Row+1),465,Y,20,Color,true,100,HAlign_Center);
                const double Values[]={S.FPS,S.Low,S.Game,S.Render,S.GPU,S.Worst};
                for (int32 I=0; I<6; ++I)
                    if (Values[I]>0)
                        UI.Text(FText::FromString(FString::Printf(TEXT("%.2f"),Values[I])),650+I*157,Y,21,
                            All || I>=2 ? Color : Aqua,true,138,HAlign_Center);
            }
            UI.Icon(EGlyph::Timer,424,787,27);
            UI.Text(FText::FromString(FString::Printf(TEXT("> 20     %d / %d"),Run->Total.Slow,Run->Total.Frames)),455,787,18);
            UI.LabeledButton(EGlyph::Return,TEXT("뒤로"),1485,787,78,true);
            return Layer+6;
        }
        if (Prompt!=EPrompt::None)
        {
            UI.Panel(770,380,380,320,46);
            const EGlyph Subject=Prompt==EPrompt::Display ? EGlyph::Screen : Prompt==EPrompt::Discard ? EGlyph::Trash : EGlyph::Chart;
            const FLinearColor Color=Prompt==EPrompt::Discard ? Danger : Aqua;
            UI.Icon(Subject,960,426,48,Color);
            const TCHAR* Question=Prompt==EPrompt::Display ? TEXT("화면 설정을 유지할까요?") :
                Prompt==EPrompt::Discard ? TEXT("변경 사항을 버릴까요?") : TEXT("성능 측정을 시작할까요?");
            UI.Text(FText::FromString(Question),960,480,20,PrimaryColor,true,342,HAlign_Center);
            UI.MenuHint(960,740);
            if (Prompt==EPrompt::Display)
            {
                const int32 Seconds=FMath::Max(0,FMath::CeilToInt(Deadline-FPlatformTime::Seconds()));
                UI.Text(FText::AsNumber(Seconds),960,518,20,PrimaryColor,true,80,HAlign_Center);
                UI.Capsule(Aqua,850,542,220*Seconds/15.f,3);
            }
            UI.LabeledButton(EGlyph::Return,TEXT("취소"),890,610,100,!bYes);
            UI.LabeledButton(EGlyph::Tick,TEXT("확인"),1030,610,100,bYes,Color);
            return Layer+6;
        }
        const float Top=RowY();
        UI.Panel(572,Top-132,776,Rows()*Pitch+258,48);
        for (int32 I=0; I<4; ++I)
        {
            const float X=Left+I*180;
            UI.Tile(X+5,Top-106,170,80,27,Tab==I ? Aqua : Frost,Tab==I ? PrimaryColor : RimColor);
            UI.Icon(Tabs[I],X+46,Top-66,32,Tab==I ? Deep : PrimaryColor);
            UI.Text(FText::FromString(TabNames[I]),X+113,Top-66,18,Tab==I ? Deep : PrimaryColor,true,88,HAlign_Center);
            if (Tab==I && bTabFocus) UI.Capsule(PrimaryColor,X+66,Top-18,48,4);
        }
        for (int32 I=First; I<First+Rows(); ++I)
        {
            const float Y=Top+(I-First)*Pitch+38;
            const int32 V=Draft.Data[I];
            const bool Active=I==Selected && Hover<0 && !bTabFocus, Locked=Disabled(I);
            const auto Ink=Locked ? PrimaryColor.CopyWithNewOpacity(.46f) : PrimaryColor;
            UI.Tile(Left,Y-38,Width,76,22,Active ? Aqua.CopyWithNewOpacity(.16f) : Frost,Active ? Aqua : FLinearColor::Transparent);
            UI.Icon(Symbols[I],Left+54,Y,36,Active && !Locked ? Aqua : Ink);
            UI.Text(FText::FromString(Labels[I]),Left+90,Y,18,Ink,true,150);
            if (Locked) UI.Icon(EGlyph::Lock,Left+266,Y,22,Ink);
            else
            {
                UI.Icon(EGlyph::Left,Left+266,Y,24,Ink);
                UI.Icon(EGlyph::Right,Left+Width-46,Y,24,Ink);
            }
            if (V!=Original.Data[I] || (I==Resolution && Draft.Size!=Original.Size))
                UI.Capsule(Amber,Left+16,Y-4,8,8);
            constexpr float CX=ValueCenter;
            if (I==Window)
            {
                constexpr EGlyph Modes[]={EGlyph::Expand,EGlyph::Borderless,EGlyph::Window};
                constexpr const TCHAR* Names[]={TEXT("전체 화면"),TEXT("테두리 없는 창"),TEXT("창 모드")};
                UI.Icon(Modes[V],CX-108,Y,30,Ink);
                UI.Text(FText::FromString(Names[V]),CX+20,Y,18,Ink,true,198,HAlign_Center);
            }
            else if (I==Resolution)
                UI.Text(FText::FromString(FormatSize(DisplaySize())),CX,Y,20,Ink,true,320,HAlign_Center);
            else if (I==Limit)
            {
                if (V) UI.Text(FText::AsNumber(FrameLimits[V]),CX,Y,22,Ink,true,140,HAlign_Center);
                else UI.Text(FText::FromString(TEXT("무제한")),CX,Y,18,Ink,true,160,HAlign_Center);
            }
            else if (I>=Preset && I<=Landscape)
            {
                const int32 Level=I==Preset ? Draft.Quality() : V;
                constexpr const TCHAR* Levels[]={TEXT("낮음"),TEXT("중간"),TEXT("높음"),TEXT("에픽")};
                UI.Text(FText::FromString(Level<0 ? TEXT("사용자 지정") : Levels[Level]),CX-72,Y,18,Ink,true,150,HAlign_Center);
                for (int32 N=0; N<4; ++N)
                    UI.Capsule(N<=Level ? Aqua : RimColor,CX+18+N*34,Y-5,28,10);
            }
            else if (Options[I].Max==1)
            {
                UI.Text(FText::FromString(V ? TEXT("켜짐") : TEXT("꺼짐")),CX-95,Y,17,Ink,true,75,HAlign_Center);
                UI.Tile(CX-36,Y-18,72,36,18,V ? Aqua : RimColor);
                UI.Capsule(V ? Deep : PrimaryColor,CX+(V ? 5 : -31),Y-13,26,26);
            }
            else
            {
                const float Fraction=float(V-Options[I].Min)/(Options[I].Max-Options[I].Min);
                UI.Capsule(RimColor,CX-164,Y-4,218,8);
                UI.Capsule(Aqua,CX-164,Y-4,218*Fraction,8);
                UI.Capsule(PrimaryColor,CX-172+218*Fraction,Y-8,16,16);
                UI.Text(FText::FromString(FString::Printf(TEXT("%d%%"),V)),CX+160,Y,19,Ink,true,85,HAlign_Right);
            }
        }
        const int32 NRows=Starts[Tab+1]-Starts[Tab];
        if (NRows>Rows())
        {
            const float Step=(Rows()*Pitch-10)/NRows;
            UI.Capsule(RimColor,1331,Top,4,NRows*Step);
            UI.Capsule(Aqua,1331,Top+(First-Starts[Tab])*Step,4,Rows()*Step);
        }
        constexpr const TCHAR* Keyboard[]={TEXT("Esc 뒤로"),TEXT("R 기본값"),TEXT("F 적용"),TEXT("B 성능 측정")};
        constexpr const TCHAR* Pad[]={TEXT("B 뒤로"),TEXT("Y 기본값"),TEXT("X 적용"),TEXT("LS 성능 측정")};
        constexpr const TCHAR* Dual[]={TEXT("○ 뒤로"),TEXT("△ 기본값"),TEXT("□ 적용"),TEXT("L3 성능 측정")};
        const bool KB=MenuInput==EMenuInput::Keyboard, PS=MenuInput==EMenuInput::DualSense;
        for (int32 B=0; B<(Tab==1 ? 4 : 3); ++B)
            UI.LabeledButton(FooterIcons[B],KB ? Keyboard[B] : PS ? Dual[B] : Pad[B],FooterX[B],Bottom(),82,Hover==B);
        if (!Feedback.IsSet())
            UI.Text(FText::FromString(KB ? TEXT("Q / E  탭 전환") : PS ? TEXT("L1 / R1  탭 전환") : TEXT("LB / RB  탭 전환")),
                960,Bottom(),15,PrimaryColor,true,228,HAlign_Center);
        if (!(Draft==Original)) UI.Capsule(Amber,1299,Bottom()-36,11,11);
        if (Feedback.IsSet())
            UI.Icon(Feedback.GetValue(),960,Bottom(),38,Feedback.GetValue()==EGlyph::Cross ? Danger : Aqua);
        return Layer+6;
    }

    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& Event) override
    {
        ReadMenuKey(Event);
        const auto Key = Event.GetKey();
        const bool Back = Key == EKeys::Escape || Key == EKeys::Gamepad_FaceButton_Right || Key == EKeys::Gamepad_Special_Right || Key == EKeys::F10;
        const bool Accept = Key == EKeys::Enter || Key == EKeys::SpaceBar || Key == EKeys::Gamepad_FaceButton_Bottom;
        const bool Prev = Key == EKeys::Left || Key == EKeys::A || Key == EKeys::Gamepad_DPad_Left || Key == EKeys::Gamepad_LeftStick_Left;
        const bool Next = Key == EKeys::Right || Key == EKeys::D || Key == EKeys::Gamepad_DPad_Right || Key == EKeys::Gamepad_LeftStick_Right;
        if (Prompt != EPrompt::None)
        {
            if (!Event.IsRepeat())
            {
                if (Back) Answer(false);
                else if (Accept) Answer(bYes);
                else if (Prompt != EPrompt::Results && (Prev || Next)) bYes = Next;
            }
        }
        else if (Key == EKeys::Up || Key == EKeys::W || Key == EKeys::Gamepad_DPad_Up || Key == EKeys::Gamepad_LeftStick_Up) Move(-1);
        else if (Key == EKeys::Down || Key == EKeys::S || Key == EKeys::Gamepad_DPad_Down || Key == EKeys::Gamepad_LeftStick_Down) Move(1);
        else if (Prev || Next)
        {
            const int32 Step=Prev ? -1 : 1;
            if (bTabFocus) SwitchTab((Tab+Step+4)%4,true);
            else if (Hover>=0)
            {
                // Visual order is back, optional benchmark, reset, save.
                constexpr int32 Order[]={0,3,1,2};
                int32 Index=0;
                while (Order[Index]!=Hover) ++Index;
                do { Index=(Index+Step+4)%4; } while (Tab!=1 && Order[Index]==3);
                Hover=Order[Index];
            }
            else Change(Step);
        }
        else if (!Event.IsRepeat())
        {
            if (Back) Footer(0);
            else if (Tab == 1 && (Key == EKeys::B || Key == EKeys::Gamepad_LeftThumbstick)) AskBenchmark();
            else if (Key == EKeys::R || Key == EKeys::Gamepad_FaceButton_Top) Footer(1);
            else if (Key == EKeys::F || Key == EKeys::Gamepad_FaceButton_Left) Footer(2);
            else if (Accept)
            {
                if (bTabFocus) bTabFocus=false;
                else if (Hover>=0) Footer(Hover);
                else Change(1);
            }
            else if (Key == EKeys::Q || Key == EKeys::Gamepad_LeftShoulder) SwitchTab((Tab+3)%4);
            else if (Key == EKeys::E || Key == EKeys::Tab || Key == EKeys::Gamepad_RightShoulder) SwitchTab((Tab+1)%4);
        }
        return FReply::Handled();
    }

    virtual FReply OnMouseWheel(const FGeometry&, const FPointerEvent& E) override
    {
        MenuInput=EMenuInput::Keyboard;
        if (Prompt == EPrompt::None) Move(E.GetWheelDelta() > 0 ? -1 : 1);
        return FReply::Handled();
    }

    virtual FReply OnMouseMove(const FGeometry& G, const FPointerEvent& E) override
    {
        if (!E.GetCursorDelta().IsNearlyZero()) Pointer(G, E, false);
        return FReply::Handled();
    }

    virtual FReply OnMouseButtonDown(const FGeometry& G, const FPointerEvent& E) override
    {
        if (E.GetEffectingButton() == EKeys::LeftMouseButton) Pointer(G, E, true);
        return FReply::Handled();
    }

private:
    void Pointer(const FGeometry& G, const FPointerEvent& E, bool Click)
    {
        const FCanvasSpace Space(G);
        MenuInput=EMenuInput::Keyboard;
        const auto P = (G.AbsoluteToLocal(E.GetScreenSpacePosition())-Space.Origin)/Space.Zoom;
        const auto Inside = [&](float X, float Y, float W, float H)
        {
            return P.X >= X && P.X < X+W && P.Y >= Y && P.Y < Y+H;
        };
        Hover = -1;
        bTabFocus=false;
        if (Prompt == EPrompt::Results)
        {
            if (Click && Inside(1446,748,78,78)) Answer(false);
            return;
        }
        if (Prompt!=EPrompt::None)
        {
            for (int32 I=0; I<2; ++I)
                if (Inside(840+I*140,560,100,100))
                {
                    bYes=I==1;
                    if (Click) Answer(bYes);
                    return;
                }
            return;
        }
        for (int32 I=0; I<4; ++I)
            if (Click && Inside(Left+5+I*180,RowY()-106,170,80))
            {
                SwitchTab(I);
                return;
            }
        for (int32 I=First; I<First+Rows(); ++I)
            if (Inside(Left,RowY()+(I-First)*Pitch,Width,76))
            {
                Selected=I;
                if (Click) Change(P.X<ValueCenter ? -1 : 1);
                return;
            }
        for (int32 B=0; B<(Tab==1 ? 4 : 3); ++B)
            if (Inside(FooterX[B]-41,Bottom()-41,82,82))
            {
                Hover=B;
                if (Click) Footer(B);
                return;
            }
    }

    FIntPoint DisplaySize() const
    {
        return Draft.Data[Window] == EWindowMode::WindowedFullscreen ? Settings->Desktop() : Draft.Size;
    }

    bool Disabled(int32 I) const
    {
        return ((I == Window || I == Resolution) && !Settings->CanResize()) ||
            (I == Resolution && Draft.Data[Window] == EWindowMode::WindowedFullscreen);
    }

    void SwitchTab(int32 T, bool Focus=false)
    {
        bTabFocus=Focus;
        Feedback.Reset();
        Hover = -1;
        Tab = T;
        Selected = First = Starts[T];
    }

    void Move(int32 Direction)
    {
        if (Hover>=0 || bTabFocus)
        {
            const bool FromTop=bTabFocus;
            bTabFocus=false;
            Hover=-1;
            if (FromTop && Direction<0) Hover=0;
            else if (!FromTop && Direction>0) bTabFocus=true;
            else Selected=FromTop ? Starts[Tab] : Starts[Tab+1]-1;
        }
        else if (Selected==Starts[Tab] && Direction<0) bTabFocus=true;
        else if (Selected==Starts[Tab+1]-1 && Direction>0) Hover=2;
        else Selected+=Direction;
        First = FMath::Clamp(First, Selected-Rows()+1, FMath::Min(Selected,Starts[Tab+1]-Rows()));
    }

    void Change(int32 Direction)
    {
        if (Disabled(Selected)) return;
        Feedback.Reset();
        int32& V = Draft.Data[Selected];
        const FOption& O = Options[Selected];
        if (Selected == Resolution)
        {
            const auto& Choices = Settings->Sizes();
            const int32 Index = Choices.IndexOfByKey(Draft.Size);
            Draft.Size = Choices[(FMath::Max(Index,0)+Direction+Choices.Num()) % Choices.Num()];
        }
        else if (Selected == Preset)
        {
            const int32 Level = Draft.Quality() < 0 ? 2 : (Draft.Quality()+Direction+4)%4;
            for (int32 I = Distance; I <= Landscape; ++I) Draft.Data[I] = Level;
        }
        else if (O.Step > 1) V = FMath::Clamp(V+Direction*O.Step, O.Min, O.Max);
        else V = (V+Direction+O.Max+1) % (O.Max+1);
    }

    void Footer(int32 Button)
    {
        Feedback.Reset();
        if (Button == 3) { AskBenchmark(); return; }
        if (Button == 0)
        {
            if (Original == Draft) Close.ExecuteIfBound();
            else { Prompt = EPrompt::Discard; bYes = false; }
        }
        else if (Button == 1)
        {
            Draft = Settings->Defaults();
            Feedback = EGlyph::Undo;
        }
        else if (!Original.SameDisplay(Draft))
        {
            Settings->PreviewDisplay(Draft);
            Prompt = EPrompt::Display;
            Deadline = FPlatformTime::Seconds()+15.;
            bYes = true;
        }
        else Save();
    }

    void Save()
    {
        if (Settings->Commit(Draft, *PC.Get()))
        {
            Original = Draft;
            Feedback = EGlyph::Tick;
        }
        else
        {
            if (!Original.SameDisplay(Draft)) Settings->PreviewDisplay(Original);
            Feedback = EGlyph::Cross;
        }
    }


    void AskBenchmark()
    {
        if (!(Draft == Original))
        {
            Feedback = EGlyph::Save;
            return;
        }
        if (!Settings->CanResize())
        {
            Feedback = EGlyph::Lock;
            return;
        }
        Prompt = EPrompt::Benchmark;
        bYes = false;
    }

    void Answer(bool Accept)
    {
        const auto Pending = Prompt;
        const bool Video = Prompt == EPrompt::Display;
        Prompt = EPrompt::None;
        if (Pending == EPrompt::Results) return;
        if (Pending == EPrompt::Benchmark)
        {
            if (!Accept) return;
            UWorld* World = PC->GetWorld();
            Run->Request();
            if (auto* Title = World->GetAuthGameMode<ASDBTitleGameMode>()) Title->StartBenchmark();
            else
            {
                Close.ExecuteIfBound();
                UGameplayStatics::OpenLevel(World,TEXT("/Game/Maps/L_SDB_HanbitOpenWorld"));
            }
            return;
        }
        if (Video && Accept) Save();
        else if (Video)
        {
            Settings->PreviewDisplay(Original);
            Draft.Size = Original.Size;
            Draft.Data[Window] = Original.Data[Window];
            Feedback = EGlyph::Undo;
        }
        else if (Accept) Close.ExecuteIfBound();
    }

    TWeakObjectPtr<APlayerController> PC;
    TWeakObjectPtr<USDBSettings> Settings;
    TWeakObjectPtr<USDBBenchmark> Run;
    FSimpleDelegate Close;
    FValues Original, Draft;
    int32 Tab = 0, First = 0, Selected = 0, Hover = -1;
    bool bYes = false, bTabFocus = false;
    EPrompt Prompt = EPrompt::None;
    double Deadline = 0;
    TOptional<EGlyph> Feedback;
};
}

TSharedRef<SWidget> MakeMenu(APlayerController& PC, FSimpleDelegate Close)
{
    return SNew(SSDBSettingsMenu).Player(&PC).OnClose(Close);
}
}
