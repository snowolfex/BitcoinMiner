@echo off
REM ============================================================
REM  Bitcoin Miner - native Windows build script
REM  Tries MSVC (cl) first, then falls back to MinGW g++.
REM ============================================================
setlocal enabledelayedexpansion
cd /d "%~dp0"
set "OUTPUT=%~dp0BitcoinMiner.exe"
set "OBJECT=%~dp0main.obj"
if /i "%~1"=="--preview" (
    if not exist "%~dp0preview" mkdir "%~dp0preview"
    if errorlevel 1 exit /b 1
    set "OUTPUT=%~dp0preview\BitcoinMiner.exe"
    set "OBJECT=%~dp0preview\main.obj"
) else if not "%~1"=="" (
    echo Usage: build.bat [--preview]
    exit /b 2
)

echo.
echo === Building %OUTPUT% ===
echo.

REM --- Try MSVC via vswhere -------------------------------------------------
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
)

if defined VSPATH (
    if exist "!VSPATH!\VC\Auxiliary\Build\vcvars64.bat" (
        echo Using MSVC at: !VSPATH!
        call "!VSPATH!\VC\Auxiliary\Build\vcvars64.bat" >nul
        cl /nologo /EHsc /O2 /std:c++17 /DNDEBUG main.cpp /Fo:"!OBJECT!" /Fe:"!OUTPUT!" /link user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib ws2_32.lib uxtheme.lib comdlg32.lib d3d11.lib dxgi.lib d3dcompiler.lib pdh.lib gdiplus.lib dwmapi.lib
        if errorlevel 1 goto :mingw
        del /q "!OBJECT!" 2>nul
        echo.
        echo === BUILD OK: !OUTPUT! ===
        goto :done
    )
)

REM --- Fall back to MinGW g++ ------------------------------------------------
:mingw
where g++ >nul 2>nul
if %errorlevel%==0 (
    echo Using MinGW g++
    g++ -O2 -std=c++17 main.cpp -o "!OUTPUT!" -lcomctl32 -lgdi32 -luser32 -lshell32 -ladvapi32 -lws2_32 -luxtheme -lcomdlg32 -ld3d11 -ldxgi -ld3dcompiler -lpdh -lgdiplus -ldwmapi -lwinhttp -mwindows -municode -static
    if errorlevel 1 exit /b 1
    echo.
    echo === BUILD OK: !OUTPUT! ===
    goto :done
)

echo.
echo ERROR: Build failed or no usable compiler found. Use --preview to preserve a running root executable.
exit /b 1

:done
if /i "%~1"=="--preview" (
    copy /y "%~dp0sha256d_solver.py" "%~dp0preview\sha256d_solver.py" >nul
    if errorlevel 1 exit /b 1
)
endlocal
