@echo off
setlocal
set "SHADER_LAB_EXE=%~dp0shader_lab.exe"
if not exist "%SHADER_LAB_EXE%" set "SHADER_LAB_EXE=%~dp0..\..\_output\shader-lab\shader_lab.exe"
if not exist "%SHADER_LAB_EXE%" (
  echo Build the shader lab with tools\shader_lab\build.ps1 first.
  pause
  exit /b 1
)
"%SHADER_LAB_EXE%" %*
if errorlevel 1 pause
