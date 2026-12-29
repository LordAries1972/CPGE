@echo off
setlocal

:: Anchor all file operations to the directory containing this script so the
:: build works correctly regardless of the caller's working directory.
set "SCRIPT_DIR=%~dp0"

:: cmake-build <renderer> <Debug|Release>
::   renderer : dx11 | dx12 | opengl | vulkan | all
::   config   : debug | release  (default: Debug)
::
:: Examples:
::   cmake-build dx11 debug
::   cmake-build vulkan release
::   cmake-build all debug          <- builds every pipeline in Debug
::   cmake-build all release        <- builds every pipeline in Release
::   cmake-build clean
::   cmake-build help               <- lists every directive (also -h, --help, /?)

:: Split the command line into the positional arguments (renderer, config) and the
:: optional -clean switch, which may appear anywhere.  Without -clean the existing
:: build\<Renderer>\<Config> tree (objects, PCH, binaries) is reused, so only changed
:: sources are recompiled.
set "ARG1="
set "ARG2="
set "CLEAN_BUILD="
set "CLEAN_ARG="
set "EXTRA_ARGS="
for %%A in (%*) do (
    if /i "%%~A"=="-clean" (
        set "CLEAN_BUILD=1"
        set "CLEAN_ARG=-clean"
    ) else if not defined ARG1 (
        set "ARG1=%%~A"
    ) else if not defined ARG2 (
        set "ARG2=%%~A"
    ) else (
        set "EXTRA_ARGS=1"
    )
)

:: --- Help (checked first so it works even when cmake is not installed) ---
if /i "%ARG1%"=="help"   goto :help
if /i "%ARG1%"=="-h"     goto :help
if /i "%ARG1%"=="--help" goto :help
if /i "%ARG1%"=="/h"     goto :help
if "%ARG1%"=="/?"        goto :help

:: Reject typos before changing source files or consuming a build number.
if defined EXTRA_ARGS (
    echo ERROR: Too many arguments. Use cmake-build help for usage.
    exit /b 1
)
if not "%ARG2%"=="" if /i not "%ARG2%"=="debug" if /i not "%ARG2%"=="release" (
    echo ERROR: Configuration must be Debug or Release.
    exit /b 1
)

:: Locate cmake from PATH — no hardcoded path.
set CMAKE_EXE=
for %%X in (cmake.exe) do set CMAKE_EXE=%%~$PATH:X
if "%CMAKE_EXE%"=="" (
    echo ERROR: cmake not found on PATH. Install CMake and add it to your PATH.
    exit /b 1
)

:: --- Detect OS ---
set DETECTED_OS=Unknown
if /i "%OS%"=="Windows_NT" set DETECTED_OS=Windows

:: --- Clean ---
if /i "%ARG1%"=="clean" (
    echo Cleaning all build directories and compiled artifacts...
    if exist "%SCRIPT_DIR%build"              rmdir /s /q "%SCRIPT_DIR%build"
    if exist "%SCRIPT_DIR%x64"               rmdir /s /q "%SCRIPT_DIR%x64"
    if exist "%SCRIPT_DIR%CrossPla.2bd3f178" rmdir /s /q "%SCRIPT_DIR%CrossPla.2bd3f178"
    pushd "%SCRIPT_DIR%"
    for %%F in (*.pdb *.ilk *.obj *.pch *.idb) do (
        if exist "%%F" del /q "%%F"
    )
    popd
    echo Clean complete.
    goto :end
)

:: --- Usage ---
if "%ARG1%"=="" (
    echo.
    echo Usage: cmake-build ^<renderer^> [Debug^|Release] [-clean]
    echo   -clean    : wipe precompiled headers/objects first for a fresh compile
    echo               ^(without it, the existing binaries are reused^)
    echo   Renderers : dx11  dx12  opengl  vulkan
    echo   Special   : all   ^(builds every pipeline in the specified config^)
    echo   Config    : debug  release  ^(default: Debug^)
    echo.
    echo Examples:
    echo   cmake-build dx11 debug
    echo   cmake-build vulkan release
    echo   cmake-build all debug
    echo   cmake-build all release
    echo   cmake-build clean
    echo.
    echo Run "cmake-build help" for the full list of directives.
    exit /b 1
)

