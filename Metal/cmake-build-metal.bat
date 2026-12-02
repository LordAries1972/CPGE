@echo off
rem ============================================================================
rem cmake-build-metal.bat — Windows host: shader + syntax WORKSTATION.
rem
rem DECISION (taken on Daniel's behalf, 2 Dec 2026 — Daniel can overturn it
rem at review): this .bat IS wanted, in this form — a shader + syntax
rem workstation, NOT a build host. The old "prep-only" label is superseded
rem (METAL_FILE_PLAN.md §D.4, revised verdict 2 Dec 2026): Apple's Metal
rem Developer Tools for Windows genuinely compile .metal shaders on Windows,
rem so this script does real, verifiable work. What it still cannot do is
rem listed below, and it says so plainly every time it runs.
rem
rem WHAT THIS .bat CAN HONESTLY DO:
rem   1. Compile .metal shaders to .air then .metallib with Apple's Metal
rem      Developer Tools for Windows (free, needs an Apple developer
rem      account; `metal`, `metallib` / `metal-ar`, TextureConverter;
rem      version 4.0 current at research time, 2 Dec 2026).
rem   2. Convert DXIL/HLSL shaders to Metal-loadable code with the Metal
rem      Shader Converter for Windows (SM 6.0-6.6, Windows 10 + VS 2019+),
rem      if it is installed.
rem   3. Syntax-check C++ files that do NOT include the metal-cpp headers,
rem      with a Windows Clang, if installed.
rem
rem WHAT IT CANNOT DO (and must say so plainly — it refuses to pretend):
rem   link, bundle, sign, notarise, run, or install a macOS/iOS app.
rem Linking needs the real Apple SDK frameworks (Metal, Foundation,
rem QuartzCore, AppKit/UIKit — precisely the headers the build analysis
rem proves are absent from the vendored tree), the ObjC runtime, and
rem Apple `ld`. Code signing needs `codesign` + `security` talking to the
rem macOS Keychain / Secure Enclave. iOS install needs Xcode /
rem provisioning / a device or simulator — all macOS processes.
rem
rem CORRECTION (2 Dec 2026): the earlier design claimed this .bat could
rem "syntax-check C++ against the vendored metal-cpp headers". That is
rem WRONG as stated. The vendored headers include <objc/message.h> and
rem <objc/runtime.h> (NSObject.hpp:29-30, NSPrivate.hpp:25) and
rem <CoreFoundation/CoreFoundation.h> (NSTypes.hpp:27) — Apple SDK headers
rem that do not exist on Windows. Any translation unit that includes
rem <Metal/Metal.hpp> CANNOT be syntax-checked on Windows with a plain
rem Clang; only pure-C++ files that avoid the metal-cpp headers can.
rem This script checks for metal-cpp includes first and refuses those
rem files with the exact reason, instead of failing mysteriously.
rem
rem It must NOT patch Includes.h, must NOT bump Version.id, and must NOT
rem claim a build succeeded. It produces no binary.
rem
rem Supported routes to a real, runnable Metal binary (printed at the end
rem of every run): a real Mac (Mac mini is the usual cheapest host), a
rem rented Mac (MacStadium / MacinCloud, AWS EC2 Mac, Scaleway), hosted
rem macOS CI runners (GitHub Actions macOS — free for this public repo on
rem standard runners), the Linux osxcross route (Metal/check_linux_host.sh),
rem or Apple's "Mac Remote Developer Tools for Windows" / Game Porting
rem Toolkit path (which still compiles/signs on a Mac remotely from
rem Visual Studio on PC).
rem
rem Usage:
rem   Metal\cmake-build-metal.bat [shaders] [syntax] [all] [help]
rem     shaders   Compile Assets\Shaders\*.metal to .metallib (default if
rem               no directive is given).
rem     syntax    Syntax-check the pure-C++ Metal files that do not include
rem               metal-cpp headers (with clang++ if installed).
rem     all       shaders + syntax.
rem     help      Lists every directive.
rem
rem ============================================================================
rem DEPENDENCY SECTION — read this first when a dependency moves.
rem Every dependency this script knows about, with its pinned version, where
rem to get it, where in this script it is used, and exactly what to change
rem when it moves.
rem ----------------------------------------------------------------------------
rem 1. Metal Developer Tools for Windows (HARD for the shader step)
rem    Pinned version : 4.0 (current at research time, 2 Dec 2026)
rem    Download URL   : Apple Developer downloads — needs a free Apple
rem                     developer account login. No direct download URL:
rem                     the tools are behind the Apple ID login, so this
rem                     script CANNOT download them — it detects them,
rem                     prints the exact install steps, and asks for the
rem                     path once installed (METAL_TOOLS_DIR below).
rem    Used in        : :find_mdt / :do_shaders below (metal.exe,
rem                     metallib.exe / metal-ar.exe).
rem    TO UPDATE      : if Apple renames the tools or the download location,
rem                     change the tool names in :find_mdt and the printed
rem                     steps in :mdt_missing_steps.
rem 2. Metal Shader Converter for Windows (SOFT — optional shader conversion)
rem    Pinned version : ships with the Game Porting Toolkit downloads
rem                     (SM 6.0-6.6, Windows 10 + VS 2019+)
rem    Download URL   : https://developer.apple.com/games/game-porting-toolkit/
rem    Used in        : :do_convert below (metal-shader-converter.exe, if found).
rem    TO UPDATE      : if Apple renames the converter, change the tool name
rem                     in :do_convert and the printed steps there.
rem 3. Clang for Windows (SOFT — syntax checks only)
rem    Pinned version : any recent LLVM Clang (no pin — clang++ on PATH)
rem    Download URL   : https://llvm.org/ (LLVM installer for Windows)
rem    Used in        : :do_syntax below (clang++ -fsyntax-only -std=c++17).
rem    TO UPDATE      : if the syntax-check flags change, change them in
rem                     :do_syntax below.
rem 4. metal-cpp headers (vendored, in this Metal\ folder — read-only)
rem    Pinned version : vendored metal-cpp (136 .hpp)
rem    Used in        : :do_syntax below — files that include metal-cpp
rem                     headers are REFUSED (see the CORRECTION above).
rem    TO UPDATE      : Daniel replaces the vendored headers; nothing to
rem                     change here.
rem ============================================================================

