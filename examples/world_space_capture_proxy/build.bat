@echo off
rem Builds build\d3d9.dll with Visual Studio.
rem   build.bat        for a 32-bit game
rem   build.bat x64    for a 64-bit game
setlocal
cd /d "%~dp0"
set "ARCH=%~1"
if "%ARCH%"=="" set "ARCH=x86"
if not defined XXHASH_DIR set "XXHASH_DIR=..\..\src\util\xxHash"
if not exist "%XXHASH_DIR%\xxhash.h" (
  echo xxhash.h was not found in %XXHASH_DIR%. Set XXHASH_DIR to the folder that holds it.
  exit /b 1
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" (
  echo No Visual Studio with the C++ tools was found.
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" %ARCH% >nul || exit /b 1
if not exist build mkdir build
cl /nologo /std:c++17 /O2 /MT /EHsc /W4 /D_CRT_SECURE_NO_WARNINGS /I "%XXHASH_DIR%" /Fobuild\ /Febuild\d3d9.dll /LD src\*.cpp /link /def:src\d3d9.def || exit /b 1
echo Built %CD%\build\d3d9.dll for %ARCH%