:: --- Build ALL pipelines ---
:: Iterates over every known renderer, calling this script for each one so
:: that Includes.h patching, OS validation, and the build steps run as normal.
:: DirectX pipelines are skipped automatically on non-Windows hosts.
if /i "%ARG1%"=="all" (
    setlocal enabledelayedexpansion

    set "ALL_CONFIG=Debug"
    if /i "%ARG2%"=="release" set "ALL_CONFIG=Release"
    if /i "%ARG2%"=="debug"   set "ALL_CONFIG=Debug"

    echo.
    echo ============================================================
    echo  Building ALL render pipelines  --  Config: !ALL_CONFIG!
    echo ============================================================
    echo.

    set /a ALL_FAIL_COUNT=0
    set "ALL_PASS_LIST="
    set "ALL_FAIL_LIST="
    set "IS_FIRST_BUILD=1"
    set "SKIP_INSTALL=1"

    for %%R in (dx11 dx12 opengl vulkan) do (
        set "SKIP_RENDERER=0"
        if /i "%%R"=="dx11" if /i not "!DETECTED_OS!"=="Windows" set "SKIP_RENDERER=1"
        if /i "%%R"=="dx12" if /i not "!DETECTED_OS!"=="Windows" set "SKIP_RENDERER=1"

        if "!SKIP_RENDERER!"=="1" (
            echo   [SKIP] %%R  ^(DirectX not supported on !DETECTED_OS!^)
        ) else (
            echo.
            echo   ---- Building %%R !ALL_CONFIG! ----
            if "!IS_FIRST_BUILD!"=="0" set SKIP_VERSION_INCREMENT=1
            call "%~f0" %%R !ALL_CONFIG! !CLEAN_ARG!
            set "BUILD_ERR=!ERRORLEVEL!"
            set SKIP_VERSION_INCREMENT=
            set "IS_FIRST_BUILD=0"
            if "!BUILD_ERR!" NEQ "0" (
                set /a ALL_FAIL_COUNT+=1
                set "ALL_FAIL_LIST=!ALL_FAIL_LIST! %%R"
            ) else (
                set "ALL_PASS_LIST=!ALL_PASS_LIST! %%R"
            )
        )
    )

    echo.
    echo ============================================================
    echo  ALL BUILD SUMMARY  --  %DATE%  %TIME%
    if not "!ALL_PASS_LIST!"=="" echo   PASSED :!ALL_PASS_LIST!
    if not "!ALL_FAIL_LIST!"=="" echo   FAILED :!ALL_FAIL_LIST!
    echo ============================================================
    echo.

    :: --- Run install ONCE after all pipelines finish (only when all succeeded) ---
    if !ALL_FAIL_COUNT! EQU 0 (
        if /i "!ALL_CONFIG!"=="Debug" (
            if exist "%SCRIPT_DIR%install-debug.bat" (
                echo Running install-debug.bat ...
                call "%SCRIPT_DIR%install-debug.bat"
                if errorlevel 1 echo WARNING: install-debug.bat returned an error.
            ) else (
                echo WARNING: install-debug.bat not found -- skipping install.
            )
        )
        if /i "!ALL_CONFIG!"=="Release" (
            if exist "%SCRIPT_DIR%install-release.bat" (
                echo Running install-release.bat ...
                call "%SCRIPT_DIR%install-release.bat"
                if errorlevel 1 echo WARNING: install-release.bat returned an error.
            ) else (
                echo WARNING: install-release.bat not found -- skipping install.
            )
        )
    )

    if !ALL_FAIL_COUNT! GTR 0 (
        endlocal
        exit /b 1
    )
    endlocal
    goto :end
)

:: --- Map renderer argument to CMake string and Includes.h define ---
set RENDERER=
set RENDERER_DEFINE=

