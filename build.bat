@echo off
setlocal enabledelayedexpansion

echo =======================================
echo Building TigleScrcpy (Zero-CRT Release)
echo =======================================

where cl.exe >nul 2>nul
if %ERRORLEVEL% neq 0 (
    echo Initializing MSVC x64 environment...
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VS_PATH=%%i"
    )
    if exist "!VS_PATH!\VC\Auxiliary\Build\vcvars64.bat" (
        call "!VS_PATH!\VC\Auxiliary\Build\vcvars64.bat"
    ) else (
        echo [ERROR] Could not find Visual Studio C++ toolchain.
        exit /b 1
    )
)

if not exist bin mkdir bin

rc.exe /nologo /fo bin\resource.res src\resource.rc
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Resource compilation failed.
    exit /b %ERRORLEVEL%
)

cl.exe /nologo /c /O1 /GS- /W4 /permissive- /utf-8 /std:c++20 src\crt_stubs.cpp /Focrt_stubs.obj
if %ERRORLEVEL% neq 0 (
    echo [ERROR] CRT stubs compilation failed.
    exit /b %ERRORLEVEL%
)

cl.exe /nologo /O1 /Oi /GS- /Gs65536 /GR- /GL /Gy /W4 /permissive- /utf-8 /std:c++20 /DUNICODE /D_UNICODE ^
    src\main.cpp src\adb.cpp src\decoder.cpp src\protocol.cpp src\watch.cpp ^
    crt_stubs.obj bin\resource.res ^
    /link /SUBSYSTEM:WINDOWS /NODEFAULTLIB /ENTRY:wWinMainCRTStartup /LTCG /OPT:REF /OPT:ICF /OUT:bin\TigleScrcpy.exe ^
    kernel32.lib user32.lib gdi32.lib shell32.lib ws2_32.lib d3d11.lib dxgi.lib mfplat.lib ole32.lib advapi32.lib dwmapi.lib comctl32.lib winmm.lib

if %ERRORLEVEL% equ 0 (
    echo.
    echo [SUCCESS] Built bin\TigleScrcpy.exe successfully!
    del *.obj 2>nul
    del bin\resource.res 2>nul
) else (
    echo.
    echo [ERROR] Build failed.
    exit /b %ERRORLEVEL%
)
