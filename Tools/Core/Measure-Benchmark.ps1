# Check for other SDB work first. Without -Package, use the current editor module in standalone game mode.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9_-]+$')][string]$Label,
    [ValidatePattern('^[A-Za-z0-9_-]+$')][string]$Package,
    [switch]$Exported,
    [switch]$Soak
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path.Replace('\','/')
$dir = "$root/.setup/Benchmarks/$Label"
if ($root.Contains(' ') -or (Test-Path $dir)) { throw 'Choose a new label and a project path without spaces.' }
if (Get-Process UnrealEditor*,UnrealBuildTool,SDB,SDB-Win64-Shipping,Hanbit,AutomationTool -ErrorAction SilentlyContinue) {
    throw 'Wait for the running editor, build or game.'
}
$opts = @()
$shipping = $false
if ($Exported -and !$Package) { throw 'Supply the exported package name.' }
if ($Package) {
    $windows = if ($Exported) { "$root/Builds/$Package" } else { "$root/.setup/$Package/Build/Windows" }
    $bin = "$windows/SDB/Binaries/Win64"
    $exe = "$bin/SDB.exe"
    if (Test-Path "$bin/SDB-Win64-Shipping.exe") {
        $launcher = "$windows/Hanbit.exe"
        $exe = if (Test-Path $launcher) { $launcher } else { "$bin/SDB-Win64-Shipping.exe" }
        $shipping = $true
    }
} else {
    $project = "$root/Game/SDB.uproject"
    $engine = & "$PSScriptRoot/Resolve-EngineRoot.ps1" -ProjectPath $project
    $exe = "$engine/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
    $opts += $project
}
if (!(Test-Path -LiteralPath $exe)) { throw "Missing $exe" }
$commands = & "$root/Tools/World/HanbitCity/P75/Profile.ps1"
$opts += @('/Game/Maps/L_SDB_HanbitOpenWorld','-game','-SDBBenchmark','-HanbitUncapped','-HanbitProjectQHD',
    '-windowed','-ForceRes','-ResX=2560','-ResY=1440','-RenderOffscreen','-NoVSync','-nosound',
    '-HanbitHour=15','-HanbitStyle=0','-HanbitWeather=Clear','-d3d12','-sm6','-binnedmalloc3',
    '-unattended','-NoSplash','-NoP4','-NoLiveCoding','-NoAutoSave','-NoMCP','-nowrite',
    '-seconds=360',"-UserDir=$dir/","-abslog=$dir/Game.log",
    '-ini:Engine:[/Script/Engine.Engine]:bSmoothFrameRate=False',
    '-ini:Engine:[/Script/Engine.Engine]:bUseFixedFrameRate=False',('-ExecCmds="'+$commands+'"'))
if ($Soak) { $opts = @($opts -replace "^-seconds=360$","-seconds=950") + "-SDBSoak" }
# Start Shipping through the default title map and its normal level transition.
if ($shipping) { $opts = @($opts | Where-Object { $_ -notlike '/Game/*' -and $_ -notlike '-ExecCmds=*' }) }
$null = New-Item -ItemType Directory -Path "$dir/Saved/Config/Windows" -Force
$profile = @('[ScalabilityGroups]', 'sg.ResolutionQuality=75')
$groups = @($commands.Split(',') | Where-Object { $_.StartsWith('sg.') })
$profile += @($groups | ForEach-Object { $_.Replace(' ','=') })
$profile += @('','[/Script/Engine.GameUserSettings]','Version=5','bUseVSync=False','FrameRateLimit=0.000000',
    'bUseDynamicResolution=False','FullscreenMode=2','ResolutionSizeX=2560','ResolutionSizeY=1440')
$profile | Set-Content -Encoding ascii "$dir/Saved/Config/Windows/GameUserSettings.ini"
$opts | Set-Content "$dir/Arguments.txt"
$game = Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe) -ArgumentList $opts -WindowStyle Hidden -Wait -PassThru
$files = @(Get-ChildItem "$dir/Saved/Benchmarks/*.json" -ErrorAction SilentlyContinue)
if ($game.ExitCode -ne 0 -or $files.Count -ne 1) { throw "Incomplete scenario. See $dir/Game.log" }
$r = Get-Content -Raw -LiteralPath $files[0].FullName | ConvertFrom-Json
if ([bool]$r.soak -ne $Soak.IsPresent) { throw "Unexpected soak mode" }
if ($r.width -ne 2560 -or $r.height -ne 1440 -or $groups.Count -ne 11 -or $r.editor -ne (!$Package)) {
    throw 'Wrong resolution, profile or build.'
}
foreach ($item in $commands.Split(',')) {
    $key, $value = $item.Split(' ')
    if ($key.StartsWith('sg.') -or $key -in 'r.AntiAliasingMethod','r.DynamicRes.OperationMode',
            'r.SecondaryScreenPercentage.GameViewport','r.ScreenPercentage','r.VSync','t.MaxFPS') {
        if ($r.settings.$key -ne [double]$value) { throw "Invalid effective setting $key" }
    }
}
$rows = foreach ($scene in 'rain','dispatch','combat','total') {
    $s = $r.$scene
    if ($s.frames -lt 1 -or $s.fps -le 0 -or $s.low1 -le 0) { throw "Invalid sample $scene" }
    [pscustomobject]@{
        Scene=$scene; FPS=$s.fps; Low1=$s.low1; GameMs=$s.game_ms; RenderMs=$s.render_ms; GPUMs=$s.gpu_ms
        WorstMs=$s.worst_ms; TargetMet=($s.fps -ge 60 -and $s.low1 -ge 50)
    }
}
$rows | ConvertTo-Json | Set-Content "$dir/Results.json"
Write-Host "Hanbit v$($r.version)   High   2560x1440   TSR 75%   VSync off   uncapped   $dir"
$rows