if /i "%ARG1%"=="dx11" (
    set RENDERER=DX11
    set RENDERER_DEFINE=__USE_DIRECTX_11__
)
if /i "%ARG1%"=="dx12" (
    set RENDERER=DX12
    set RENDERER_DEFINE=__USE_DIRECTX_12__
)
if /i "%ARG1%"=="opengl" (
    set RENDERER=OpenGL
    set RENDERER_DEFINE=__USE_OPENGL__
)
if /i "%ARG1%"=="vulkan" (
    set RENDERER=Vulkan
    set RENDERER_DEFINE=__USE_VULKAN__
)

if "%RENDERER%"=="" (
    echo Unknown renderer: "%ARG1%"
    echo Valid renderers: dx11  dx12  opengl  vulkan
    exit /b 1
)

:: --- Validate renderer against OS ---
:: DirectX 11 and 12 are Windows-only; OpenGL and Vulkan are cross-platform.
if /i "%DETECTED_OS%"=="Windows" goto :renderer_ok
if /i "%RENDERER%"=="DX11" (
    echo ERROR: DirectX 11 is only supported on Windows. Detected OS: %DETECTED_OS%
    exit /b 1
)
if /i "%RENDERER%"=="DX12" (
    echo ERROR: DirectX 12 is only supported on Windows. Detected OS: %DETECTED_OS%
    exit /b 1
)
:renderer_ok

:: --- Config ---
set CONFIG=Debug
if /i "%ARG2%"=="release" set CONFIG=Release
if /i "%ARG2%"=="debug"   set CONFIG=Debug

:: --- Version increment ---
:: First build step: bump Version.id build number by 1 and mirror it into BuildInfo.h.
if not defined SKIP_VERSION_INCREMENT (
    echo Incrementing build version...
    "%CMAKE_EXE%" -DVERSION_FILE="%SCRIPT_DIR%Version.id" -P "%SCRIPT_DIR%cmake\IncrementVersion.cmake"
    if errorlevel 1 (
        echo ERROR: Failed to increment build version -- build aborted.
        exit /b 1
    )
) else (
    echo Version increment skipped for this pipeline; already handled by the first build.
)
:: --- Patch Includes.h ---
:: Use PowerShell to comment out ALL Windows renderer #define lines, then
:: uncomment only the one matching the requested renderer.
:: Pattern: lines of the form [optional //][whitespace+]#define __USE_<X>__
:: The Windows block uses 8 spaces; Linux/Android use //#define (no gap),
:: so [ \t]+ after optional // safely targets only the Windows block.
echo Patching Includes.h: enabling %RENDERER_DEFINE% on %DETECTED_OS% ...
:: Includes.h is used throughout the engine. Preserve its timestamp when the
:: selected renderer is already active, so incremental builds stay incremental.
powershell -NoProfile -Command "& { $ErrorActionPreference='Stop'; $define='%RENDERER_DEFINE%'; $f='%SCRIPT_DIR%Includes.h'; $original=[IO.File]::ReadAllText($f); $t=$original; foreach ($d in @('DIRECTX_11','DIRECTX_12','OPENGL','VULKAN','RADEON')) { $t=$t -replace ('(?m)^(?://)?([ \t]+#define __USE_'+$d+'__)'), '//$1' }; $t=$t -replace ('(?m)^//([ \t]+#define '+$define+')'), '$1'; if ($t -cne $original) { for ($i=1; ; $i++) { try { [IO.File]::WriteAllText($f,$t); break } catch { if ($i -ge 30) { throw }; Write-Host '  Includes.h is in use by another program; retrying ...'; Start-Sleep -Seconds 1 } } } }"
if errorlevel 1 (
    echo ERROR: Failed to patch Includes.h — build aborted.
    exit /b 1
)
echo Includes.h patched.

:: Compiler processes may belong to another checkout or an active IDE build.
:: Leave their lifetime to MSBuild instead of terminating them globally.

set "BUILD_DIR=%SCRIPT_DIR%build\%RENDERER%\%CONFIG%"

:: -clean: wipe this pipeline's build tree (precompiled headers, object files, CMake
:: cache and binaries) so the compile below starts completely fresh.  Without the
:: switch the tree is kept and the build is incremental.
if defined CLEAN_BUILD (
    if exist "%BUILD_DIR%" (
        echo -clean: removing "%BUILD_DIR%" ^(precompiled headers and objects^) ...
        rmdir /s /q "%BUILD_DIR%"
        if exist "%BUILD_DIR%" (
            echo ERROR: Could not remove "%BUILD_DIR%" -- a file is probably locked.
            exit /b 1
        )
    )
)

