param([Parameter(Mandatory = $true)][string]$ProjectPath)

$ErrorActionPreference = 'Stop'
$association = (Get-Content -Raw -LiteralPath $ProjectPath | ConvertFrom-Json).EngineAssociation
$catalog = Join-Path $env:ProgramData 'Epic/UnrealEngineLauncher/LauncherInstalled.dat'
if (Test-Path -LiteralPath $catalog -PathType Leaf) {
    $installations = (Get-Content -LiteralPath $catalog -Raw | ConvertFrom-Json).InstallationList
    foreach ($entry in $installations) {
        if ($entry.AppName -eq "UE_$association" -and (Test-Path -LiteralPath $entry.InstallLocation)) {
            return $entry.InstallLocation
        }
    }
}
$standard = Join-Path $env:ProgramFiles "Epic Games/UE_$association"
if (Test-Path -LiteralPath $standard -PathType Container) { return $standard }
throw "Cannot locate the project's Unreal Engine $association. Specify -EngineRoot."
