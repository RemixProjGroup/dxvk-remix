#requires -version 5.1
[CmdletBinding()]
param(
  [string]$Runtime = '',
  [switch]$SystemD3D9,
  [string]$LoadState = '',
  [switch]$CaptureOff,
  [switch]$Raster,
  [switch]$SimpleTree,
  [switch]$NeedleCards,
  [switch]$Daylight,
  [switch]$NoEmission,
  [switch]$NoVertexLights
)
$ErrorActionPreference = 'Stop'
$labDirectory = $PSScriptRoot
if (!(Test-Path -LiteralPath (Join-Path $labDirectory 'shader_lab.exe'))) {
  $labDirectory = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\_output\shader-lab'))
}
$exe = Join-Path $labDirectory 'shader_lab.exe'
if (!(Test-Path -LiteralPath $exe)) { throw 'Build first: tools\shader_lab\build.ps1' }
if (!$Runtime) { $Runtime = Split-Path $labDirectory -Parent }
$arguments = @('--shaders', (Join-Path $labDirectory 'shaders'))
if ($SystemD3D9) { $arguments += '--system-d3d9' }
else { $arguments += @('--runtime', [IO.Path]::GetFullPath($Runtime)) }
if ($LoadState) { $arguments += @('--load-state', [IO.Path]::GetFullPath($LoadState)) }
if ($CaptureOff) { $arguments += '--capture-off' }
if ($Raster) { $arguments += '--raster' }
if ($SimpleTree) { $arguments += '--simple-tree' }
if ($NeedleCards) { $arguments += '--needle-cards' }
if ($Daylight) { $arguments += '--daylight' }
if ($NoEmission) { $arguments += '--no-emission' }
if ($NoVertexLights) { $arguments += '--no-vertex-lights' }
& $exe @arguments
if ($LASTEXITCODE -ne 0) { throw "Shader lab exited with $LASTEXITCODE." }