setlocal EnableDelayedExpansion

rem --- Paths (this .bat lives in Metal\, the repo root is one level up) ---
set "SCRIPT_DIR=%~dp0"
rem Strip the trailing backslash from %~dp0 for clean joins.
if "%SCRIPT_DIR:~-1%"=="\" set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"
set "PROJECT_ROOT=%SCRIPT_DIR%\.."
set "SHADER_DIR=%PROJECT_ROOT%\Assets\Shaders"
set "METALLIB_DIR=%PROJECT_ROOT%\Assets\Shaders"
rem METAL_TOOLS_DIR: where the Metal Developer Tools for Windows are
rem installed, once Daniel installs them. Override per-run with:
rem   set METAL_TOOLS_DIR=C:\path\to\MetalDeveloperTools
rem or pass it as an environment variable. The script asks for the path
rem once installed (see :mdt_missing_steps) — it never guesses.
if not defined METAL_TOOLS_DIR set "METAL_TOOLS_DIR="

set "DO_SHADERS="
set "DO_SYNTAX="
set "DO_CONVERT="

rem --- Argument parsing ---
:parse_args
if "%~1"=="" goto :args_done
if /i "%~1"=="help" goto :show_help
if /i "%~1"=="-h" goto :show_help
if /i "%~1"=="--help" goto :show_help
if /i "%~1"=="-help" goto :show_help
if /i "%~1"=="shaders" set "DO_SHADERS=1" & shift & goto :parse_args
if /i "%~1"=="syntax" set "DO_SYNTAX=1" & shift & goto :parse_args
if /i "%~1"=="convert" set "DO_CONVERT=1" & shift & goto :parse_args
if /i "%~1"=="all" set "DO_SHADERS=1" & set "DO_SYNTAX=1" & set "DO_CONVERT=1" & shift & goto :parse_args
echo ERROR: Unknown directive '%~1' — use shaders, syntax, convert, all, or help.
exit /b 1
:args_done

