# Puts the wrapper in front of one debuggable game over adb.
# .\tools\Install-Layer.ps1 com.example.game            install or update the library, then restart the game
# .\tools\Install-Layer.ps1 com.example.game -Settings  replace the settings on the phone with remix_mobile.conf and restart
# .\tools\Install-Layer.ps1 com.example.game -Pull      copy the settings saved in the menu back to remix_mobile.conf
# .\tools\Install-Layer.ps1 com.example.game -Remove    undo everything
# .\tools\Install-Layer.ps1 com.example.game -Log       follow the wrapper's log
# .\tools\Install-Layer.ps1 com.example.game -Textures  copy dumped textures to .\remix_textures
param([Parameter(Mandatory)][string]$Package, [switch]$Settings, [switch]$Pull, [switch]$Remove, [switch]$Log, [switch]$Textures, [string]$Conf)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent; $lib = 'libRemixPlusMobile.so'; $layerKeys = 'enable_gpu_debug_layers', 'gpu_debug_app', 'gpu_debug_layers_gles', 'gpu_debug_layer_app'
$adb = (Get-Command adb -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
if (-not $adb) { $adb = "$env:LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe" }
if (-not (Test-Path $adb)) { throw 'adb not found. Install the Android SDK Platform-Tools.' }
function Phone { $ErrorActionPreference = 'Continue'; $out = & $adb @args 2>&1 | Out-String; if ($LASTEXITCODE) { throw "adb $args`n$out" }; $out.Trim() }

if ($Log) { & $adb logcat -s RemixMobile; return }
if ($Textures) { Phone shell "run-as $Package tar cf - remix_textures > /data/local/tmp/remix_textures.tar" | Out-Null; Phone pull /data/local/tmp/remix_textures.tar . | Out-Null; tar xf remix_textures.tar; Remove-Item remix_textures.tar; return }
if ($Pull) { Phone shell "run-as $Package cat remix_mobile.conf > /data/local/tmp/remix_mobile.conf" | Out-Null; Phone pull /data/local/tmp/remix_mobile.conf "$root/remix_mobile.conf" | Out-Null; Write-Host "Updated $root/remix_mobile.conf"; return }
if ($Remove) {
  foreach ($k in $layerKeys) { Phone shell settings delete global $k | Out-Null }
  Phone shell "run-as $Package rm -f $lib remix_mobile.conf" | Out-Null
  Phone shell am force-stop $Package | Out-Null
  Write-Host "Removed from $Package."; return
}

$id = try { Phone shell "run-as $Package id" } catch { '' }
if ($id -notmatch 'uid=') { throw "$Package is not installed or not debuggable. Android loads layers only into debuggable apps; see README.md." }
$saved = Phone shell "run-as $Package ls remix_mobile.conf 2>/dev/null || true"   # settings saved in the menu stay
if ($Settings -or $Conf -or -not $saved) {
  if (-not $Conf) { $Conf = "$root/remix_mobile.conf" }
  Phone push $Conf /data/local/tmp/remix_mobile.conf | Out-Null
  Phone shell "run-as $Package cp /data/local/tmp/remix_mobile.conf ." | Out-Null
}
if (-not $Settings) {
  $abi = [regex]::Match((Phone shell dumpsys package $Package), 'primaryCpuAbi=(\S+)').Groups[1].Value
  if (-not $abi -or $abi -eq 'null') { $abi = (Phone shell getprop ro.product.cpu.abi) }
  $so = "$root/dist/$abi/$lib"; if (-not (Test-Path $so)) { throw "$so is missing. Run .\tools\Build-Android.ps1 -Abi $abi" }
  Phone push $so /data/local/tmp/$lib | Out-Null
  Phone shell "run-as $Package cp /data/local/tmp/$lib ." | Out-Null
  Phone shell settings put global enable_gpu_debug_layers 1 | Out-Null
  Phone shell settings put global gpu_debug_app $Package | Out-Null
  Phone shell settings put global gpu_debug_layers_gles $lib | Out-Null
}
Phone shell am force-stop $Package | Out-Null
Phone shell monkey -p $Package -c android.intent.category.LAUNCHER 1 | Out-Null
Write-Host "$Package restarted with the wrapper. Follow it with -Log."
