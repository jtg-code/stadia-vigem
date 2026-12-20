@echo off
rem dev.cmd -- Lokaler Bau: dev.cmd <x86|x64> <DEBUG|RELEASE> [test|e2e]
rem Sucht Visual Studio per vswhere, ruft vcvarsall auf und startet Build.ps1
rem mit -SkipBuildToolsSetup (keine Modul-Installation aus der PSGallery).
setlocal
set "ARCH=%~1"
set "CFG=%~2"
set "MODE=%~3"
if "%ARCH%"=="" set "ARCH=x64"
if "%CFG%"=="" set "CFG=RELEASE"
if /i not "%ARCH%"=="x86" if /i not "%ARCH%"=="x64" (
    echo dev.cmd: Architektur muss x86 oder x64 sein.
    exit /b 2
)
if /i not "%CFG%"=="DEBUG" if /i not "%CFG%"=="RELEASE" (
    echo dev.cmd: Konfiguration muss DEBUG oder RELEASE sein.
    exit /b 2
)

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo dev.cmd: vswhere.exe nicht gefunden. Ist Visual Studio installiert?
    exit /b 3
)
set "VSPATH="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSPATH=%%i"
if "%VSPATH%"=="" (
    echo dev.cmd: Keine Visual-Studio-Installation gefunden.
    exit /b 3
)

call "%VSPATH%\VC\Auxiliary\Build\vcvarsall.bat" %ARCH% >nul
if errorlevel 1 (
    echo dev.cmd: vcvarsall.bat ist fehlgeschlagen.
    exit /b 3
)

pushd "%~dp0.."
set "EXTRA="
if /i "%MODE%"=="test" set "EXTRA=-RunTests"
if /i "%MODE%"=="e2e" set "EXTRA=-E2E"
powershell -NoProfile -ExecutionPolicy Bypass -Command "& .\Build.ps1 -Configuration %CFG% -Architecture %ARCH% -SkipBuildToolsSetup 1 %EXTRA%; exit $LASTEXITCODE"
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
