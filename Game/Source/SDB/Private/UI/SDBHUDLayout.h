#pragma once

#include "CoreMinimal.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Layout/Clipping.h"
#include "Layout/Geometry.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateRenderer.h"
#include "Styling/CoreStyle.h"
#include "Types/SlateEnums.h"

class ASDBPlayerController;
class APawn;

namespace SDBHUD
{
enum class EGlyph : uint8
{
    Play, Power, Sliders, Return, Tick, Cross, Undo, Save, Trash, Store, Map, Pin, Base, Badge, Aid,
    Car, Tools, Shirt, Shield, Food, Pistol, Rifle, Shotgun, Chest, Star, Lock, Sound, Mute,
    Screen, Borderless, Window, Expand, Scale, Gauge, Sync, Layers, View, Shadow, Grid, Sun, Reflect,
    Spark, Leaf, Edges, Aperture, Cube, Mountain, Mouse, Stick, Invert, Rumble, Pad, Radar, Left, Right,
    Infinity, Timer, Chip, Low, Chart, Pulse, Wallet, Flag, Cloud, Rain, Moon, Pause, Full
};

bool CanBlur();

// Slate consumes menu input before the gameplay controller sees it.
enum class EMenuInput : uint8 { Keyboard, Gamepad, DualSense };
extern EMenuInput MenuInput;
void ReadMenuKey(const FKeyEvent& Event);

inline const FLinearColor Aqua(.19f, .95f, .81f);
inline const FLinearColor Deep(.006f, .025f, .037f);
inline const FLinearColor Frost(.72f, .91f, 1.f, .085f);
inline const FLinearColor GlassColor(.012f, .033f, .055f, .63f);
inline const FLinearColor OpaqueGlassColor(.020f, .030f, .052f, .93f);
inline const FLinearColor RimColor(.73f, .91f, 1.f, .30f);
inline const FLinearColor PrimaryColor(.94f, .97f, 1.f);
inline const FLinearColor AmmoShadow(.002f, .004f, .008f, .72f);
inline const FLinearColor Amber(1.f, .62f, .23f);
inline const FLinearColor Danger(1.f, .24f, .30f);
inline constexpr float Margin = 32.f;
inline constexpr int32 MapTopLayer = 13;

struct FHUDLayout
{
    const FGeometry& Geometry;
    FSlateWindowElementList& Elements;
    int32 Layer;
    float Scale;
    float Width;
    float Height;
    bool bBlur;

    FGeometry At(float X, float Y, float W, float H) const
    {
        return Geometry.MakeChild(FVector2D(W, H), FSlateLayoutTransform(Scale, FVector2D(X, Y) * Scale));
    }

    void Fill(const FSlateBrush& Brush, FLinearColor Color, float X, float Y, float W, float H) const
    {
        if (W <= 0.f || H <= 0.f) return;
        FSlateDrawElement::MakeBox(Elements, Layer + 4, At(X, Y, W, H).ToPaintGeometry(), &Brush,
            ESlateDrawEffect::None, Color);
    }

    void Capsule(FLinearColor Color, float X, float Y, float W, float H) const
    {
        const FSlateRoundedBoxBrush CapsuleBrush(FLinearColor::White, FMath::Min(W, H) * .5f);
        Fill(CapsuleBrush, Color, X, Y, W, H);
    }

    void BlurPanel(float X, float Y, float W, float H, float Corner, int32 Downsample = 2, float Strength = 7.f) const
    {
        if (!bBlur) return;
        const FGeometry Panel = At(X, Y, W, H);
        const FSlateRect Bounds = Panel.GetRenderBoundingRect();
        const FVector2D Size = Bounds.GetSize();
        const float PanelScale = Panel.GetAccumulatedLayoutTransform().GetScale();
        const float Radius = Corner * PanelScale;
        const FVector4f BlurParams(15.f, Strength, FMath::Max(1.f, float(Size.X / Downsample)),
            FMath::Max(1.f, float(Size.Y / Downsample)));
        const FPaintGeometry Paint(Bounds.GetTopLeft(), Bounds.GetSize(), PanelScale);
        Elements.PushClip(FSlateClippingZone(Panel));
        FSlateDrawElement::MakePostProcessBlur(Elements, Layer + 1, Paint, BlurParams, Downsample, FVector4f(Radius, Radius, Radius, Radius));
        Elements.PopClip();
    }

    void Panel(float X, float Y, float W, float H, float Radius = 28.f) const;
    void GlassPill(float X, float Y, float W, float H) const { Panel(X, Y, W, H, H * .5f); }
    void Tile(float X, float Y, float W, float H, float Radius, FLinearColor Color,
              FLinearColor Edge = FLinearColor::Transparent, int32 Z = 4) const;
    void Icon(EGlyph Shape, float X, float Y, float Size, FLinearColor Color = PrimaryColor, int32 Z = 5) const;
    void Button(EGlyph Shape, float X, float Y, float Size, bool Active, FLinearColor Tint = Aqua) const;
    void LabeledButton(EGlyph Shape, const TCHAR* Label, float X, float Y, float Size, bool Active, FLinearColor Tint = Aqua) const;
    void Interaction(const ASDBPlayerController& PC, EGlyph Shape, const TCHAR* Label, float X, float Y) const;
    void MenuHint(float X, float Y) const;
    void Badge(EGlyph Shape, float X, float Y, FLinearColor Tint = Aqua, float Size = 52.f) const;

    void Text(const FText& Value, float X, float CenterY, float Size, FLinearColor Color = PrimaryColor,
              bool bBold = false, float WidthLimit = 0.f, EHorizontalAlignment Alignment = HAlign_Left,
              bool bShadow = false) const
    {
        if (Value.IsEmpty()) return;
        static const FName Regular(TEXT("Regular"));
        static const FName Bold(TEXT("Bold"));
        FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle(bBold ? Bold : Regular, Size);
        if (bShadow) Font.OutlineSettings = FFontOutlineSettings(1, FLinearColor(0.f, 0.f, 0.f, .60f));
        const float FontScale = Geometry.GetAccumulatedLayoutTransform().GetScale() * Scale;
        const auto Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
        FVector2D TextSize = FVector2D(Measure->Measure(Value, Font, FontScale)) / FontScale;
        if (WidthLimit > 0.f && TextSize.X > WidthLimit)
        {
            Font.Size *= WidthLimit / TextSize.X;
            TextSize = FVector2D(Measure->Measure(Value, Font, FontScale)) / FontScale;
        }
        const double OffsetX = Alignment == HAlign_Right ? TextSize.X : (Alignment == HAlign_Center ? TextSize.X * .5 : 0.0);
        const float Left = X - OffsetX;
        const float Top = CenterY - TextSize.Y * .5;
        if (bShadow)
        {
            const FPaintGeometry Shadow = At(Left, Top + 2.f, TextSize.X, TextSize.Y).ToPaintGeometry();
            FSlateDrawElement::MakeText(Elements, Layer + 4, Shadow, Value, Font, ESlateDrawEffect::None, AmmoShadow);
        }
        const FPaintGeometry Paint = At(Left, Top, TextSize.X, TextSize.Y).ToPaintGeometry();
        FSlateDrawElement::MakeText(Elements, Layer + 5, Paint, Value, Font, ESlateDrawEffect::None, Color);
    }

};

void DrawCityMap(const FHUDLayout& UI, const ASDBPlayerController& PC, const APawn& Pawn);
void DrawMission(const FHUDLayout& UI, const ASDBPlayerController& PC, const APawn& Pawn);
}
