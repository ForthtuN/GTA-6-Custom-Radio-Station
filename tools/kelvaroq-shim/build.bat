@echo off
REM ============================================================================
REM build.bat — compila kelvaroq-radio-shim.dll y test_shim.exe (x64, MSVC)
REM Uso:  cmd /c build.bat
REM Salida en .\build\
REM ============================================================================
setlocal EnableExtensions

set "VSROOT="
if exist "D:\Microsoft Visual Studio\2022\VC\Auxiliary\Build\vcvars64.bat" set "VSROOT=D:\Microsoft Visual Studio\2022"
if not defined VSROOT (
  if exist "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" (
    for /f "usebackq delims=" %%i in (`"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
  )
)
if not defined VSROOT (
  for /d %%d in ("C:\Program Files*\Microsoft Visual Studio*") do (
    if exist "%%~fd\VC\Auxiliary\Build\vcvars64.bat" set "VSROOT=%%~fd"
  )
)
if not defined VSROOT (
  echo [build] ERROR: no se encontro vcvars64.bat
  exit /b 1
)
echo [build] VSROOT=%VSROOT%
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo [build] ERROR: vcvars64 fallo & exit /b 1 )

cd /d "%~dp0"
if not exist build mkdir build

echo [build] compilando kelvaroq-radio-shim.dll ...
cl /nologo /c /std:c++17 /O2 /W3 /MT /D_CRT_SECURE_NO_WARNINGS /Fobuild\kelvaroq-radio-shim.obj kelvaroq-radio-shim.cpp
if errorlevel 1 ( echo [build] ERROR: compilacion del shim fallo & exit /b 1 )
cl /nologo /LD /Fe:build\kelvaroq-radio-shim.dll /Fdbuild\kelvaroq-radio-shim.pdb build\kelvaroq-radio-shim.obj kernel32.lib
if errorlevel 1 ( echo [build] ERROR: link del shim fallo & exit /b 1 )

echo [build] compilando test_shim.exe ...
cl /nologo /std:c++17 /O2 /W3 /MT /D_CRT_SECURE_NO_WARNINGS /Fobuild\test_shim.obj /Fe:build\test_shim.exe test_shim.cpp kernel32.lib
if errorlevel 1 ( echo [build] ERROR: compilacion del test fallo & exit /b 1 )

echo [build] OK
dir /b build
endlocal