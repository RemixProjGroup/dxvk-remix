#requires -version 5.1
[CmdletBinding()]
param(
  [switch]$Gpu,
  [string]$Runtime = '',
  [switch]$Remix
)
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$labOutput = Join-Path $repoRoot '_output\shader-lab'
$exe = Join-Path $labOutput 'shader_lab.exe'
if (!(Test-Path -LiteralPath $exe)) { throw 'Build the lab first.' }
$testOutput = Join-Path $labOutput ('checks\' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
& $exe --self-test --output (Join-Path $testOutput 'cpu')
if ($LASTEXITCODE -ne 0) { throw 'CPU/compiler checks failed.' }
if ($Gpu) {
  & $exe --system-d3d9 --smoke --hidden --output (Join-Path $testOutput 'system')
  if ($LASTEXITCODE -ne 0) { throw 'System D3D9 smoke failed.' }
  & $exe --system-d3d9 --verify-variants --hidden --output (Join-Path $testOutput 'variants')
  if ($LASTEXITCODE -ne 0) { throw 'Native camera layout comparison failed.' }
  & $exe --system-d3d9 --verify-variants --needle-cards --hidden --output (Join-Path $testOutput 'needle-cards')
  if ($LASTEXITCODE -ne 0) { throw 'Alpha foliage camera layout comparison failed.' }
  & $exe --system-d3d9 --verify-variants --simple-tree --hidden --output (Join-Path $testOutput 'simple')
  if ($LASTEXITCODE -ne 0) { throw 'Original scene camera layout comparison failed.' }
}
if ($Remix) {
  if (!$Gpu) { throw '-Remix requires -Gpu to explicitly request GPU checks.' }
  if (!$Runtime) { $Runtime = Join-Path $repoRoot '_output' }
  & $exe --runtime $Runtime --smoke --hidden --output (Join-Path $testOutput 'remix')
  if ($LASTEXITCODE -ne 0) { throw 'Remix lifecycle smoke failed. This does not classify capture correctness.' }
}
Write-Output "Checks completed: $testOutput"
