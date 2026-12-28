# Cross Platform Gaming Engine (CPGE)

Welcome to the Cross Platform Gaming Engine (CPGE) repository which was originally co-founded & designed by Daniel J. Hobson of Melbourne, Australia 2023-2027!

## Introduction

CPGE is a powerful and flexible gaming engine designed to work across multiple platforms. It aims to provide an easy-to-use C++ Class Modules interface for game developers while maintaining high performance and scalability. You can now also use CPGE as an AI/SI framework to build your own game.

The idea of this is to give the developer a great starting frame-work to use with a game or system that they want to develop and the objective of this is to make it work across all platforms (Yes a big project!).  To use this successfully, you will need a very good understanding on C/C++ & low level programming, especially on the targeted O/S you want to develop it for as some things can vary from each OS and Renderer Platform and AI Prompting for those who want to vibe code.

## Phase 3 as of 28th Dec, 2026

Phase 3 is now the current working branch for this system, so anybody who is contributing, your commits need to go here.  The aim of this development Branch is more now focused on developing the remaining 3D system elements and anything that did not make it into the Phase 2 Development branch.  More will be updated here as the new changes or updates get here.

## Phase 2 Vector Gaming Release (Closed)

The upcoming CPGE Phase 2 release brings the new vector gaming system to life with now **60+ playable game demonstrations ** into Windows, Linux, Apple (MacOS) and both platform mobile devices. 

The games demonstrate the engine in action through playable examples and is strictly only a show-case example set; the games that are used within the system are either based off my original
ideas or from other existing games with their own delicate twists added to them.  This demonstration must adhere to the fact that these games (demo system) can never be sold and is strictly only for
educational use only.

| Platform | Vector release status | Rendering backends |
| --- | --- | --- |
| Windows 10 and 11 (64-bit) | Supported release platform | DirectX 11, DirectX 12, OpenGL and Vulkan |
| Linux | Now Working | Confirmed Working! |
| Android | Now Working | Confirmed Working |
| macOS | Implemented | Sorry, this needs verifying, plus I need hardware for this; plus your support for donations to get this would be very helpful - Thank you! |

### Vector system and game catalogue

The vector gaming system is designed to work across CPGE’s supported multi-backend rendering systems and currently, has 60+ different playable games which all showcase 
how the vector system can be used in a working game engine environment.

