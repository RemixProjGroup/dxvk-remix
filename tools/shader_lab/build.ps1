#requires -version 5.1
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$labOutput = Join-Path $repoRoot '_output\shader-lab'
New-Item -ItemType Directory -Path $labOutput -Force | Out-Null

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio Installer/vswhere was not found.' }
$vsInstall = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vsInstall) { throw 'Install the Visual Studio C++ desktop tools and a Windows SDK.' }
$vcvars = Join-Path $vsInstall 'VC\Auxiliary\Build\vcvarsall.bat'
$source = Join-Path $PSScriptRoot 'shader_lab.cpp'
$include = Join-Path $repoRoot 'public\include'
$exe = Join-Path $labOutput 'shader_lab.exe'
$object = Join-Path $labOutput 'shader_lab.obj'
$pdb = Join-Path $labOutput 'shader_lab.pdb'
$command = 'call "{0}" x64 >nul && cl.exe /nologo /std:c++20 /O2 /EHsc /W4 /MD /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"{1}" "{2}" /Fo"{3}" /Fd"{4}" /Fe"{5}" /link user32.lib gdi32.lib d3dcompiler.lib' -f $vcvars, $include, $source, $object, $pdb, $exe
& $env:COMSPEC /d /s /c $command
if ($LASTEXITCODE -ne 0) { throw "Shader lab compile failed ($LASTEXITCODE)." }
New-Item -ItemType Directory -Path (Join-Path $labOutput 'shaders') -Force | Out-Null
Copy-Item -Path (Join-Path $PSScriptRoot 'shaders\*.hlsl') -Destination (Join-Path $labOutput 'shaders') -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.md') -Destination $labOutput -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'launch.ps1') -Destination $labOutput -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'launch.cmd') -Destination $labOutput -Force
Write-Output "Built $exe"
Write-Output 'Shaders beside the executable are editable; rebuilding refreshes them from tools/shader_lab/shaders.'
