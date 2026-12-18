[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$ScriptPath,
    [string]$ProjectPath = (Join-Path $PSScriptRoot '../../Game/SDB.uproject'),
    [string]$EngineRoot
)

$ErrorActionPreference = 'Stop'
$resolvedScriptPath = (Resolve-Path -LiteralPath $ScriptPath).Path
$resolvedProjectPath = (Resolve-Path -LiteralPath $ProjectPath).Path
if (-not $EngineRoot) {
    $EngineRoot = & (Join-Path $PSScriptRoot 'Resolve-EngineRoot.ps1') -ProjectPath $resolvedProjectPath
}
$editorExecutable = Join-Path $EngineRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
if (-not (Test-Path -LiteralPath $editorExecutable -PathType Leaf)) {
    throw "Unreal Editor was not found: $editorExecutable"
}
$scriptName = [IO.Path]::GetFileNameWithoutExtension($resolvedScriptPath)
$logDirectory = Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) '.setup\Logs'
New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
$editorArguments = @(
    $resolvedProjectPath,
    '-run=pythonscript',
    "-script=$resolvedScriptPath",
    '-Unattended', '-NullRHI', '-NoSound', '-NoSplash',
    "-abslog=$(Join-Path $logDirectory "$scriptName.log")"
)
& $editorExecutable @editorArguments
exit $LASTEXITCODE