rem No directive given: default to the shader step (the real work).
if not defined DO_SHADERS if not defined DO_SYNTAX if not defined DO_CONVERT set "DO_SHADERS=1"

echo.
echo ============================================================================
echo  CPGE Metal workstation (Windows) — shader + syntax ONLY
echo  This is NOT a build host. It cannot link, sign, notarise, run, or
echo  install a macOS/iOS app. See the header of this .bat for the routes
echo  that can (a real Mac, a rented Mac, GitHub Actions macOS runners,
echo  Linux osxcross, or Mac Remote Developer Tools driving a real Mac).
echo ============================================================================
echo.

set "WORK_FAILED="

if defined DO_SHADERS call :do_shaders
if defined DO_CONVERT call :do_convert
if defined DO_SYNTAX call :do_syntax

echo.
echo ----------------------------------------------------------------------------
echo  Routes to a real, runnable Metal binary (this .bat cannot do any of them):
echo    - A real Mac (Mac mini is the usual cheapest host) — run
echo      Metal\cmake-build-macos.sh / Metal\cmake-build-ios.sh there.
echo    - A rented Mac: MacStadium / MacinCloud, AWS EC2 Mac, Scaleway.
echo    - GitHub Actions macOS runners — free for this public repo on
echo      standard runners.
echo    - Linux osxcross route: Metal\check_linux_host.sh (design proposal —
echo      compiles + links a Mach-O binary, but no .metallib, no signing,
echo      no running).
echo    - Mac Remote Developer Tools for Windows (Game Porting Toolkit 4):
echo      Visual Studio drives a real Mac as the build host.
echo ----------------------------------------------------------------------------
echo.

if defined WORK_FAILED (
    echo WORKSTATION RESULT: some steps failed — see above. No binary was produced
    echo (this script never produces one).
    exit /b 1
)
echo WORKSTATION RESULT: done. No binary was produced (this script never produces one).
exit /b 0

:show_help
echo.
echo %~nx0 - Windows shader + syntax workstation for the CPGE Metal port
echo.
echo Usage:
echo   %~nx0 [shaders] [syntax] [convert] [all] [help]
echo.
echo Directives:
echo   shaders   Compile Assets\Shaders\*.metal to .air then .metallib with
echo             Apple's Metal Developer Tools for Windows (default when no
echo             directive is given).
echo   syntax    Syntax-check the pure-C++ Metal files that do NOT include
echo             metal-cpp headers, with clang++ if installed. Files that
echo             include metal-cpp headers are refused with the reason
echo             (Apple SDK headers do not exist on Windows).
echo   convert   Convert DXIL/HLSL shaders to Metal-loadable code with the
echo             Metal Shader Converter for Windows, if installed.
echo   all       shaders + syntax + convert.
echo   help      Shows this list. Aliases: -h  --help  -help
echo.
echo What this .bat CANNOT do: link, bundle, sign, notarise, run, or install
echo a macOS/iOS app. It does not patch Includes.h and does not bump
echo Version.id. A runnable, signed Metal binary needs a Mac (or a Linux
echo osxcross build — see Metal\check_linux_host.sh).
echo.
echo Metal Developer Tools for Windows: free, needs an Apple developer
echo account. Set METAL_TOOLS_DIR to the install folder once installed, e.g.:
echo   set METAL_TOOLS_DIR=C:\MetalDeveloperTools
echo.
exit /b 0

