@echo off
rem Build the YMM4 OpenFX sample.
rem Uses the CMake/Ninja shipped with Visual Studio, which avoids the MSBuild
rem Windows SDK selection problem (MSB8037) seen with preview SDKs.
setlocal

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo vswhere.exe not found. Install Visual Studio 2022 or the Build Tools.
    exit /b 1
)

set "VS="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * ^
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
        -property installationPath`) do set "VS=%%i"

if "%VS%"=="" (
    echo No Visual Studio installation with the C++ toolset was found.
    echo Install the "Desktop development with C++" workload.
    exit /b 1
)

set "CMAKE_DIR=%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
set "NINJA_DIR=%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
set "PATH=%CMAKE_DIR%;%NINJA_DIR%;%PATH%"

call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

if not exist "%~dp0external\openfx\include\ofxCore.h" (
    echo OpenFX headers not found in external\openfx.
    echo Run: git clone --depth 1 --branch OFX_Release_1.5.1 https://github.com/AcademySoftwareFoundation/openfx.git external/openfx
    exit /b 1
)

cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%~dp0build" || exit /b 1

echo.
echo bundle: %~dp0build\bundle\ymm4-sample.ofx.bundle
