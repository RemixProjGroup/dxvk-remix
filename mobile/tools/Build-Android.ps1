# Builds libRemixPlusMobile.so for Android. Needs the NDK (r26 or later), CMake and Ninja; Android Studio's SDK Manager installs all three.
# .\tools\Build-Android.ps1 [-Abi arm64-v8a|armeabi-v7a|x86_64] [-Ndk path] [-Config Release|RelWithDebInfo]
param([string[]]$Abi = @('arm64-v8a'), [string]$Ndk, [string]$Config = 'Release')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

$sdk = @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT, "$env:LOCALAPPDATA/Android/Sdk") | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
if (-not $Ndk) { $Ndk = @($env:ANDROID_NDK_HOME, $env:ANDROID_NDK_ROOT, $env:ANDROID_NDK) | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1 }
if (-not $Ndk -and $sdk) { $Ndk = Get-ChildItem "$sdk/ndk" -Directory -ErrorAction SilentlyContinue | Sort-Object { [version]($_.Name -replace '[^\d.].*$', '') } | Select-Object -Last 1 -ExpandProperty FullName }
if (-not $Ndk) { throw 'NDK not found. Pass -Ndk, or install it from the SDK Manager.' }

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source; $ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
if ($sdk -and (-not $cmake -or -not $ninja)) {
  $bin = Get-ChildItem "$sdk/cmake/*/bin" -ErrorAction SilentlyContinue | Select-Object -Last 1 -ExpandProperty FullName
  if ($bin) { if (-not $cmake) { $cmake = "$bin/cmake.exe" }; if (-not $ninja) { $ninja = "$bin/ninja.exe" } }
}
if (-not $cmake -or -not $ninja) { throw 'CMake or Ninja not found. Install "CMake" from the SDK Manager.' }

foreach ($a in $Abi) {
  $build = "$root/build/$a"
  & $cmake -S $root -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" "-DCMAKE_TOOLCHAIN_FILE=$Ndk/build/cmake/android.toolchain.cmake" "-DANDROID_ABI=$a" -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static "-DCMAKE_BUILD_TYPE=$Config"
  if ($LASTEXITCODE) { throw "configure failed for $a" }
  & $cmake --build $build --target RemixPlusMobile
  if ($LASTEXITCODE) { throw "build failed for $a" }
  $out = "$root/dist/$a"; New-Item -ItemType Directory -Force $out | Out-Null
  Copy-Item "$build/libRemixPlusMobile.so" $out -Force
  Write-Host "$out/libRemixPlusMobile.so"
}
