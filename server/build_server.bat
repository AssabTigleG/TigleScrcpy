@echo off
setlocal enabledelayedexpansion

echo =======================================
echo Building Minimal TigleScrcpy DEX Server
echo =======================================

set "ANDROID_JAR=C:\Users\AssabTigle\scoop\apps\android-clt\current\platforms\android-35\android.jar"
if not exist "%ANDROID_JAR%" (
    echo [ERROR] android.jar not found at %ANDROID_JAR%
    exit /b 1
)

if exist out rmdir /s /q out
mkdir out

javac -source 8 -target 8 -bootclasspath "%ANDROID_JAR%" -d out src\com\genymobile\scrcpy\Server.java
if %ERRORLEVEL% neq 0 (
    echo [ERROR] javac compilation failed.
    exit /b %ERRORLEVEL%
)

call d8 --release --min-api 26 --lib "%ANDROID_JAR%" --output ..\bin\scrcpy-server.jar out\com\genymobile\scrcpy\*.class
if %ERRORLEVEL% neq 0 (
    echo [ERROR] d8 DEX compilation failed.
    exit /b %ERRORLEVEL%
)

move /y ..\bin\scrcpy-server.jar ..\bin\scrcpy-server >nul
rmdir /s /q out
echo [SUCCESS] Built ..\bin\scrcpy-server
