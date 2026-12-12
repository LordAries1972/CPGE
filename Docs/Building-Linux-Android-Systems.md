# Building Linux and Android Systems

How to compile, package, install and test CPGE on **Linux** and **Android**,
including virtual machines (VMware), Android emulators (NOX and others) and
real phones and tablets.

Related documents: [BuildScripts-Example-Usage.md](BuildScripts-Example-Usage.md),
[Docker-Build.md](Docker-Build.md), [AndroidApp-Example-Usage.md](AndroidApp-Example-Usage.md),
[Android/README.md](../Android/README.md),
[OpenGLRenderer-Example-Usage.md](OpenGLRenderer-Example-Usage.md),
[VulkanRenderer-Example-Usage.md](VulkanRenderer-Example-Usage.md).

---

## Contents

1. [Read this first](#1-read-this-first)
2. [Quick start](#2-quick-start)
3. [Linux](#3-linux)
4. [Android](#4-android)
5. [The APK: contents, signing, versions](#5-the-apk-contents-signing-versions)
6. [Reset of high scores and recordings](#6-reset-of-high-scores-and-recordings)
7. [Installing on a real phone or tablet](#7-installing-on-a-real-phone-or-tablet)
8. [Android emulators (Android Studio, NOX, others)](#8-android-emulators-android-studio-nox-others)
9. [Virtual machines (VMware)](#9-virtual-machines-vmware)
10. [Logs and debugging](#10-logs-and-debugging)
11. [Troubleshooting](#11-troubleshooting)
12. [Verification status](#12-verification-status)

---

## 1. Read this first

| Platform | Renderers | Build script | Result |
| --- | --- | --- | --- |
| Windows | DX11, DX12, OpenGL, Vulkan | `cmake-build.bat` | `.exe` |
| Linux (x86_64 desktop) | OpenGL, Vulkan | `Linux/cmake-build.sh` | `OpenGLCPGE` / `VulkanCPGE` |
| Android 8.0+ (API 26+) | OpenGL ES, Vulkan | `Linux/cmake-build-android.sh` | `Android/cpge-<renderer>-<config>.apk` |

What to expect on Linux and Android today:

- **The vector games are part of the Linux and Android builds.** The Android
  Vulkan release was run on a real phone on 28 November 2026 (Mali-G57, Android
  15, 720x1600): all 40 games measured 58 to 60 frames a second in landscape,
  sampled shortly after each was started. Android OpenGL has not been run, and
  Linux has not been compiled since these changes.
- **Not available on Linux / Android:** the menu's audio level meter stays flat
  (it uses the Windows output meter).
- **Vulkan on Android has no 3D model rendering:** the build has no runtime
  shader compiler for the model shaders. 2D drawing and fades use precompiled
  shaders (`Vulkan2DShaders.h`). The games do not use the model renderer.
- **Android game data.** On first start the app copies the APK's assets to its
  private storage (`Assets/`) and runs from there, so allow about 700 MB of
  extra space and a slow first launch. Later starts copy only new or changed
  files. `Android/package-apk.sh` writes the file list (`cpge_assets.txt`).

### Android touch controls

| Area | Control |
| --- | --- |
| Lower left | Floating movement stick (appears under your thumb) |
| Right | A (fire), B (alternate), X, Y, L1, R1, L2, R2 |
| Top right of the HUD | **MENU** button: opens and closes the drop-down menu (see below) |
| High-score name entry | An on-screen keyboard (DEL deletes, OK confirms) replaces the stick and buttons |
| L1 / R1, L2 / R2 | 3D Chess: board above / below; turn the tower left / right |
| Hold B + drag | 3D Chess: turn and tilt the camera |
| Tap a setting | Racing start window: choose that mode or setting |
| Slide, when pinched in | Chess games: move the view |
| Swipe up / down | 3D Chess, during a game: view the board above / below |
| Swipe left / right | Bestiary: previous / next page; tap its X or outside it to close |
| Anywhere else | Mouse: one finger = left button, second finger = right button |
| Two fingers | Pinch to zoom in Dominion, Street Thug, Soldier On, Chess, 3D Chess and Xiangqi (there a two-finger tap is the right button) |

**The drop-down menu** (`VectorTouchMenu.inl`) is a hinged 3D panel under the
button. Drag to scroll, tap an entry to pick it, tap outside (or the button) to
close. Dimmed entries are not available at the moment. A real game waits while
the menu is showing.

- Arcade Menu, Demo Mode, End Game, Game Options, Help System, Radio, Start
  Game, System Options (not during play).
- The panels available in the current scene, alphabetically: Back, Bestiary,
  Credits, Debug Display, Engine Console, Help Text, Touch Controls (hides or
  shows the stick and game buttons), plus Armory / Battle Map / Inventory
  (Soldier On), City Map / Gun Shop (Street Thug), Galaxy Map / Objectives /
  Sector Map / Ship Computer (System Explorer) and Saved Games (Chess start
  window).
- Quit System.

A game's own panel is opened by sending its keyboard key for one frame
(`g_vmTapKey` in `main.cpp`); to add one, add a line to `VmBuild`.

Controls are defined in `VectorTouch.inl`. Other keyboard-only shortcuts have no
touch equivalent yet. The game buttons give way to Arcade Select, the drop-down
menu and the settings window. Right-aligned HUD text uses `HudRightX`, which
leaves the button's corner free.

### Android screen rotation and Arcade Select

- The app follows the phone's rotation (`screenOrientation="fullUser"`, so the
  system rotation lock is respected). The Vulkan render thread notices the new
  surface size and rebuilds the swap chain between frames.
- Landscape: the game fills the screen. Portrait: the game is drawn as a 4:3
  band below a top margin (its layouts need at least that shape) and the touch
  controls use the space below. Arcade Select takes the whole screen.
- The Vulkan swap chain asks for the identity transform, so Android's compositor
  does the panel rotation.
- Only the Vulkan renderer supports the portrait band.
- Arcade Select shows every game at once: four columns in landscape, two in
  portrait.

On Linux a **SETTINGS** button (top centre) appears while no game is being
played; Alt+O opens the same window at any time. On Android the window can only
be opened while no game is being played.

### Android performance, display and recording

- **Android records nothing** (no video, replay files or manual capture): video
  capture took games below 3 frames a second.
- **Debug display** (top left): frame rate, frame and worst times, game and fill
  milliseconds, polygon, vertex and draw counts, and on Android a build ID row
  (version number plus the date and time `main.cpp` was compiled; local test
  builds keep the same version number). On by default on Android;
  Settings > Game Play > Show Debug Info turns it off.
- **Console gestures:** while the engine console is up, pinch with two fingers
  to enlarge or shrink the log text (1x to 4x, kept until the app closes) and
  drag on the log to scroll it. Neither gesture reaches the game.
- **No frame-rate console warnings:** Android logs neither the frame hitch
  warning nor the `[Perf]` report.
- **Screen modes:** Settings > Video lists the modes the phone reports; the
  refresh rate applies at once.
- The startup video plays letterboxed.
- The manifest marks the app `profileable`, so `simpleperf record --app
  com.ultimanium.cpge` works on the release build.
- Known limit: putting the app in the background closes it.

Linux logs a `[Perf]` line every five seconds (frame rate, overlay and
game-code milliseconds, worst frame).
- **A successful build is not a run test.** See section 12 for what has been
  built; behaviour on real hardware must be tested by you.

**One game at a time.** Only one CPGE game can run on a machine, whichever
renderer it was built with. A second start shows the dialog
**"CPGE Gaming System already Running!"** and exits (Windows message box, X11
window on Linux, Android dialog). The lock is released automatically when the
game ends or crashes; there is no lock file to delete.

All shell scripts must keep **LF line endings** (`.gitattributes` enforces
this). A CRLF script fails with `bad interpreter` or `$'\r': command not found`.

---

## 2. Quick start

Linux (Ubuntu 24.04), from the repository root:

```sh
cd Linux
./cmake-build.sh opengl release        # or: vulkan release, all debug
bash run-game.sh opengl                # downloads anything missing, then starts
```

Android, from the repository root (Linux terminal, or **Git Bash** on Windows):

```sh
bash Linux/cmake-build-android.sh opengl release
# answer "y" at the end to put the APK on your phone / tablet
```

> **Warning:** a package build first deletes your high scores, recordings, AI
> history, profiling files, saved games and `GameConfig.cfg`. See section 6.

---

## 3. Linux

### 3.1 Requirements

- 64-bit x86 Linux. **Ubuntu 24.04** (or a newer Debian-family system) is
  recommended; 22.04 does not package `libshaderc-dev`.
- CMake 3.20 or newer, GCC or Clang with C++17, `make`.
- A desktop session with X11 (Wayland sessions work through XWayland).
- A GPU driver with OpenGL, and for the Vulkan build a Vulkan driver
  (`mesa-vulkan-drivers` or the vendor driver).

### 3.2 Install the dependencies

The build script installs missing packages with `apt` when it can (root or
password-less `sudo`). To install everything by hand:

```sh
sudo apt-get update
sudo apt-get install -y build-essential cmake pkg-config ca-certificates \
    libgl1-mesa-dev libglu1-mesa-dev libglew-dev \
    libx11-dev libxcb1-dev libx11-xcb-dev \
    libvulkan-dev libshaderc-dev glslang-tools mesa-vulkan-drivers \
    libasound2-dev libassimp-dev libssl-dev libcurl4-openssl-dev \
    libogg-dev libvorbis-dev portaudio19-dev \
    libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev \
    libespeak-ng-dev espeak-ng
```

- **GLM is not installed.** It is vendored in `include/glm/`.
- FFmpeg (`libav*`) and eSpeak-ng are optional. Without them movies, screen
  recording and text-to-speech are disabled.

### 3.3 Build script

```
Linux/cmake-build.sh <directive> [config] [-clean] [-warnings]
```

| Argument | Meaning |
| --- | --- |
| `opengl` / `vulkan` | build one renderer |
| `all` | build OpenGL then Vulkan; install only if both pass |
| `debug` (default) / `release` | configuration |
| `-clean` | delete that build tree first (full rebuild) |
| `-warnings` | show compiler warnings (hidden by default) |
| `clean` | delete `Linux/build` |
| `help` | list everything |

Examples:

```sh
./cmake-build.sh opengl
./cmake-build.sh vulkan release
./cmake-build.sh all release -clean
./cmake-build.sh opengl debug -warnings
```

Environment variables: `CMAKE_EXE` (path to cmake), `CPGE_SKIP_RESET=1`
(keep scores for a local test build), `SKIP_VERSION_INCREMENT=1` (do not bump
the build number).

### 3.4 What a build does

1. Checks and installs dependencies.
2. Configures and compiles into `Linux/build/<Renderer>/<Config>`.
3. Runs `Linux/reset.sh` (section 6) and says so.
4. Copies the executable and shaders into the repository root.

### 3.5 Running: use the launcher

```sh
bash Linux/run-game.sh opengl          # or: vulkan
```

Before the game starts, `Linux/run-game.sh`:

1. finds the installed executable in the repository root;
2. lists missing shared libraries (`ldd`) and checks for the Mesa OpenGL
   drivers, a Vulkan driver (Vulkan build) and the eSpeak-ng voice data;
3. downloads and installs whatever is missing with `apt` (as root or through
   `sudo`, which may ask for your password; an internet connection is needed);
4. checks again, and starts the game only when nothing is missing.

| Option | Effect |
| --- | --- |
| `--check-only` | report only; installs and starts nothing; exit code 1 if something is missing |
| `-- <args>` | pass arguments to the game |

On a system without `apt` it lists the missing items and stops. If the game
was built on a newer Linux than the one running it, packages cannot fix that;
the launcher says so and you must build on that machine.

Starting the executable directly (`./OpenGLCPGE` from the root, where
`Assets/` is) skips these checks. `GameConfig.cfg` is read from the same
folder.

To give someone a copy, ship the executable, the `*.glsl` / `*.spv` shader
files and `Assets/` (without `Playbacks/`, `AIHistory/`, `Profiling/`). The
target machine needs the runtime libraries; check with
`ldd ./OpenGLCPGE | grep "not found"`.

### 3.6 Building without the script

```sh
cmake -S Linux -B Linux/build/OpenGL/Release -DRENDERER=OpenGL -DCMAKE_BUILD_TYPE=Release
cmake --build Linux/build/OpenGL/Release -j"$(nproc)"
```

This skips the dependency check, the reset and the install step.

### 3.7 Docker

The root `Dockerfile` builds the Linux version on Ubuntu 24.04:

```sh
docker build -t cpge-opengl .
docker build --build-arg RENDERER=Vulkan -t cpge-vulkan .
docker run --rm -e DISPLAY="$DISPLAY" -v /tmp/.X11-unix:/tmp/.X11-unix cpge-opengl
```

`.dockerignore` leaves out recordings, AI history, profiling data and the
high-score table. See [Docker-Build.md](Docker-Build.md).

### 3.8 Windows Subsystem for Linux (WSL2)

```powershell
wsl --install -d Ubuntu-24.04
```

Inside WSL, copy the repository to the Linux file system (`~/cpge`) before
building; building under `/mnt/c` or `/mnt/f` is much slower. Windows 11 can
show the window through WSLg. Graphics performance is not representative of
real hardware.

---

## 4. Android

### 4.1 Requirements

| Tool | Version | Notes |
| --- | --- | --- |
| Android SDK | build-tools 34.0.0 or newer, a platform `android-34` or newer | newest installed is used as fallback |
| Android NDK | r27c or newer | supplies the compiler, `llvm-strip`, `libc++_shared.so` |
| JDK | 17 or newer | Temurin 17 or Android Studio's bundled JDK |
| CMake | 3.20+ | |
| make | GNU make | Windows: the copy inside the NDK is used |
| curl | any | to download missing parts |
| Archiver | `zip`, `7z`, `7za` or `wzzip` | stages the APK |
| platform-tools (`adb`) | any | only to install on a device |

The script checks all of these and tries to download what is missing. Gradle
is **not** needed: the APK is packaged with `aapt2`.

### 4.2 Environment variables

| Variable | Purpose |
| --- | --- |
| `ANDROID_HOME` (or `ANDROID_SDK_ROOT`) | SDK root |
| `ANDROID_NDK` (or `ANDROID_NDK_HOME`) | NDK root |
| `ANDROID_PLATFORM` | API level, default `android-26` |
| `JAVA_HOME` | preferred JDK (ignored if it is not a complete JDK 17+) |
| `CMAKE_EXE` | cmake to use |
| `CPGE_MAKE` | GNU make to use on Windows |
| `CPGE_7Z` | path to `7z` / `7za` |
| `CPGE_ADB` | path to `adb` (for example an emulator's own copy) |
| `ANDROID_BUILD_TOOLS_VERSION` | preferred build-tools version |
| `CPGE_SKIP_RESET=1` | keep scores and recordings (local test only) |
| `SKIP_VERSION_INCREMENT=1` | do not bump the build number |

Windows (PowerShell, once; then open a new terminal):

```powershell
setx ANDROID_HOME "D:\AndroidSDK"
setx ANDROID_NDK  "D:\android-ndk\android-ndk-r30"
```

Linux (`~/.bashrc`):

```sh
export ANDROID_HOME="$HOME/Android/Sdk"
export ANDROID_NDK="$ANDROID_HOME/ndk/<version>"
export PATH="$ANDROID_HOME/platform-tools:$PATH"
```

### 4.3 Windows setup, step by step

1. Install **Git for Windows** (provides Git Bash).
2. Install **CMake** and add it to `PATH`.
3. Install **Android Studio**, then in *SDK Manager* add *SDK Platform*,
   *SDK Build-Tools*, *SDK Platform-Tools* and *NDK (Side by side)*.
4. Set `ANDROID_HOME` and `ANDROID_NDK`.
5. Install 7-Zip (or any listed archiver).
6. Open **Git Bash** in the repository folder and run the build script.

Use Git Bash. The script is not run by `cmd.exe` or PowerShell directly.

### 4.4 Build script

```
Linux/cmake-build-android.sh <opengl|vulkan> [debug|release] [abi]
        [-clean] [-warnings] [-install] [-no-install]
```

| Argument | Meaning |
| --- | --- |
| `opengl` / `vulkan` | renderer |
| `debug` (default) / `release` | configuration |
| `arm64-v8a` (default) | phones and tablets; **the only ABI packaged into an APK** |
| `x86_64`, `x86`, `armeabi-v7a` | builds `libCPGE.so` only, no APK |
| `-clean` | full rebuild |
| `-warnings` | show warnings |
| `-install` | install on a connected device without asking |
| `-no-install` | never ask, never install |
| `clean` | delete `Linux/build-android` |
| `help` | list everything |

### 4.5 What a build does

1. Dependency check.
2. Compiles into `Linux/build-android/<abi>/<Renderer>/<Config>`.
3. Announces and runs the reset (section 6).
4. Copies `libCPGE.so` to the root and `Android/app/src/main/jniLibs/<abi>/`
   (stripped for release) and syncs the assets.
5. Verifies the NativeActivity entry in `AndroidManifest.xml`, including
   `android:exported="true"` (without it, Android 12 and later reject the install
   with `INSTALL_PARSE_FAILED_MANIFEST_MALFORMED`).
6. Builds `classes.dex` (`Android/build-dex.sh`, the text-to-speech helper).
7. Packages, aligns, signs and verifies the APK (`Android/package-apk.sh`).
8. Asks whether to put the APK on your device (section 7).

To repackage without recompiling:

```sh
bash Android/package-apk.sh opengl release
```

---

## 5. The APK: contents, signing, versions

### 5.1 Contents

| Entry | Why |
| --- | --- |
| `lib/arm64-v8a/libCPGE.so` | the engine |
| `lib/arm64-v8a/libc++_shared.so` | C++ runtime the engine links; without it the app closes at launch |
| `classes.dex` | Java helpers: text-to-speech and the "already running" dialog |
| `assets/` | game data |

Left out of `assets/`: `AIHistory/`, `Playbacks/`, `Profiling/`,
`SystemExplorerSaves/`, `recording*.mp4`.

The APK is large (roughly 385 MB release, 455 MB debug with the current
assets). Allow about 1 GB free on the device.

### 5.2 Debug and release

| | Debug | Release |
| --- | --- | --- |
| Debug symbols | kept | stripped |
| Debuggable | yes | no |
| Signature | debug keystore | your keystore if configured, otherwise debug |

### 5.3 Signing a release for distribution

Create a keystore once and keep it safe; you need the same key for every
future update.

```sh
keytool -genkeypair -v -keystore ~/keys/cpge-release.jks -alias cpge \
        -keyalg RSA -keysize 4096 -validity 10000
```

Then, in the same shell as the build:

```sh
export CPGE_RELEASE_KEYSTORE="$HOME/keys/cpge-release.jks"
export CPGE_RELEASE_KEYSTORE_PASS='...'
export CPGE_RELEASE_KEY_ALIAS='cpge'
export CPGE_RELEASE_KEY_PASS='...'
bash Linux/cmake-build-android.sh vulkan release
```

All four must be set. Never commit the keystore or passwords. A release signed
with the debug key is for testing only, and the script says so.

Check an APK:

```sh
$ANDROID_HOME/build-tools/<ver>/apksigner verify --print-certs Android/cpge-vulkan-release.apk
$ANDROID_HOME/build-tools/<ver>/aapt2 dump badging Android/cpge-vulkan-release.apk
```

Google Play expects an Android App Bundle (`.aab`) and a recent target API;
this pipeline produces an `.apk` for direct installation.

### 5.4 Version numbers

`versionName` and `versionCode` come from `Version.id`
(`v1.0.2491` gives name `1.0.2491`, code `2491`). Android refuses to install a
lower code over a higher one; uninstall first if you need to go back.

---

## 6. Reset of high scores and recordings

The reset is required and intentional: this is a gaming system, so users who
install it must receive it in its default state.

Before a package is produced, the scripts delete from **your working tree**:

- `Assets/highscores.txt`
- `Assets/Playbacks/*.mp4`, `*.json`, `*.cpr`
- `Assets/AIHistory/` (`*.json`, `*.jsonl`, `*.tmp`), including `sessions/` and
  `Strategy/`: AI history and learned strategy
- `Assets/Profiling/*.csv`: profiling captures
- `Assets/SystemExplorerSaves/` (`*.sxs`, `*.tmp`): saved games

- `Assets/Chess/*.chs`: saved chess games
- `Assets/racing_unlocks.txt`: unlocked Racing cars
- `Assets/highscores.before-*.txt`: score backup copies
- `GamingAI_Model.dat` in the project root: the learned AI model
- `Assets/recording_*.mp4`: screen captures
- `GameConfig.cfg` in the project root: settings

Folders are kept.

**First start.** Packages ship without `GameConfig.cfg`, because the user's
system is unknown. The engine creates it on first start with safe defaults:
800x600 window, vector quality Auto, and a renderer that matches the build.
Players change these in the settings window.

| Build | When it resets |
| --- | --- |
| Android | every APK package, debug and release |
| Linux | every successful build, before the install step |
| Windows | clean release only (`-clean` and `release`) |

The log shows `=== RESET ... ===` and `=== RESET complete ===`. If the reset
fails, the build stops and nothing is packaged.

To keep your data, back it up first, or for a local test only:

```sh
CPGE_SKIP_RESET=1 bash Linux/cmake-build-android.sh opengl debug
```

The log then shows `RESET SKIPPED`. Do not distribute such a build.

Manual screen captures (`Assets/recording_*.mp4`) are deleted by the reset, so
move any you want to keep out of `Assets` first. On a
clean release Android build, the same data on a connected device is also
cleared where Android allows it (debuggable apps only).

---

## 7. Installing on a real phone or tablet

### 7.1 Prepare the device (once)

1. *Settings > About phone*: tap **Build number** seven times.
2. *Settings > System > Developer options*: turn on **USB debugging**.
   (Menu names differ between makers.)
3. Connect with a **data** USB cable and unlock the device.
4. Accept **Allow USB debugging?** and tick *Always allow from this computer*.
5. Check: `adb devices -l` must show the device as `device`.

Windows may need the maker's USB driver (or the *Google USB Driver* from the
SDK Manager). Linux may need:

```sh
sudo apt-get install -y android-sdk-platform-tools-common   # udev rules
sudo usermod -aG plugdev "$USER"                            # then log in again
```

The device must run Android 8.0 or newer on a 64-bit ARM processor:

```sh
adb shell getprop ro.build.version.sdk      # 26 or higher
adb shell getprop ro.product.cpu.abilist    # must include arm64-v8a
```

### 7.2 The build script's question

```
Do you want to put this APK on your Android phone / tablet? [y/N]
```

- **No** (or Enter): nothing is installed; the manual command is shown.
- **Yes**: the preparation steps are listed. Get the device ready and press
  Enter. The script looks for it; if it is not ready yet it shows what `adb`
  sees and asks again. Type `n` to cancel. With several devices it asks which.
  The APK is then transferred and installed (`adb install -r`).

The question appears only in an interactive terminal. A failed install never
fails the build.

### 7.3 By hand

```sh
adb install -r Android/cpge-opengl-release.apk
adb -s <serial> install -r Android/cpge-opengl-release.apk   # several devices
adb shell am start -n com.ultimanium.cpge/android.app.NativeActivity
adb uninstall com.ultimanium.cpge                             # deletes app data
```

Without a cable or `adb`: copy the `.apk` to the device, open it, and allow
*Install unknown apps* for the file manager.

### 7.4 Wireless debugging

Android 11 and newer: *Developer options > Wireless debugging > Pair device
with pairing code*. Computer and device must share a network.

```sh
adb pair <ip>:<pairing-port>        # type the code
adb connect <ip>:<debug-port>       # port shown on the main screen
adb devices
```

Older versions (start with USB connected):

```sh
adb tcpip 5555
adb connect <device-ip>:5555
# afterwards: adb usb
```

Once connected, the build script's install step finds the device normally.
Turn wireless debugging off when finished.

---

## 8. Android emulators (Android Studio, NOX, others)

The packaged APK contains **arm64-v8a** code only and needs **API 26+**. Most
desktop emulators are x86 machines and run it only if they translate ARM64.
Always check first:

```sh
adb shell getprop ro.build.version.sdk
adb shell getprop ro.product.cpu.abilist
```

If `arm64-v8a` is missing, installation fails with
`INSTALL_FAILED_NO_MATCHING_ABIS`. Building the `x86_64` ABI produces a
library only; APK packaging for x86 is not implemented.

Prefer the **OpenGL** build on emulators; Vulkan support varies. Emulator speed
and graphics behaviour do not predict real devices.

### 8.1 Android Studio emulator (AVD)

1. *Device Manager > Create device*.
2. Choose a system image with API 30 or newer (Google APIs). Many x86_64
   images of that age translate ARM apps; confirm with the command above. On
   an ARM computer use an `arm64-v8a` image.
3. Give it at least 4 GB of storage and hardware graphics.
4. Start it. It appears in `adb devices` as `emulator-5554`, and the build
   script can install to it.

### 8.2 NOX (NoxPlayer)

1. Create an instance in *Multi-Instance Manager* with **Android 9 or newer**
   (Android 7 instances are below the minimum).
2. In the instance enable root only if you need it, and turn on *USB
   debugging* in Developer options.
3. Connect. The first instance usually listens on port 62001, later ones on
   62025, 62026 and so on:

   ```sh
   adb connect 127.0.0.1:62001
   adb devices
   ```

4. NOX ships its own `adb` (`nox_adb.exe` in the Nox `bin` folder). Two
   different `adb` versions keep restarting each other's server. Either use
   NOX's copy for everything:

   ```sh
   export CPGE_ADB="/c/Program Files/Nox/bin/nox_adb.exe"
   ```

   or replace nothing and run `adb kill-server` before switching.
5. Check the ABI list. If NOX does not offer `arm64-v8a`, this APK will not
   install there.
6. You can also drag the `.apk` onto the NOX window.

### 8.3 Other emulators

| Emulator | How to connect | Note |
| --- | --- | --- |
| BlueStacks | enable *Android Debug Bridge* in settings, then `adb connect 127.0.0.1:5555` | use a 64-bit, Android 9+ instance |
| LDPlayer | enable ADB debugging, `adb connect 127.0.0.1:5555` | check ABI list |
| Genymotion | appears in `adb devices` | needs ARM translation |

Port numbers can change between versions; the emulator's settings show them.

---

## 9. Virtual machines (VMware)

### 9.1 Linux build inside VMware Workstation / Player / Fusion

1. Create an **Ubuntu 24.04 64-bit** VM: at least 4 CPU cores, 8 GB RAM,
   60 GB disk.
2. *Settings > Display*: enable **Accelerate 3D graphics**.
3. Install guest tools:
   `sudo apt-get install -y open-vm-tools open-vm-tools-desktop`.
4. Copy or clone the project to the guest's **own disk**. Building on a shared
   folder (`/mnt/hgfs`) is slow and can lose permissions and symlinks.
5. Install the dependencies (section 3.2) and build.
6. Graphics:
   - OpenGL uses VMware's virtual GPU; check with `glxinfo -B`
     (package `mesa-utils`).
   - Vulkan usually falls back to a software driver (`mesa-vulkan-drivers`);
     expect low frame rates. Check with `vulkaninfo --summary`
     (package `vulkan-tools`).
7. If a window does not appear, log into an *Ubuntu on Xorg* session.

Performance measured in a VM is not meaningful.

### 9.2 Android builds inside a Linux VM

Follow section 4 in the guest. To install on a real phone, pass the phone
through: connect it by USB, then *VM > Removable Devices > (your phone) >
Connect*. A phone can reconnect under a new USB identity when debugging is
enabled, so select it again if it disappears. Add a USB 3.1 controller in the
VM settings if it is not offered. Wireless debugging (section 7.4) also works
when the VM uses **bridged** networking.

### 9.3 Android running inside VMware (Android-x86 and similar)

You can run an Android-x86 ISO in VMware, enable USB debugging, find its
address (*Settings > About*), use bridged networking and run
`adb connect <vm-ip>:5555`. These systems are x86 machines: unless the image
translates **arm64-v8a**, this APK will not install, and many images translate
32-bit ARM only. The version must also be Android 8.0 or newer. Use a real
device or an ARM64-capable emulator for dependable testing.

---

## 10. Logs and debugging

Android:

```sh
adb logcat -c
adb shell am start -n com.ultimanium.cpge/android.app.NativeActivity
adb logcat -v time | grep -i -E "cpge|AndroidRuntime|DEBUG|libc"
adb shell run-as com.ultimanium.cpge ls files        # debug builds only
adb shell run-as com.ultimanium.cpge cat files/DebugLog.txt
```

Native crash addresses can be resolved against the unstripped library in the
build tree:

```sh
adb logcat -d | $ANDROID_NDK/ndk-stack -sym Linux/build-android/arm64-v8a/OpenGL/Release
```

Linux:

```sh
cat DebugLog.txt
gdb --args ./OpenGLCPGE
```

---

## 11. Troubleshooting

| Message or symptom | Cause and fix |
| --- | --- |
| `CPGE Gaming System already Running!` | close the running game (Linux: `pkill CPGE`; Android: close the app) |
| `bad interpreter`, `$'\r': command not found` | CRLF script; convert to LF (`sed -i 's/\r$//' file.sh`) |
| `cmake not found` | install CMake or set `CMAKE_EXE` |
| CMake cache / generator mismatch | build with `-clean` |
| `GLM ... not found` | `include/glm/` is missing from the checkout |
| Missing header on Linux | install the package in section 3.2 |
| `Android NDK not found` | set `ANDROID_NDK` |
| `JAVA_HOME is set to an invalid directory` / no JDK | set `JAVA_HOME` to a real JDK 17+; PATH shim folders are not JDKs |
| `GNU make not found` | reinstall the NDK or set `CPGE_MAKE` |
| `no archiver found` | install 7-Zip or `zip`, or set `CPGE_7Z`; open a new terminal |
| `reset failed` | close programs using `Assets/highscores.txt` or `Playbacks/` |
| APK packaging fails on staging folder | do not run two package builds of the same configuration at once; delete `Android/stage-*` |
| `adb devices` shows `unauthorized` | unlock the device and accept the prompt; or *Revoke USB debugging authorisations* and reconnect |
| `adb devices` shows nothing | data cable, USB mode, driver or udev rules |
| `INSTALL_FAILED_NO_MATCHING_ABIS` | device or emulator is not arm64-v8a |
| `INSTALL_FAILED_OLDER_SDK` | Android below 8.0 |
| `INSTALL_FAILED_UPDATE_INCOMPATIBLE` | signed with a different key; uninstall first (deletes data) |
| `INSTALL_FAILED_VERSION_DOWNGRADE` | uninstall first, or raise `Version.id` |
| `INSTALL_FAILED_INSUFFICIENT_STORAGE` | free about 1 GB |
| App closes at once, `UnsatisfiedLinkError` | check the APK contains both `.so` files: `unzip -l app.apk \| grep lib/` |
| Vulkan start fails | no Vulkan driver; use the OpenGL build |

---

## 12. Verification status

### 28 November 2026 (vector games added to Linux and Android)

| Target | Result |
| --- | --- |
| Android arm64 OpenGL and Vulkan, debug library (NDK r30, CMake + Ninja on Windows) | compiled and linked |
| Android release, APK packaging with the asset list | not done |
| Linux OpenGL and Vulkan | not compiled (Docker unavailable) |
| Windows | not rebuilt |
| Running the games on any Linux or Android system | not tested |

### 26 November 2026 (before the games were added)

| Target | Host | Result |
| --- | --- | --- |
| Linux OpenGL, debug and release | Ubuntu 24.04 container | compiled and linked |
| Linux Vulkan, debug and release | Ubuntu 24.04 container | compiled and linked |
| Android OpenGL, debug and release APK | Windows, Git Bash, NDK r30, build-tools 36 | built |
| Android Vulkan, debug and release APK | same | built |
| Release APK contents, alignment and signature | same | checked |
| Windows DX11, DX12, OpenGL, Vulkan, debug and release | Visual Studio 2022 | built |
| Device install question | stand-in `adb` | No, Yes, cancel and no-device paths behaved as described |
| `run-game.sh` dependency check | containers | reported missing libraries and drivers |
| Single-instance lock | Linux test program | second start refused; released after exit and after a forced kill |

**Not tested:** running the game on a Linux desktop, in VMware, on any Android
emulator (NOX, Android Studio and others) or on a real phone or tablet; the
Windows, Linux X11 and Android "already running" dialogs on screen; a full
`docker build` of the final image. The emulator and virtual machine notes in
sections 8 and 9 are guidance that has not been tried with this project.
