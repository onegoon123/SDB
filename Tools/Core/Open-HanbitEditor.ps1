# Optional editor-only profile for Hanbit. No project, engine or system settings are written.
[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [string]$EngineRoot,
    [switch]$UseEngineAllocator
)

$ErrorActionPreference = 'Stop'
$projectPath = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../Game/SDB.uproject')).Path
if (-not $EngineRoot) {
    $EngineRoot = & (Join-Path $PSScriptRoot 'Resolve-EngineRoot.ps1') -ProjectPath $projectPath
}
$editor = Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor.exe'
if (-not (Test-Path -LiteralPath $editor -PathType Leaf)) {
    throw "Unreal Editor was not found at $editor"
}

# The allocator is selected before the map and project modules load.
# Leave CPU worker counts, collection frequency and memory-pressure handling to UE.
$arguments = @('"' + $projectPath + '"', '/Game/Maps/L_SDB_HanbitOpenWorld')
if (-not $UseEngineAllocator) {
    $arguments += '-binnedmalloc3'
}
if ($PSCmdlet.ShouldProcess("$editor $($arguments -join ' ')", 'Open interactive Hanbit editor')) {
    Start-Process -FilePath $editor -ArgumentList $arguments -WorkingDirectory (Split-Path -Parent $projectPath)
}
