#include "UI/SDBHUDLayout.h"
#include "HAL/IConsoleManager.h"
#include "Player/SDBPlayerController.h"
#if PLATFORM_WINDOWS
#include "GenericPlatform/InputDeviceRegistry.h"
#endif

namespace SDBHUD
{
bool CanBlur()
{
    static const auto* Allow = IConsoleManager::Get().FindConsoleVariable(TEXT("Slate.AllowBackgroundBlurWidgets"));
    static const auto* Fallback = IConsoleManager::Get().FindConsoleVariable(TEXT("Slate.ForceBackgroundBlurLowQualityOverride"));
    return FPlatformMisc::SupportsBackbufferSampling() && (!Allow || Allow->GetInt()) && (!Fallback || !Fallback->GetInt());
}

void FHUDLayout::Tile(float X, float Y, float W, float H, float Radius, FLinearColor Color, FLinearColor Edge, int32 Z) const
{
    if (W <= 0 || H <= 0) return;
    const FSlateRoundedBoxBrush Brush(FLinearColor::White, Radius, Edge, Edge.A > 0 ? 1.2f : 0.f);
    FSlateDrawElement::MakeBox(Elements, Layer+Z, At(X,Y,W,H).ToPaintGeometry(), &Brush, ESlateDrawEffect::None, Color);
}

void FHUDLayout::Panel(float X, float Y, float W, float H, float Radius) const
{
    Tile(X-3,Y+5,W+6,H+4,Radius+3,FLinearColor(0,.005f,.016f,.22f),FLinearColor::Transparent,0);
    BlurPanel(X,Y,W,H,Radius,W*H > 180000.f ? 4 : 2,9.f);
    Tile(X,Y,W,H,Radius,bBlur ? GlassColor : OpaqueGlassColor,RimColor,2);
    const TArray<FSlateGradientStop> Stops{
        FSlateGradientStop(FVector2f(0,0), FLinearColor(.62f,.91f,1.f,.145f)),
        FSlateGradientStop(FVector2f(0,H*.43f), FLinearColor(.16f,.38f,.52f,.036f)),
        FSlateGradientStop(FVector2f(0,H), FLinearColor(.025f,.09f,.14f,.13f))};
    FSlateDrawElement::MakeGradient(Elements,Layer+3,At(X,Y,W,H).ToPaintGeometry(),Stops,Orient_Horizontal,
        ESlateDrawEffect::None,FVector4f(Radius,Radius,Radius,Radius));
    if (W > Radius*2+20)
        Tile(X+Radius,Y,W-Radius*2,1,0.5f,FLinearColor(.88f,.98f,1,.38f),FLinearColor::Transparent,3);
}

void FHUDLayout::Button(EGlyph Shape, float X, float Y, float Size, bool Active, FLinearColor Tint) const
{
    const float R = Size*.5f;
    Tile(X-R,Y-R,Size,Size,Size*.34f,Active ? Tint : Frost,Active ? PrimaryColor : RimColor);
    Icon(Shape,X,Y,Size*.51f,Active ? Deep : PrimaryColor);
}

EMenuInput MenuInput = EMenuInput::Keyboard;

void ReadMenuKey(const FKeyEvent& Event)
{
    MenuInput = Event.GetKey().IsGamepadKey() ? EMenuInput::Gamepad : EMenuInput::Keyboard;
#if PLATFORM_WINDOWS
    if (MenuInput == EMenuInput::Gamepad && Event.GetInputDeviceId().IsValid())
    {
        const auto Device = FInputDeviceRegistry::FindDescriptor(Event.GetInputDeviceId());
        if (Device && Device->HardwareDeviceIdentifier == TEXT("DualSense")) MenuInput = EMenuInput::DualSense;
    }
#endif
}

void FHUDLayout::LabeledButton(EGlyph Shape, const TCHAR* Label, float X, float Y, float Size, bool Active, FLinearColor Tint) const
{
    const float R = Size*.5f;
    const auto Ink = Active ? Deep : PrimaryColor;
    Tile(X-R,Y-R,Size,Size,Size*.30f,Active ? Tint : Frost,Active ? PrimaryColor : RimColor);
    Icon(Shape,X,Y-Size*.125f,Size*.38f,Ink);
    Text(FText::FromString(Label),X,Y+Size*.224f,Size*.165f,Ink,true,Size-10,HAlign_Center);
}

void FHUDLayout::MenuHint(float X, float Y) const
{
    const TCHAR* Keys = MenuInput == EMenuInput::Keyboard ? TEXT("Enter  선택      Esc  뒤로") :
        MenuInput == EMenuInput::DualSense ? TEXT("×  선택      ○  뒤로") : TEXT("A  선택      B  뒤로");
    GlassPill(X-132,Y-21,264,42);
    Text(FText::FromString(Keys),X,Y,15,PrimaryColor,true,238,HAlign_Center);
}

void FHUDLayout::Interaction(const ASDBPlayerController& PC, EGlyph Shape, const TCHAR* Label, float X, float Y) const
{
    const TCHAR* Key = !PC.IsUsingGamepad() ? TEXT("F") : PC.IsUsingDualSense() ? TEXT("△") : TEXT("Y");
    X = FMath::Clamp(X,104.f,Width-104.f);
    Y = FMath::Clamp(Y,38.f,Height-38.f);
    GlassPill(X-92,Y-26,184,52);
    Icon(Shape,X-63,Y,26,Aqua);
    Tile(X-39,Y-16,34,32,9,Aqua);
    Text(FText::FromString(Key),X-22,Y,16,Deep,true,30,HAlign_Center);
    Text(FText::FromString(Label),X+38,Y,16,PrimaryColor,true,72,HAlign_Center);
}

void FHUDLayout::Badge(EGlyph Shape, float X, float Y, FLinearColor Tint, float Size) const
{
    Panel(X-Size*.5f,Y-Size*.5f,Size,Size,Size*.5f);
    Icon(Shape,X,Y,Size*.56f,Tint);
}

// All glyphs use a 24-unit grid. Their centres are also the hit targets on interactive screens.
void FHUDLayout::Icon(EGlyph Shape, float X, float Y, float Size, FLinearColor Color, int32 Z) const
{
    const float Unit = Size/24.f;
    const auto Paint = At(X-Size*.5f,Y-Size*.5f,Size,Size).ToPaintGeometry();
    const auto Path = [&](TArray<FVector2f> P)
    {
        for (auto& V : P) V *= Unit;
        FSlateDrawElement::MakeLines(Elements,Layer+Z,Paint,MoveTemp(P),ESlateDrawEffect::None,Color,true,FMath::Max(1.45f,Unit*1.85f));
    };
    const auto Arc = [&](float CX, float CY, float R, float Start = 0.f, float End = 360.f)
    {
        TArray<FVector2f> P;
        P.Reserve(29);
        for (int32 I=0; I<=28; ++I)
        {
            const float A=FMath::DegreesToRadians(FMath::Lerp(Start,End,I/28.f));
            P.Emplace(CX+R*FMath::Cos(A),CY+R*FMath::Sin(A));
        }
        Path(MoveTemp(P));
    };
    const auto Dot = [&](float CX, float CY, float R)
    {
        Tile(X+(CX-12-R)*Unit,Y+(CY-12-R)*Unit,R*Unit*2,R*Unit*2,R*Unit,Color,FLinearColor::Transparent,Z);
    };
    using G = EGlyph;
    switch (Shape)
    {
    case G::Play: Path({{6,3},{21,12},{6,21},{6,3}}); break;
    case G::Power: Arc(12,13,9,-56,236); Path({{12,1},{12,12}}); break;
    case G::Sliders:
        Path({{2,6},{5,6}}); Arc(8,6,2.5f); Path({{11,6},{22,6}});
        Path({{2,17},{13,17}}); Arc(16,17,2.5f); Path({{19,17},{22,17}}); break;
    case G::Return: Path({{11,4},{3,12},{11,20}}); Path({{3,12},{22,12}}); break;
    case G::Tick: Path({{3,12},{9,18},{21,5}}); break;
    case G::Cross: Path({{4,4},{20,20}}); Path({{4,20},{20,4}}); break;
    case G::Undo: Arc(12,12,9,-155,154); Path({{3,2},{3,9},{10,9}}); break;
    case G::Save: Path({{3,3},{16,3},{21,8},{21,21},{3,21},{3,3}}); Path({{7,21},{7,13},{17,13},{17,21}}); Path({{8,3},{8,8},{15,8},{15,3}}); break;
    case G::Trash: Path({{2,6},{22,6}}); Path({{5,6},{6,21},{18,21},{19,6}}); Path({{8,6},{8,3},{16,3},{16,6}}); Path({{10,10},{10,17}}); Path({{14,10},{14,17}}); break;
    case G::Store: Path({{4,8},{20,8},{21,21},{3,21},{4,8}}); Arc(12,7,4,180,360); break;
    case G::Map: Path({{2,5},{9,2},{15,5},{22,2},{22,19},{15,22},{9,19},{2,22},{2,5}}); Path({{9,2},{9,19}}); Path({{15,5},{15,22}}); break;
    case G::Pin: Arc(12,9,7,-210,30); Path({{6,12.5f},{12,22},{18,12.5f}}); Dot(12,9,2.5f); break;
    case G::Base: Path({{1,11},{12,2},{23,11}}); Path({{4,9},{4,21},{10,21},{10,14},{14,14},{14,21},{20,21},{20,9}}); break;
    case G::Badge:
    case G::Shield: Path({{12,2},{21,6},{20,14},{17,18},{12,22},{7,18},{4,14},{3,6},{12,2}}); if (Shape==G::Badge) Arc(12,11,3); break;
    case G::Aid: Path({{9,2},{15,2},{15,9},{22,9},{22,15},{15,15},{15,22},{9,22},{9,15},{2,15},{2,9},{9,9},{9,2}}); break;
    case G::Car: Path({{2,18},{2,12},{5,5},{19,5},{22,12},{22,18},{2,18}}); Path({{3,11},{21,11}}); Dot(6,14.5f,1.4f); Dot(18,14.5f,1.4f); Path({{5,18},{5,21}}); Path({{19,18},{19,21}}); break;
    case G::Tools: Path({{21,7},{17,11},{13,7},{17,3},{11,3},{9,7},{10,11},{2,19},{5,22},{13,14},{17,15},{21,12},{21,7}}); break;
    case G::Shirt: Path({{8,3},{2,6},{4,12},{7,11},{7,21},{17,21},{17,11},{20,12},{22,6},{16,3}}); Arc(12,3,4,0,180); break;
    case G::Food: Path({{3,2},{3,9},{9,9},{9,2}}); Path({{6,2},{6,22}}); Path({{19,22},{19,2},{16,4},{14,12},{19,12}}); break;
    case G::Pistol: Path({{2,5},{22,5},{22,10},{11,10},{8,20},{3,20},{5,10},{2,10},{2,5}}); Path({{15,10},{14,14},{10,14}}); break;
    case G::Rifle: Path({{1,16},{1,10},{7,10},{9,8},{18,8},{18,12},{7,12},{1,16}}); Path({{18,10},{23,10}}); Path({{9,12},{7,18}}); Path({{13,12},{16,18}}); Path({{9,5},{14,5}}); break;
    case G::Shotgun: Path({{2,19},{7,12},{20,4},{22,7},{10,14},{5,22},{2,19}}); Path({{13,15},{20,11}}); break;
    case G::Chest: Path({{2,20},{2,7},{5,4},{19,4},{22,7},{22,20},{2,20}}); Path({{2,10},{22,10}}); Path({{12,10},{12,15}}); break;
    case G::Star: Path({{12,2},{15,9},{22,9},{17,14},{18,21},{12,17},{6,21},{7,14},{2,9},{9,9},{12,2}}); break;
    case G::Lock: Path({{5,10},{19,10},{19,21},{5,21},{5,10}}); Arc(12,9,5,180,360); Dot(12,15,1.5f); break;
    case G::Mute:
    case G::Sound: Path({{2,9},{6,9},{12,4},{12,20},{6,15},{2,15},{2,9}});
        if (Shape==G::Mute) { Path({{16,9},{22,15}}); Path({{16,15},{22,9}}); }
        else { Arc(12,12,5,-52,52); Arc(12,12,9,-52,52); } break;
    case G::Screen:
    case G::Window:
    case G::Borderless: Path({{2,4},{22,4},{22,18},{2,18},{2,4}});
        if (Shape==G::Screen) { Path({{12,18},{12,22}}); Path({{6,22},{18,22}}); }
        if (Shape==G::Window) Path({{2,8},{22,8}}); break;
    case G::Expand: Path({{3,10},{3,3},{10,3}}); Path({{14,3},{21,3},{21,10}}); Path({{21,14},{21,21},{14,21}}); Path({{10,21},{3,21},{3,14}}); break;
    case G::Scale: Path({{3,10},{3,21},{14,21},{14,10},{3,10}}); Path({{13,3},{21,3},{21,11}}); Path({{10,14},{21,3}}); break;
    case G::Gauge: Arc(12,14,10,151,389); Path({{12,14},{17,8}}); Dot(12,14,2); break;
    case G::Sync: Arc(12,12,9,-160,-16); Arc(12,12,9,20,164); Path({{21,3},{21,10},{14,10}}); Path({{3,21},{3,14},{10,14}}); break;
    case G::Layers: Path({{2,7},{12,2},{22,7},{12,12},{2,7}}); Path({{2,12},{12,17},{22,12}}); Path({{2,17},{12,22},{22,17}}); break;
    case G::View: Path({{1,12},{6,7},{12,5},{18,7},{23,12},{18,17},{12,19},{6,17},{1,12}}); Arc(12,12,3); break;
    case G::Shadow: Arc(12,12,9); Path({{12,3},{12,21}}); Path({{15,5},{15,19}}); Path({{18,7},{18,17}}); break;
    case G::Grid: for (float V : {3.f,9.f,15.f,21.f}) { Path({{V,3},{V,21}}); Path({{3,V},{21,V}}); } break;
    case G::Sun: Arc(12,12,5); for (int I=0; I<8; ++I) { const float A=I*UE_PI/4.f; Dot(12+10*FMath::Cos(A),12+10*FMath::Sin(A),1.3f); } break;
    case G::Reflect: Path({{9,3},{9,21},{2,16},{9,3}}); Path({{15,3},{15,21},{22,16},{15,3}}); break;
    case G::Spark: Path({{10,3},{13,11},{20,13},{13,15},{10,22},{8,15},{1,13},{8,11},{10,3}}); Path({{19,1},{19,8}}); Path({{16,4},{22,4}}); break;
    case G::Leaf: Path({{5,18},{4,12},{8,6},{21,2},{20,14},{15,19},{9,20},{5,18}}); Path({{2,22},{15,9}}); break;
    case G::Edges: Path({{2,15},{8,15},{8,9},{14,9},{14,3},{21,3}}); Path({{6,22},{22,6}}); break;
    case G::Aperture: Arc(12,12,10); for (int I=0; I<6; ++I) { float A=I*UE_PI/3.f; Path({{12+4*FMath::Cos(A),12+4*FMath::Sin(A)},{12+10*FMath::Cos(A+1),12+10*FMath::Sin(A+1)}}); } break;
    case G::Cube: Path({{2,7},{12,2},{22,7},{22,17},{12,22},{2,17},{2,7},{12,12},{22,7}}); Path({{12,12},{12,22}}); break;
    case G::Mountain: Path({{1,20},{10,4},{15,13},{18,9},{23,20},{1,20}}); Path({{6,12},{10,10},{13,12}}); break;
    case G::Mouse: Arc(12,9,7,180,360); Arc(12,15,7,0,180); Path({{5,9},{5,15}}); Path({{19,9},{19,15}}); Path({{12,5},{12,10}}); break;
    case G::Stick: Arc(12,6,4); Path({{12,10},{12,17}}); Path({{8,14},{4,14},{2,21},{22,21},{20,14},{16,14}}); break;
    case G::Invert: Path({{4,8},{8,3},{12,8}}); Path({{8,3},{8,20}}); Path({{12,16},{16,21},{20,16}}); Path({{16,4},{16,21}}); break;
    case G::Rumble: Path({{8,4},{16,4},{16,20},{8,20},{8,4}}); Path({{4,6},{2,12},{4,18}}); Path({{20,6},{22,12},{20,18}}); break;
    case G::Pad: Path({{2,17},{4,7},{7,5},{17,5},{20,7},{22,17},{20,20},{15,15},{9,15},{4,20},{2,17}}); Path({{5,10},{11,10}}); Path({{8,7},{8,13}}); Dot(17,9,1.2f); Dot(15,12,1.2f); break;
    case G::Radar: Arc(12,12,10); Arc(12,12,5,0,270); Path({{12,12},{19,5}}); Dot(7,16,1.5f); break;
    case G::Left: Path({{16,4},{8,12},{16,20}}); break;
    case G::Right: Path({{8,4},{16,12},{8,20}}); break;
    case G::Cloud:
    case G::Rain:
        Arc(6,12,4,90,270); Arc(12,8,6,180,360); Arc(18,12,4,270,450); Path({{6,16},{18,16}});
        if (Shape==G::Rain) for (float I : {7.f,12.f,17.f}) Path({{I,18},{I-2,22}});
        break;
    case G::Full:
        Path({{2,6},{20,6},{20,18},{2,18},{2,6}}); Path({{22,9},{22,15}});
        for (float I : {6.f,11.f,16.f}) Path({{I,9},{I,15}});
        break;
    case G::Moon: Arc(12,12,10,5,265); Arc(20,4,9,83,187); break;
    case G::Pause: Path({{8,4},{8,20}}); Path({{16,4},{16,20}}); break;
    case G::Infinity: Arc(6,12,4.5f,45,315); Arc(18,12,4.5f,-135,135); Path({{9,9},{15,15}}); Path({{9,15},{15,9}}); break;
    case G::Timer: Arc(12,14,8); Path({{12,14},{15,10}}); Path({{9,2},{15,2}}); Path({{12,2},{12,6}}); break;
    case G::Chip: Path({{5,5},{19,5},{19,19},{5,19},{5,5}}); for(float I : {8.f,12.f,16.f}) { Path({{I,1},{I,5}}); Path({{I,19},{I,23}}); Path({{1,I},{5,I}}); Path({{19,I},{23,I}}); } break;
    case G::Low: Path({{2,5},{9,12},{14,8},{22,19},{22,11}}); Path({{14,19},{22,19}}); break;
    case G::Chart: Path({{3,2},{3,21},{22,21}}); Path({{8,17},{8,12}}); Path({{14,17},{14,5}}); Path({{20,17},{20,9}}); break;
    case G::Pulse: Path({{1,12},{6,12},{10,3},{14,21},{18,12},{23,12}}); break;
    case G::Wallet: Path({{21,8},{21,6},{3,6},{3,20},{21,20},{21,16}}); Path({{3,6},{17,2},{17,6}}); Path({{22,10},{15,10},{15,15},{22,15},{22,10}}); break;
    case G::Flag: Path({{5,22},{5,3},{12,3},{14,5},{21,5},{21,15},{14,15},{12,13},{5,13}}); break;
    }
}
}
