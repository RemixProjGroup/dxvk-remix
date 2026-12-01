#requires -version 5.1
<#
.SYNOPSIS
Capture a game's presented image after a warm-up using Remix's GPU readback.
.DESCRIPTION
Launches with an isolated RTX configuration and the existing delayed-frame
screenshot hook. No desktop capture, focus changes, or keyboard input is used.
WarmupSeconds is a minimum rendered-frame delay at FrameRateLimit; loading or
slow rendering can extend it. This does not assert that a menu or level loaded.
The game must already have the Remix runtime installed.
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$Executable,
  [Parameter(Mandatory = $true)][string]$OutputDirectory,
  [string]$WorkingDirectory,
  [string]$RtxConfig,
  [string]$Arguments = '',
  [ValidateRange(1, 600)][int]$WarmupSeconds = 30,
  [ValidateRange(1, 240)][int]$FrameRateLimit = 60,
  [ValidateRange(10, 3600)][int]$TimeoutSeconds = 120,
  [ValidateSet('Presented', 'Raytraced')][string]$CaptureStage = 'Presented',
  [string]$PythonPath,
  [switch]$StopAfterCapture
)

$ErrorActionPreference = 'Stop'
$exePath = (Resolve-Path -LiteralPath $Executable).Path
if (!$WorkingDirectory) { $WorkingDirectory = Split-Path -Parent $exePath }
$WorkingDirectory = (Resolve-Path -LiteralPath $WorkingDirectory).Path
if (!$RtxConfig) { $RtxConfig = Join-Path $WorkingDirectory 'rtx.conf' }
$configPath = (Resolve-Path -LiteralPath $RtxConfig).Path
if ($TimeoutSeconds -le $WarmupSeconds) { throw 'TimeoutSeconds must exceed WarmupSeconds.' }
if (Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($exePath)) -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -eq $exePath }) {
  throw 'This game is already running. Close it before capturing a fresh launch.'
}
if ((Test-Path -LiteralPath $OutputDirectory) -and
    (Get-ChildItem -LiteralPath $OutputDirectory -Force | Select-Object -First 1)) {
  throw 'OutputDirectory must be new or empty so old captures cannot be mistaken for this run.'
}
$null = New-Item -ItemType Directory -Path $OutputDirectory -Force
$outputPath = (Resolve-Path -LiteralPath $OutputDirectory).Path
$capturePath = Join-Path $outputPath 'images'
$null = New-Item -ItemType Directory -Path $capturePath
$isolatedConfig = Join-Path $outputPath 'rtx.conf'
$sourceHash = (Get-FileHash -LiteralPath $configPath -Algorithm SHA256).Hash
$config = [IO.File]::ReadAllText($configPath)
foreach ($key in @('rtx.frameRateLimit', 'rtx.diagnostics.screenshotRequest')) {
  $config = [regex]::Replace($config, '(?m)^\s*' + [regex]::Escape($key) + '\s*=.*(?:\r?\n|$)', '')
}
$config += "`r`nrtx.frameRateLimit = $FrameRateLimit`r`nrtx.diagnostics.screenshotRequest = `"`"`r`n"
[IO.File]::WriteAllText($isolatedConfig, $config, (New-Object Text.UTF8Encoding($false)))

$captureFrame = $WarmupSeconds * $FrameRateLimit
$environment = @{
  DXVK_RTX_CONFIG_FILE = $isolatedConfig
  DXVK_DUMP_SCREENSHOT_FRAME = [string]$captureFrame
  DXVK_SCREENSHOT_PATH = $capturePath
  RTX_TAKE_PRE_PRESENT_SCREENSHOT_FRAME = $(if ($CaptureStage -eq 'Presented') { '1' } else { $null })
  RTX_AUTOMATION_DISABLE_BLOCKING_DIALOG_BOXES = '1'
  DXVK_TERMINATE_APP_FRAME = $null
}
$savedEnvironment = @{}
try {
  foreach ($key in $environment.Keys) {
    $savedEnvironment[$key] = [Environment]::GetEnvironmentVariable($key, 'Process')
    [Environment]::SetEnvironmentVariable($key, $environment[$key], 'Process')
  }
  $start = @{ FilePath = $exePath; WorkingDirectory = $WorkingDirectory; PassThru = $true }
  if ($Arguments) { $start.ArgumentList = $Arguments }
  $gameProcess = Start-Process @start
} finally {
  foreach ($key in $savedEnvironment.Keys) {
    [Environment]::SetEnvironmentVariable($key, $savedEnvironment[$key], 'Process')
  }
}

$result = [ordered]@{
  executable = $exePath; arguments = $Arguments; processId = $gameProcess.Id
  startedUtc = [DateTime]::UtcNow.ToString('o'); captureFrame = $captureFrame
  minimumWarmupSeconds = $WarmupSeconds; frameRateLimit = $FrameRateLimit
  captureStage = $CaptureStage
  sourceConfig = $configPath; sourceConfigSha256 = $sourceHash
  status = 'waiting'; screenshot = $null; stopped = $false
}
$timer = [Diagnostics.Stopwatch]::StartNew()
$lastSize = -1L
$stableChecks = 0
$nextProgress = 0
try {
  $captureFilter = if ($CaptureStage -eq 'Presented') { 'rtxImageDxvkView_*.dds' } else { 'rtxImage*.dds' }
  while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
    $capture = Get-ChildItem -LiteralPath $capturePath -Filter $captureFilter |
      Where-Object { $CaptureStage -eq 'Presented' -or $_.Name -match '^rtxImage(PostTonemapping|DebugView)_' } |
      Select-Object -First 1
    if ($capture -and $capture.Length -gt 128) {
      if ($capture.Length -eq $lastSize) { $stableChecks++ } else { $stableChecks = 0 }
      $lastSize = $capture.Length
      if ($stableChecks -ge 2) {
        $result.screenshot = $capture.FullName
        $result.status = 'captured'
        break
      }
    }
    if ($gameProcess.HasExited) { throw "Game exited before capture (code $($gameProcess.ExitCode))." }
    if ($timer.Elapsed.TotalSeconds -ge $nextProgress) {
      Write-Host "Waiting for $CaptureStage frame $captureFrame ($([int]$timer.Elapsed.TotalSeconds)s elapsed)..."
      $nextProgress += 10
    }
    Start-Sleep -Seconds 1
  }
  if ($result.status -ne 'captured') { throw "No screenshot arrived within $TimeoutSeconds seconds." }
  if ($PythonPath) {
    $summary = & $PythonPath -X utf8 (Join-Path $PSScriptRoot 'inspect-game-capture.py') $result.screenshot
    if ($LASTEXITCODE -ne 0) { throw 'Screenshot conversion failed; the original DDS is retained.' }
    $result.image = ($summary -join "`n") | ConvertFrom-Json
  }
} catch {
  $result.status = 'failed'
  $result.error = $_.Exception.Message
  throw
} finally {
  if ($StopAfterCapture -and !$gameProcess.HasExited) {
    $current = Get-Process -Id $gameProcess.Id -ErrorAction SilentlyContinue
    if ($current -and $current.Path -eq $exePath -and $current.StartTime -eq $gameProcess.StartTime) {
      Stop-Process -Id $current.Id -Force
      $null = $gameProcess.WaitForExit(5000)
      $result.stopped = $gameProcess.HasExited
    }
  }
  $result.elapsedSeconds = [Math]::Round($timer.Elapsed.TotalSeconds, 2)
  $result.sourceConfigUnchanged = ((Get-FileHash -LiteralPath $configPath -Algorithm SHA256).Hash -eq $sourceHash)
  $logDirectory = Join-Path $WorkingDirectory 'rtx-remix\logs'
  if (Test-Path -LiteralPath $logDirectory) {
    Get-ChildItem -LiteralPath $logDirectory -Filter '*.log' -File |
      Where-Object { $_.LastWriteTimeUtc -ge [DateTime]::Parse($result.startedUtc).AddSeconds(-2) } |
      Copy-Item -Destination $outputPath
  }
  $result | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $outputPath 'capture.json') -Encoding UTF8
}
Write-Host "Captured: $($result.screenshot)"
if ($result.image) { Write-Host "PNG: $($result.image.png) ($($result.image.content))" }
