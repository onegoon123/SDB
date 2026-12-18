# Build a separate Windows package for Hanbit. Existing staged games are left in place.
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][ValidatePattern('^[A-Za-z0-9_-]+$')][string]$Name,
    [string]$EngineRoot,
    [switch]$Demo
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath "$PSScriptRoot/../../../..").Path.Replace('\','/')
$src = "$root/Game"
if (!$EngineRoot) {
    $EngineRoot = & "$root/Tools/Core/Resolve-EngineRoot.ps1" -ProjectPath "$src/SDB.uproject"
}
$engine = "$EngineRoot/Engine"
$work = "$root/.setup/$Name"
$config = if ($Demo) { 'Shipping' } else { 'Development' }
$game = "$work/Game"
if ($root.Contains(' ') -or (Test-Path -LiteralPath $work)) { throw 'Choose a fresh name and a path without spaces.' }
if (Get-Process -Name UnrealEditor,UnrealEditor-Cmd -ErrorAction SilentlyContinue) {
    throw 'An editor is running. It was left open.'
}
$null = New-Item -ItemType Directory -Path "$game/Binaries/Win64" -Force
Copy-Item -LiteralPath "$src/SDB.uproject" -Destination "$game/"
foreach ($dir in 'Content','Plugins','Source') {
    $null = New-Item -ItemType Junction -Path "$game/$dir" -Target "$src/$dir"
}
foreach ($dir in 'Config','Build') {
    Copy-Item -LiteralPath "$src/$dir" -Destination "$game/" -Recurse
}
# The cook uses the current editor binaries. The game executable is built independently.
foreach ($file in 'UnrealEditor-SDB.dll','UnrealEditor-SDBEditor.dll','UnrealEditor.modules','UnrealEditor.uclasses','SDBEditor.target') {
    Copy-Item -LiteralPath "$src/Binaries/Win64/$file" -Destination "$game/Binaries/Win64/"
}
$cfg = "$game/Config/DefaultEngine.ini"
[IO.File]::WriteAllText($cfg,([IO.File]::ReadAllText($cfg) -replace '(?m)^\+D3D1[12]TargetedShaderFormats=PCD3D_SM5\r?\n',''))
if ($Demo) {
    # Use the measured city streaming and shadow settings even when launching by double-click.
    $profile = (& "$PSScriptRoot/../P75/Profile.ps1").Split(',')
    $defaults = $profile | Where-Object { $_ -notmatch '^(sg\.|r\.ScreenPercentage |r\.VSync |t\.MaxFPS )' }
    @('', '[SystemSettings]') + @($defaults | ForEach-Object { $_.Replace(' ','=') }) |
        Add-Content -LiteralPath $cfg -Encoding utf8NoBOM
}
$cfg = "$game/Config/DefaultGame.ini"
$ini = [IO.File]::ReadAllText($cfg) -replace '(?m)^\+MapsToCook=.*\r?\n',''
$section = '[/Script/UnrealEd.ProjectPackagingSettings]'
if ($Demo) {
    $ini = $ini.Replace('[/Script/EngineSettings.GeneralProjectSettings]',
        "[/Script/EngineSettings.GeneralProjectSettings]`nProjectName=Hanbit`nProjectDisplayedTitle=Hanbit`nProjectVersion=0.1.0")
}
if (!$ini.Contains($section)) { throw 'Missing packaging settings' }
[IO.File]::WriteAllText($cfg,$ini.Replace($section, $section+[Environment]::NewLine+'+MapsToCook=(FilePath="/Game/Maps/L_SDB_HanbitOpenWorld")'))
# Explicitly include packages resolved from literals rather than serialized references.
$packages = foreach ($cpp in Get-ChildItem -LiteralPath "$src/Source/SDB" -Recurse -File -Include '*.cpp','*.h') {
    foreach ($match in [regex]::Matches([IO.File]::ReadAllText($cpp.FullName),'"/Game/([A-Za-z0-9_/-]+)([.%"])')) {
        $asset = $match.Groups[1].Value
        if ($match.Groups[2].Value -eq '%') {
            $parent = $asset.Substring(0,$asset.LastIndexOf('/'))
            foreach ($item in Get-ChildItem "$src/Content/$asset*.uasset") { "/Game/$parent/$($item.BaseName)" }
        } elseif (Test-Path -LiteralPath "$src/Content/$asset.uasset") { "/Game/$asset" }
    }
}
$packages = @($packages | Sort-Object -Unique)
if ($packages -notcontains '/Game/Vehicles/SportSedan/BP_SDBSportSedan') { throw 'Missing Hanbit traffic cook roots' }
$packages | Set-Content -Encoding utf8NoBOM -LiteralPath "$work/NativeAssets.txt"
$bin = "$engine/Binaries/Win64"
$cookArgs = @("$game/SDB.uproject",'-run=Cook','-TargetPlatform=Windows',"-PackageListFile=$work/NativeAssets.txt",'-Map=/Engine/Maps/Entry+/Game/Maps/L_SDB_HanbitOpenWorld',
    '-unattended','-nop4','-NoSplash','-NoMCP','-NoLiveCoding','-NoAutoSave','-UTF8Output',"-abslog=$work/Cook.log",'-CrashForUAT','-NoSound')
$proc = Start-Process -FilePath "$bin/UnrealEditor-Cmd.exe" -ArgumentList $cookArgs -WorkingDirectory $bin -WindowStyle Hidden -Wait -PassThru
if ($proc.ExitCode -ne 0) { throw "Cook failed. See $work/Cook.log" }
& "$engine/Build/BatchFiles/Build.bat" SDB Win64 $config "-Project=$game/SDB.uproject" -WaitMutex -NoHotReloadFromIDE -NoUBA "-CompilerVersion=14.44.35207" -MaxParallelActions=2 "-Log=$work/UBT.log"
if ($LASTEXITCODE) { throw "Win64 $config build failed" }
& "$engine/Build/BatchFiles/RunUAT.bat" BuildCookRun "-project=$game/SDB.uproject" -platform=Win64 "-clientconfig=$config" -target=SDB -nop4 -utf8output -unattended -nocompileeditor -skipbuildeditor -skipbuild -skipcook -stage -package -pak -iostore -nodebuginfo "-stagingdirectory=$work/Build"
if ($LASTEXITCODE) { throw 'Packaging failed' }
$manifest = "$work/IoStore.txt"
Copy-Item -LiteralPath "$engine/Programs/AutomationTool/Saved/ResponseFiles/PakListIoStore_SDB-Windows.txt" -Destination $manifest
$entries = [IO.File]::ReadAllText($manifest)
$missing = @($packages | Where-Object { !$entries.Contains($_.Replace('/Game/','/Content/')+'.uasset') })
if ($missing.Count) { throw "Excluded native dependencies: $($missing -join ', ')" }
if (!$entries.Contains('/Content/Maps/L_SDB_HanbitOpenWorld.umap') -or !$entries.Contains('/L_SDB_HanbitOpenWorld/_Generated_/')) {
    throw 'Hanbit map or partition cells missing'
}
Write-Output "Verified $($packages.Count) dynamic paths and the Hanbit world."
if ($Demo) {
    if (!$entries.Contains('/Maps/Entry.umap')) { throw 'Title map missing' }
    Rename-Item -LiteralPath "$work/Build/Windows/SDB.exe" -NewName 'Hanbit.exe'
    Copy-Item -LiteralPath "$root/Docs/Demo.txt" -Destination "$work/Build/Windows/README.txt"
    Get-Item "$work/Build/Windows/Hanbit.exe"
} else {
    Get-Item "$work/Build/Windows/SDB.exe"
}