if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

echo.
:: --- Extract GAME_NAME from Includes.h ---
set "GAME_NAME_VAL=UNKNOWN"
for /f "usebackq delims=" %%G in (`powershell -NoProfile -Command "if ([IO.File]::ReadAllText('%SCRIPT_DIR%Includes.h') -match '#define GAME_NAME\s+\W(\w+)') { $Matches[1] }"`) do set "GAME_NAME_VAL=%%G"

echo Building: OS=%DETECTED_OS%  Renderer=%RENDERER%  GameName=%GAME_NAME_VAL%  Config=%CONFIG%  Dir=%BUILD_DIR%
echo.

rem Seal the development credits.dat into credits.bin + CreditsSeal.h (skipped without Python: the committed pair is used).
where python >nul 2>nul && python "%SCRIPT_DIR%Tools\SealCredits.py"
"%CMAKE_EXE%" -S "%SCRIPT_DIR:~0,-1%" -B "%BUILD_DIR%" -G "Visual Studio 17 2022" -A x64 -DRENDERER:STRING=%RENDERER% -DGAME_NAME:STRING=%GAME_NAME_VAL%
if errorlevel 1 goto :error

:: cmake-build already handled the version; tell the CMake PRE_BUILD hook to skip.
set SKIP_VERSION_INCREMENT=1
"%CMAKE_EXE%" --build "%BUILD_DIR%" --config %CONFIG% --parallel
if errorlevel 1 goto :error

echo.
echo Build succeeded: %RENDERER% %CONFIG% -- %DATE%  %TIME%

:: --- Reset high scores + recordings (clean release builds only) ---
:: Runs after a successful build, only when BOTH -clean and release were
:: requested (Daniel, 25 Nov 2026): a clean release build ships a fresh
:: start -- no stale high scores, no old recordings. Debug builds and
:: builds without -clean never reset, and neither does the bare "clean"
:: directive above (it only deletes the build trees and exits before any
:: build runs). For "all" each pipeline resets after its own build (the
:: reset is idempotent, so later runs find nothing to do). A failed or
:: missing reset.bat stops the build here: a release must never ship
:: with stale scores.
if /i "%CONFIG%"=="Release" if defined CLEAN_BUILD (
    if "%CPGE_SKIP_RESET%"=="1" (
        echo === RESET SKIPPED ^(CPGE_SKIP_RESET=1^): high scores and recordings are KEPT ===
    ) else if exist "%SCRIPT_DIR%reset.bat" (
        echo === RESET ^(Windows clean release build^): clearing high scores and recording files ^(reset.bat^) ===
        echo     Deletes Assets\highscores.txt and Assets\Playbacks\ *.mp4, *.json, *.cpr, AI history, profiling files, saved games and GameConfig.cfg
        call "%SCRIPT_DIR%reset.bat"
        if errorlevel 1 (
            echo ERROR: reset.bat failed -- the build is stopped so a clean release never ships with stale scores.
            exit /b 1
        )
        echo === RESET complete ===
    ) else (
        echo ERROR: reset.bat missing: "%SCRIPT_DIR%reset.bat"
        echo   It ships in the repo at the project root -- your checkout is incomplete.
        exit /b 1
    )
)

