# Build a C++ project's Editor target with its associated Unreal Engine.
# Example: .\Tools\Core\Build-Editor.ps1 -ProjectPath .\Game\SDB.uproject
# Close Unreal Editor before a full build that changes reflected class layouts.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$ProjectPath,
    [string]$TargetName,
    [string]$EngineRoot,
    [string]$CompilerVersion = '14.44.35207'
)

$ErrorActionPreference = 'Stop'
$resolvedProjectPath = (Resolve-Path -LiteralPath $ProjectPath).Path
if ([IO.Path]::GetExtension($resolvedProjectPath) -ne '.uproject') {
    throw 'ProjectPath must point to a .uproject file.'
}

if (-not $EngineRoot) {
    $EngineRoot = & (Join-Path $PSScriptRoot 'Resolve-EngineRoot.ps1') -ProjectPath $resolvedProjectPath
}
$buildScript = Join-Path $EngineRoot 'Engine\Build\BatchFiles\Build.bat'
if (-not (Test-Path -LiteralPath $buildScript -PathType Leaf)) {
    throw "Unreal build script was not found: $buildScript"
}

if ([string]::IsNullOrWhiteSpace($TargetName)) {
    $TargetName = [IO.Path]::GetFileNameWithoutExtension($resolvedProjectPath) + 'Editor'
}
if ($TargetName -notmatch '^[A-Za-z_][A-Za-z0-9_]*$') {
    throw 'TargetName must be a valid Unreal target name.'
}

$repositoryRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$logDirectory = Join-Path $repositoryRoot '.setup\Logs'
New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
$buildArguments = @(
    $TargetName,
    'Win64',
    'Development',
    "-Project=$resolvedProjectPath",
    '-WaitMutex',
    '-NoHotReloadFromIDE',
    '-NoUBA',
    "-CompilerVersion=$CompilerVersion",
    "-Log=$(Join-Path $logDirectory "$TargetName.log")"
)

& $buildScript @buildArguments
exit $LASTEXITCODE