rem --- Find the Metal Developer Tools for Windows ---------------------------
rem Prints the tool dir or nothing. Checks METAL_TOOLS_DIR first, then PATH
rem (metal.exe), then the common install locations. Never guesses a version.
:find_mdt
set "MDT_DIR="
if defined METAL_TOOLS_DIR (
    if exist "%METAL_TOOLS_DIR%\metal.exe" set "MDT_DIR=%METAL_TOOLS_DIR%" & exit /b 0
    if exist "%METAL_TOOLS_DIR%\bin\metal.exe" set "MDT_DIR=%METAL_TOOLS_DIR%\bin" & exit /b 0
)
for /f "delims=" %%P in ('where metal.exe 2^>nul') do (
    set "MDT_DIR=%%~dpP"
    exit /b 0
)
if exist "%ProgramFiles%\Metal Developer Tools\metal.exe" set "MDT_DIR=%ProgramFiles%\Metal Developer Tools" & exit /b 0
if exist "%ProgramFiles(x86)%\Metal Developer Tools\metal.exe" set "MDT_DIR=%ProgramFiles(x86)%\Metal Developer Tools" & exit /b 0
exit /b 0

:mdt_missing_steps
echo ERROR: Metal Developer Tools for Windows not found — the shader step needs them.
echo   The tools CANNOT be downloaded by this script: they need a free Apple
echo   developer account login (Apple ID + licence acceptance).
echo   Install them by hand:
echo     1. Sign in at https://developer.apple.com/download/ with your Apple ID.
echo     2. Download "Metal Developer Tools for Windows" (version 4.0 current
echo        at research time, 2 Dec 2026) and install it.
echo     3. Then tell this script where they are, either once per run:
echo            set METAL_TOOLS_DIR=C:\path\to\MetalDeveloperTools
echo        or by putting metal.exe on PATH.
echo   TO UPDATE: if Apple renames the tools or the download location, change
echo   the tool names in :find_mdt and these steps in :mdt_missing_steps.
echo   (Dependency 1 in the DEPENDENCY SECTION at the top of this file.)
exit /b 0

rem --- Shader step: .metal -> .air -> .metallib -------------------------------
:do_shaders
echo [shaders] Compiling .metal shaders with the Metal Developer Tools for Windows...
call :find_mdt
if not defined MDT_DIR (
    call :mdt_missing_steps
    set "WORK_FAILED=1"
    exit /b 0
)
echo [shaders] Metal Developer Tools found: %MDT_DIR%
if not exist "%SHADER_DIR%\*.metal" (
    echo [shaders] NOTE: no .metal files in %SHADER_DIR% yet — the shader
    echo   translations are created by the engine workers (file plan §C).
    echo   Nothing to compile; this step is a no-op until they land.
    exit /b 0
)
set "SHADER_FAIL="
for %%F in ("%SHADER_DIR%\*.metal") do (
    echo [shaders] %%~nxF -^> %%~nF.air -^> %%~nF.metallib
    "%MDT_DIR%\metal.exe" -c "%%F" -o "%METALLIB_DIR%\%%~nF.air"
    if errorlevel 1 (
        echo [shaders] ERROR: metal failed on %%~nxF — see the error above.
        set "SHADER_FAIL=1"
    ) else (
        if exist "%MDT_DIR%\metallib.exe" (
            "%MDT_DIR%\metallib.exe" "%METALLIB_DIR%\%%~nF.air" -o "%METALLIB_DIR%\%%~nF.metallib"
        ) else (
            if exist "%MDT_DIR%\metal-ar.exe" (
                "%MDT_DIR%\metal-ar.exe" r "%METALLIB_DIR%\%%~nF.metallib" "%METALLIB_DIR%\%%~nF.air"
            ) else (
                echo [shaders] ERROR: neither metallib.exe nor metal-ar.exe found in %MDT_DIR%.
                set "SHADER_FAIL=1"
            )
        )
        if errorlevel 1 (
            echo [shaders] ERROR: metallib failed on %%~nF.air — see the error above.
            set "SHADER_FAIL=1"
        ) else (
            echo [shaders] OK: %METALLIB_DIR%\%%~nF.metallib
        )
    )
)
if defined SHADER_FAIL set "WORK_FAILED=1"
exit /b 0