:: --- Run install script on success (skipped when called from 'cmake-build all') ---
if not defined SKIP_INSTALL (
    if /i "%CONFIG%"=="Debug" (
        if exist "%SCRIPT_DIR%install-debug.bat" (
            echo Running install-debug.bat ...
            call "%SCRIPT_DIR%install-debug.bat"
            if errorlevel 1 echo WARNING: install-debug.bat returned an error.
        ) else (
            echo WARNING: install-debug.bat not found -- skipping install.
        )
    )
    if /i "%CONFIG%"=="Release" (
        if exist "%SCRIPT_DIR%install-release.bat" (
            echo Running install-release.bat ...
            call "%SCRIPT_DIR%install-release.bat"
            if errorlevel 1 echo WARNING: install-release.bat returned an error.
        ) else (
            echo WARNING: install-release.bat not found -- skipping install.
        )
    )
)

goto :end

:error
echo.
echo Build FAILED: %RENDERER% %CONFIG% -- %DATE%  %TIME%
exit /b 1

:end
endlocal
exit /b 0

:: -----------------------------------------------------------------------
:: help / -h / --help / /h / /? -- list every directive and exit.
:: -----------------------------------------------------------------------
:help
echo.
echo cmake-build.bat - configure, build and install the engine with CMake
echo.
echo Usage:
echo   cmake-build ^<directive^> [config]
echo.
echo Build directives (one render pipeline):
echo   dx11      DirectX 11 renderer   (Windows only)
echo   dx12      DirectX 12 renderer   (Windows only)
echo   opengl    OpenGL renderer
echo   vulkan    Vulkan renderer
echo.
echo Multi-pipeline directive:
echo   all       Builds dx11, dx12, opengl and vulkan in turn with the given
echo             config (DirectX is skipped on non-Windows hosts), prints a
echo             pass/fail summary, and runs the install script once only if
echo             every pipeline succeeded.
echo.
echo Maintenance directives:
echo   clean     Deletes build\, x64\ and CrossPla.2bd3f178\ plus stray
echo             *.pdb *.ilk *.obj *.pch *.idb files in the project root.
echo   help      Shows this list. Aliases: -h  --help  /h  /?
echo.
echo Config (second argument, used by dx11 / dx12 / opengl / vulkan / all):
echo   debug     Debug build   (default when omitted)
echo   release   Release build
echo.
echo Option (any position, used by dx11 / dx12 / opengl / vulkan / all):
echo   -clean    Deletes the build\^<Renderer^>\^<Config^> tree (precompiled headers,
echo             objects, CMake cache) before building, giving a fresh compile.
echo             Without -clean the existing binaries are reused (incremental).
echo.
echo What a build does:
echo   1. Increments the build number in Version.id / BuildInfo.h
echo      (once per run - "all" only bumps it for the first pipeline).
echo   2. Patches Includes.h so only the chosen renderer #define is active.
echo   3. Configures and builds into build\^<Renderer^>\^<Config^>
echo      (Visual Studio 17 2022, x64).
echo   5. Runs install-debug.bat or install-release.bat on success.
echo   6. On a clean release build only (-clean AND release), resets
echo      the high scores and their recordings for a fresh start
echo      (reset.bat): deletes Assets\highscores.txt and the
echo      recording files in Assets\Playbacks\ (*.mp4, *.json, *.cpr),
echo      AI history, profiling files, saved games ^(chess, System Explorer^)
echo      and GameConfig.cfg ^(recreated with defaults on first start^).
echo      Folders are kept and unrelated files are never touched. A failed reset
echo      stops the build here: a clean release build must never ship
echo      with stale scores. Debug builds and builds without -clean
echo      never reset, and neither does the bare "clean" directive,
echo      which only deletes the build trees.
echo.
echo Examples:
echo   cmake-build dx11 debug
echo   cmake-build vulkan release
echo   cmake-build all debug
echo   cmake-build all release
echo   cmake-build dx11 release -clean   ^<- fresh full compile
echo   cmake-build clean
echo   cmake-build help
echo.
endlocal
exit /b 0

