# Shared by the interactive editor game and the isolated drive.
param([switch]$UHD)
$groups = 'ViewDistance','AntiAliasing','Shadow','GlobalIllumination','Reflection','PostProcess','Texture','Effects','Foliage','Shading','Landscape'
$percent = if ($UHD) { 50 } else { 75 }
$commands = @($groups | ForEach-Object { "sg.${_}Quality 2" })
$commands += @(
    'r.AntiAliasingMethod 4','r.DynamicRes.OperationMode 0','r.SecondaryScreenPercentage.GameViewport 100',
    "r.ScreenPercentage $percent",'r.Streaming.PoolSize 1050','r.VSync 0','t.MaxFPS 0',
    'r.Shadow.Virtual.ResolutionLodBiasDirectional 0.5',
    'r.Shadow.Virtual.ResolutionLodBiasDirectionalMoving 0.5',
    'r.Shadow.Virtual.PCSS.SampleCountDirectional 4'
)
if (!$UHD) {
    # Spread streamed component registration and new physics bodies over smaller batches.
    $commands += @(
        's.AsyncLoadingTimeLimit 0.5','s.LevelStreamingActorsUpdateTimeLimit 0.7',
        's.LevelStreamingAddPrimitiveGranularity 48','p.Chaos.AsyncPhysicsStateTask.TimeBudgetMS 1.0'
    )
}
$commands -join ','