The detailed vector module and API inventory, the 48 game titles, and game-specific credits have been added to the given contributors (sadly to say, not enough as of yet!
Show some appreciation, give ya thanks and contribute to the project as its a free endeavor; but never be scared to have your pitch my friends! It is a mutual fact!
It is not a hard ask for a free hard worked engine for now almost over 4 years of daily hard work that has gone into this project, so I can bring it to life for you so please,
do not be slack and give the respect to the contributor(s) of CPGE gaming engine where it belongs and help us make it grow; thank you everyone for the respect and appreciation!


### Demo use and credits

**The current 60+ games are strictly non-commercial demonstrations only. Do not sell them, list them for sale, or include them in a paid product, marketplace listing, or bundles.**

Some demonstrations are inspired by existing games. Credit belongs to the original creators, developers, publishers, and other applicable rights holders. Third-party game names, artwork, audio, trademarks, and other materials remain the property of their respective owners. Attribution does not grant permission to use or redistribute third-party material.

> I built these demos to show CPGE's vector system running in playable game scenarios. Any third-party material is included solely for these demonstrations. I respect the original creators' ownership, and any future use would require separate permission from the relevant rights holders.
>
> Judge the demos by what they show about the engine in play. Rendering benchmarks and comparisons are outside their scope. Graphics modellers and game teams are responsible for creating their assets, shaping the visual style, and polishing the final presentation for their own projects.  Please understand, that even knowing that some games could be further corrected, its enough thou to show case
> what the Vector system can achieve and that is the main point of this exercise and even in some cases, its deliberate because they are based off some-ones original idea and intentionally to not
> violate their copyrights.

CPGE was originally co-founded and base systems from ground up were designed by Daniel J. Hobson of Ultimanium Designs. Thanks to the contributors, testers, and players who help develop and test the engine.

## Important Links

👉 Read the original full author bio here → [docs/ABOUT.md](Docs/ABOUT.md)

👉 Read the full document about CPGE → [docs/About-CPGE.md](Docs/About-CPGE.md)

👉 [Blender Modelling System v4.3 - v5.2](https://www.blender.org/download/)

> **Website status:** The Ultimanium Designs website (`ultimanium.com`) is temporarily offline while we look for a new hosting provider. Links to the site, including the recorded demos and donations page, are currently unavailable. For CPGE source and contributions, use [CPGE Phase 2 on GitHub](https://github.com/LordAries1972/CPGE/tree/Phase2).

The vector demo system v1.0.3052 was released this Christmas of 2026, and merged which then supports full 60 fps vectoring systems within the CPGE Project System under any platform!
All I can say, have fun playing them and a Merry Christmas to you, your loved ones and family; God bless everyone and may 2027 be as hopeful as it can be!

## History Related Links

We keep approximately about one months of code changes in the 'History' folder so users can see exactly what code changes have been made directly, but we 
record a build history file as well and can be found here below:-

👉 [Release History](ReleaseInfo.md)

## Features

- Windows rendering through DirectX 11, DirectX 12, OpenGL and Vulkan
- Linux and macOS ports implemented, with Android and iOS as well - Please note: iOS system is in, but needs verifying as working!
- High-performance rendering
- Flexible and modular architecture
- Extensive documentation and tutorials

## What you could achieve with CPGE so far!

The full vector gaming system is now working on Windows across all four supported rendering back-ends (DirectX 11, DirectX 12, OpenGL and Vulkan). You can use it to build your own vector-based games. The upcoming Phase 2 release showcases the system with 60+ playable demonstrations.

With our First Release, you can now create a full working 2D/3D game using the 2D / 3D Rendering system via DirectX 11, DirectX 12, OpenGL & Vulkan under the Windows Platform.  

- CMAKE & VS2022 compiling are currently supported, other compiler support will soon come (GCC for one!).
- Game Configuration Management, 
- Multiple Render Support Pipelines (DirectX11, DirectX12, OpenGL, Vulkan & Metal (DirectX11, DirectX12, Vulkan & OpenGL confirmed working)),
- Working on all majority of said platforms; MacOS / Apple system is in using the Metal or OpenGL Renderers, but is not verified as working! Can someone please test this for me?
- Various Debug and Console options (F8 Key) / debug.h - help command available now in debug builds on the console.
- In System Configuration Window (Allows you to modify startup/runtime options),
- Music & Sounds Management System, 
- Faders, 2D Particle Explosion, 3D Star-field, 3D Warp Tunnel, Various Text Scrollers, Parallax Scroller, Fireworks, fade phaser effects, along with other great effects and ever growing!
- Threaded File Loader System & outside File IO Management system - optional choice on how you want to stage your SCENE transitions or even on the run FILE/IO management, 
- Threading and Thread Safety Management, 
- Mouse input, Joystick/Game-pad & Keyboard input monitoring, 
- Player Management and profiling, 
- Pack/Unpacking routines (Will add more various encryption systems when I come too this (Expected on Phase 3-4 of development), 
- Math Pr-calculation and Physics system,
- Networking, 
- Game AI (Proven with Major updates to the Vector system and is working like an AI system),
- Model / Vector Lighting and Emissions are fully working, including shadowing!
- Script Manager allow users to program the system via scripting (partially working at this point - much more needs to be done here!),
- Screen and Audio Recording (dumps to recording.mp4) (Currently not available on Android - Seems to be really slowing performance down; like hmmm!)
- Scene Management & caching,
- Full Working Vectoring system and supports 3D as well as 2D,
- Randomize (RNG System) & 
- Custom Windows and Controls with support of vector panels, windows and controls. 

- Android Phone/Tablet system can now be made to these respective devices!  Minimum API is SDK 34! (Will write soon a requisite page just for this; build
scripts and installer is available on windows platform using the Android Studio system).  Read more and I will link the page as soon as I humanly
can for this.  Yes, the build scripts also work on Linux platform, but make sure you have all the requisites right before packaging to an APK as
building an APK is a time consuming process like 10-15 mins on average (That is on windows 11, but yeah my system is sh!t).

- Linux Platform is also now working with the same as above, tested on Ubuntu 26 only for now!
Basically everything you need to create a standard 2D & 3D Based Looking Gaming system on the Linux Platform; as explained above with the android, a single
documentation will come very soon explaining all the details on how to get this working on a Linux Platform.

- We are now using scenes which consist of all models (including textures, bumps etc), Camera and lighting within a 3D Project.  For you to use this successfully, consider using a 3D Modeller package that can export GLTF 2.0 or FBX 7+ formats (Legacy Direct.x exports/importing will too come regardless of redundancy, but primarily for DX11 users).  

I, myself, uses Blender v5.2 and above which is also free to use.  You can find it under the 'Important Links' section above.  I will add other supportive formats later when the overall system is functioning as it should.

## Documentation
- Documents and example usages to this project can be found within the Docs folder (constantly been updated).

## Demos
Recorded demos will be available again once the website returns.

## Known Issues 2nd December, 2026:
These are the following known issues and will be resolved as humanly possible.

1) OpenGL system is probably at the moment the least optimized for all platforms; not knowing, but OpenGL for Phones/Tablets/ for both Android and iPhones
seems to be redundant now.  iPhones and all iOS type platforms will support the METAL render which is now implemented, but currently, not verified as working.
So if using Windows system, please use either DX11, DX12 or Vulkan as OpenGL will be worked on, but the least supported platform (meaning, we will optimize it as much
as we can; but after that, it will be there for you if you need it; a contributor should be here who wants to manage this personally themselves
and to support the older systems.

3) Metal Platform for the latest MacOS systems will be developed in 2027 and ensuring also the system can work on iPhone, iOS or TABLETS :)

4) Depending on your system and how old it maybe, select in the system options on Video and drop your FOV - For some games, it does
   depend on the 60 degree angle, but used wisely, and depending game, it can help optimization and there are AUTO settings, so give
   them a try for better performance gaming as well as dropping quality levels down and using smaller resolutions.

## Getting Started

To get started with CPGE, follow these steps:

1. **Clone the repository:**
   ```sh
   git clone --branch Phase2 https://github.com/LordAries1972/CPGE.git
   cd CPGE
   ```
2. **Contribution to repository:**
   ```sh
   Only work on files that relate to the CPGE project itself, do NOT start your own game or system
   within the base CPGE folder.  If you would like to contribute to the project, then please submit a pull request on GitHub.

   If you are wanting to just start a project of your own, please copy the CPGE folder to a new location
   on your drive and use that instead with your chosen IDE / Compiling system.  If you are NOT using
   Visual Studio 2019/2022 then you may need to setup the project in your chosen IDE (CMAKE building now available).
   ```
---

## Who I am Looking for as Contributors

This project's future depends heavily on passionate, skilled developers who want to make a real difference in the open-source game engine space. CPGE is an ambitious, cross-platform C++ game engine targeting Windows, Linux, Android, macOS, and iOS — and to truly deliver on that promise, we need talented contributors across several key areas. If you see yourself in any of the profiles below, **we want to hear from you.**

> To get involved, visit the [CPGE repository on GitHub](https://github.com/LordAries1972/CPGE).

---

### 1. Game Developers — General & Those Eager to Learn

**Who this is for:**
Whether you are a seasoned game developer or someone who is just beginning to take their C++ and game development skills seriously, CPGE is an ideal place to contribute and grow. We welcome developers at varying experience levels provided you have a genuine passion for game systems and a willingness to work with low-level C++ code.

**What you will be working on:**

- Gameplay systems: player management, AI, scene transitions, scripting hooks
- Game logic frameworks: state machines, event systems, entity management
- 2D and 3D rendering features: particle systems, scrollers, UI controls, HUD elements
- Audio/music integration, input handling (keyboard, mouse, game-pad/joystick)
- Tools: configuration windows, in-game consoles, debug overlays
- Testing and bug fixing across the existing feature set

**What we expect from you:**

- A solid understanding of C/C++ (at least intermediate level — the codebase is largely low-level)
- Willingness to read and understand existing systems before modifying them
- Respect for the modular architecture and coding standards used throughout the project
- Patience — cross-platform development requires careful, considered changes
- Communication via GitHub before making major changes

**What you will gain:**

- Real-world experience with a production-scale C++ game engine
- Exposure to multiple rendering APIs (DX11, DX12, Vulkan, OpenGL, Metal)
- A visible, credited role in a growing open-source project
- A portfolio piece that demonstrates serious low-level game development skills

---

### 2. Serious macOS / iPhone / iPadOS (Metal Framework) Developers

**Who this is for:**
Apple platform development is one of the most technically demanding areas of this project. We are specifically looking for developers who have hands-on experience with Apple's **Metal graphics framework** and who understand the unique constraints of developing for macOS, iPhone, and iPadOS (formerly iTabOS). The Metal renderer skeleton is already in the source — what we need now are developers who can bring it to life.

**What you will be working on:**

- Completing and stabilising the **Metal renderer** (`Metal/` directory already present in the codebase)
- Ensuring render parity with the DX11/Vulkan/OpenGL pipelines for model rendering, lighting, and scene management
- Adapting the engine's threading and memory model to Apple's GCD (Grand Central Dispatch) conventions
- Input handling differences between macOS, iOS, and iPadOS (touch vs. mouse/keyboard)
- Build system integration: CMake support for Xcode-based builds and Apple toolchains
- Testing on physical Apple hardware — simulators are not sufficient for Metal validation
- Shader porting: translating HLSL/GLSL shaders to Metal Shading Language (MSL)

**What we need from you:**

- Active Mac developer with access to macOS hardware (Intel or Apple Silicon — both are important)
- Experience with Xcode, the Metal API, and Apple's performance tools (Instruments, GPU Frame Capture)
- Understanding of Apple's memory management model (ARC) alongside manual C++ memory management
- Ideally, experience shipping or testing on iPhone and/or iPad physical devices
- Familiarity with the differences in filesystem, rendering pipelines, and sandboxing on iOS/iPadOS vs. macOS
- Knowledge of Apple's App Store submission requirements is a plus (for any future distribution pathway)

**Why this matters:**
Apple hardware is increasingly dominant in the creative and gaming space, especially with the Apple Silicon transition dramatically improving GPU performance. Without a functional Metal renderer, CPGE cannot reach the enormous macOS and iOS user base. This contributor role is **critical** to the project's cross-platform ambitions.

---

### 3. DirectX 12 Developers with Capable Hardware

**Who this is for:**
DirectX 12 is one of the most powerful — and most complex — graphics APIs available on Windows. We are looking for developers who not only understand DX12 at a deep level but who also have access to a **modern DX12-capable GPU** (NVIDIA RTX series, AMD RDNA2/3, or equivalent) to properly develop, test, and profile DX12 rendering features. We are looking for developers to improve the DX12 renderer and validate its behaviour across hardware.

**What you will be working on:**

- Completing the **DX12 render pipeline** — resource management, descriptor heaps, command lists and queues
- Fixing the known **DX12 window resizing crash** (currently listed as a known issue)
- Implementing and validating **root signatures and PSO (Pipeline State Object)** management
- GPU memory management: upload heaps, default heaps, and resource barriers
- Multi-threaded command list recording to take full advantage of DX12's parallelism
- Synchronization primitives: fences, GPU/CPU synchronization patterns
- Shader compilation pipeline: DXIL, shader reflection, and runtime shader permutations
- Eventually: DXR (DirectX Raytracing) integration for advanced lighting/reflection systems
- Profiling and performance optimization using tools such as PIX, RenderDoc, and NVIDIA Nsight

**What we need from you:**

- A modern DX12-capable GPU — not optional. DX12 advanced features cannot be meaningfully tested without real hardware
- Solid understanding of the DX12 programming model (command queues, fences, descriptor heaps, resource states)
- Experience with render graph or frame graph concepts is highly desirable
- Familiarity with HLSL shader development and the DXC shader compiler
- Understanding of GPU memory bandwidth, cache coherency, and GPU profiling
- Previous experience with DX11 is helpful for comparing against the existing working DX11 renderer

**Why this matters:**
DirectX 12 is the primary high-performance rendering target on Windows 10/11 and is required for next-generation visual features. The DX12 renderer also forms the foundation for potential Xbox platform support in the future. This is one of the highest-priority contributor roles for Windows-platform quality.

---

### 4. Linux and Android Programmers

**Who this is for:**
Linux and Android represent a massive and growing gaming audience. We need developers who are fluent in Linux system programming, the Android NDK, and who understand the rendering and build system differences that come with targeting these platforms. Contributors will work on Vulkan and OpenGL support for these target platforms.

**What you will be working on:**

**Linux:**

- Maintaining and extending the Linux CMake build (`Linux/CMakeLists.txt` already present)
- Ensuring Vulkan and OpenGL renderer compatibility on major Linux distributions (Ubuntu, Fedora, Arch, Debian)
- Window management via Wayland and/or X11 (handling both display servers is important)
- Input handling differences: evdev, libinput, XInput2
- Audio backend integration: PulseAudio, PipeWire, ALSA
- Linux-specific filesystem conventions, shared library (.so) management, and packaging
- Radeon (ROCm/AMDVLK) renderer support on Linux is already on the feature list — contributors with AMD hardware are especially valuable here
- Multi-distribution testing and CI/CD pipeline contributions

**Android:**

- Android NDK integration: adapting the C++ engine core for the Android build system
- Vulkan on Android: VkSurface via ANativeWindow, swapchain management, touch-to-Vulkan input pipeline
- OpenGL ES renderer adaptation for Android's GLES3+ environment
- Android-specific input: touch events, accelerometer, soft keyboard, gamepad (via Android Input API)
- JNI bridging: connecting the C++ engine core to Android Java/Kotlin activity lifecycle
- APK packaging, permissions model, and integration with Android Studio or Gradle-based builds
- Testing across a range of Android API levels (API 28 minimum recommended)

**What we need from you:**

- Strong command-line Linux skills and comfort working outside of GUI IDEs
- Experience with the Vulkan API (the primary renderer on both Linux and Android)
- For Android: familiarity with the NDK, CMake for Android, and the Android activity lifecycle
- Physical Android device access for testing (emulators are insufficient for Vulkan validation)
- Bonus: experience with Linux game distribution platforms (Steam for Linux, itch.io) or Android Play Store submission

**Why this matters:**
Linux gaming has seen explosive growth with Steam Deck and Proton, and Android represents the single largest mobile gaming platform on the planet. Without solid Linux and Android support, CPGE cannot fulfil its core cross-platform mission. These contributors directly expand the engine's potential audience by hundreds of millions of users.

---

### How to Contribute

1. Visit the [CPGE Phase 3 branch on GitHub](https://github.com/LordAries1972/CPGE/tree/Phase3)
2. Review the existing codebase and identify an area that aligns with your expertise
3. Coordinate significant work with the project maintainers on GitHub before you begin
4. Submit pull requests against the Phase3 repository at: [github.com/LordAries1972/CPGE](https://github.com/LordAries1972/CPGE)
5. Clearly describe what you changed, why, and which platform(s) you tested on

All contributors will be credited in the project. Serious, sustained contributors may be invited into a core team role.

---
