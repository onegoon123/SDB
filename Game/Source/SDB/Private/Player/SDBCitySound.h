#pragma once

#include "CoreMinimal.h"

class ASDBPlayerController;
class UAudioComponent;

/** Player-local synth. Short effects and the continuous city bed have independent queues. */
struct FSDBCitySound
{
    enum class ECue { Hit, Block, Heavy, Horn, Cash, Clear };
    void Tick(ASDBPlayerController& PC);
    void Play(ASDBPlayerController& PC, ECue Cue);
    bool bRadio = false;
private:
    TWeakObjectPtr<UAudioComponent> Bed, Effect;
    double StopAt = 0., LastHorn = -1.;
    int64 Frame = 0;
    float Station = 0, Avenue = 0, StationMix = 0, RoadMix = 0;
    bool Night = false;
    float Rumble = 0.f, Hiss = 0.f, Motor = 0.f, Speed = 0.f, Phase = 0.f, Music = 0.f;
    FRandomStream Noise{327};
    int64 LastCash = -1;
    bool bWanted = false;
    void Render(int16* Samples, int32 Count, float TargetSpeed, bool Driving);
};