rem --- Converter step: DXIL/HLSL -> Metal-loadable code (optional) ------------
:do_convert
echo [convert] Metal Shader Converter for Windows (optional)...
set "MSC_EXE="
for /f "delims=" %%P in ('where metal-shader-converter.exe 2^>nul') do set "MSC_EXE=%%P"
if not defined MSC_EXE (
    echo [convert] NOTE: Metal Shader Converter not found — skipping. It ships
    echo   with the Game Porting Toolkit downloads from
    echo   https://developer.apple.com/games/game-porting-toolkit/
    echo   (Windows 10 + VS 2019+, SM 6.0-6.6). Conversion is optional: the
    echo   .metal translations in Assets\Shaders are the primary path.
    echo   TO UPDATE: if Apple renames the converter, change the tool name
    echo   in :do_convert. (Dependency 2 in the DEPENDENCY SECTION.)
    exit /b 0
)
echo [convert] Converter found: %MSC_EXE%
echo [convert] NOTE: no DXIL/HLSL shader is currently routed through the
echo   converter — CPGE shaders come from the .metal translations
echo   (file plan §C). This step is a placeholder until a shader needs it;
echo   run the converter by hand for a specific file, e.g.:
echo     "%MSC_EXE%" -i input.dxil -o output.metallib
exit /b 0

rem --- Syntax step: pure-C++ files only ---------------------------------------
rem Files that include metal-cpp headers are REFUSED (correction, 2 Dec 2026):
rem the vendored headers need <objc/runtime.h> + <CoreFoundation/...>, which
rem do not exist on Windows. Only files that avoid metal-cpp headers can be
rem syntax-checked here.
:do_syntax
echo [syntax] Syntax-checking pure-C++ Metal files (clang++ -fsyntax-only -std=c++17)...
where clang++ >nul 2>&1
if errorlevel 1 (
    echo [syntax] NOTE: clang++ not found on PATH — skipping syntax checks.
    echo   Install LLVM Clang for Windows from https://llvm.org/ and put
    echo   clang++ on PATH, then re-run. (Dependency 3 in the DEPENDENCY
    echo   SECTION at the top of this file.)
    exit /b 0
)
set "SYNTAX_FAIL="
for %%F in ("%PROJECT_ROOT%\METALRenderer.cpp" "%PROJECT_ROOT%\METAL_RenderFrame.cpp" "%PROJECT_ROOT%\METALModels.cpp" "%PROJECT_ROOT%\macos-metal-render.cpp" "%PROJECT_ROOT%\ios-metal-render.cpp") do (
    if exist "%%F" (
        findstr /i /c:"Metal/Metal.hpp" /c:"Metal.hpp" /c:"#include <Metal" "%%F" >nul 2>&1
        if not errorlevel 1 (
            echo [syntax] REFUSED: %%~nxF includes metal-cpp headers — it
            echo   cannot be syntax-checked on Windows (needs Apple SDK
            echo   headers ^<objc/runtime.h^> and ^<CoreFoundation/...^>).
            echo   It will be checked on a Mac (or via osxcross + SDK).
        ) else (
            clang++ -fsyntax-only -std=c++17 -I"%PROJECT_ROOT%" -I"%PROJECT_ROOT%\include" -I"%PROJECT_ROOT%\nlohmann" "%%F"
            if errorlevel 1 (
                echo [syntax] ERROR: syntax check failed for %%~nxF — see above.
                set "SYNTAX_FAIL=1"
            ) else (
                echo [syntax] OK: %%~nxF
            )
        )
    ) else (
        echo [syntax] NOTE: %%~nxF does not exist yet — the engine workers
        echo   create it (file plan §A). Skipping.
    )
)
if defined SYNTAX_FAIL set "WORK_FAILED=1"
exit /b 0
