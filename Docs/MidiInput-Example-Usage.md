# MidiInput - real-time MIDI input (MidiInput.h / MidiInput.cpp)

`MidiInput` opens the MIDI input ports of the machine - USB MIDI keyboards and digital pianos, electronic drum kits, MIDI
guitars and basses, keytars, rhythm-game controllers on a MIDI adapter, USB-MIDI cables - and delivers decoded,
time-stamped events to the game thread.

It is **independent**: it needs nothing from the engine except `Platform.h` (for the `PLATFORM_*` macros), so the two files
can be copied into any CPGE project. It never allocates after it opens its ports, and its game-facing calls never block.

- [Platforms](#platforms)
- [Building on each platform](#building-on-each-platform)
- [API reference](#api-reference)
- [The MidiEvent](#the-midievent)
- [Threading, timing and performance](#threading-timing-and-performance)
- [Examples](#examples)
- [Troubleshooting by platform](#troubleshooting-by-platform)
- [Limits](#limits)

---

## Platforms

| Platform | Back end | Hot-plug | Notes |
| --- | --- | --- | --- |
| **Windows** 10 / 11 | winmm: `midiInOpen` with `CALLBACK_FUNCTION`, one handle per port | `Refresh()` | `winmm.lib` is linked by a `#pragma` in MidiInput.cpp: nothing to add to the project |
| **macOS** 11+ | CoreMIDI: one client, one input port, every source connected to it | `Refresh()` | link `-framework CoreMIDI -framework CoreFoundation` (Metal/CMakeLists.txt does) |
| **Linux** desktops (X11 or Wayland: GNOME, KDE Plasma, Xfce, ...) | the ALSA sequencer (`snd_seq`): one input port subscribed to every readable MIDI port, read on a `poll()` thread | `Refresh()` | no ALSA package at build time: `include/AlsaSeqLite.h` loads `libasound.so.2` at run time with `dlopen` (link only `-ldl -pthread`); PipeWire, PulseAudio and JACK systems all expose USB MIDI through the sequencer |
| Android, iPhone, iPad | **not supported** | - | the files compile to a stub: `Supported()` is `false`, no devices are ever reported |

On every platform the class has the **same API**, so game code needs no `#if`: on a platform without MIDI it simply
reports no devices. Check `Supported()` when you want to tell the player why.

---

## Building on each platform

Add `MidiInput.cpp` to the build (the engine's three build files already list it) and include `MidiInput.h` where it is used.

### Windows (Visual Studio / CMake)

Nothing extra: `MidiInput.cpp` contains `#pragma comment(lib, "winmm.lib")`. The project's root `CMakeLists.txt` and
`CrossPlatformGameEngine.vcxproj` already compile it.

### macOS (Metal build, CMake + Xcode)

`Metal/CMakeLists.txt` compiles `MidiInput.cpp` and links the frameworks for the macOS target:

```cmake
target_link_libraries(CrossPlatformGameEngine PRIVATE
    "-framework AppKit"
    "-framework CoreMIDI"          # MidiInput
    "-framework CoreFoundation"
)
```

No entitlement or Info.plist key is needed to read MIDI on macOS.

### Linux (CMake)

Nothing has to be installed to BUILD. `include/AlsaSeqLite.h` (shipped in the engine's `./include` folder) declares the
small part of the ALSA sequencer API that `MidiInput` uses and loads `libasound.so.2` at RUN time with `dlopen`, so the
ALSA development package (`libasound2-dev`, `alsa-lib-devel`, ...) is not needed. `libasound.so.2` itself is installed on
every Linux desktop (PulseAudio, PipeWire and JACK all depend on it); on a machine without it `Supported()` is `false`
and the game simply shows "MIDI NOT FOUND".

`Linux/CMakeLists.txt` needs no MIDI settings: `${SRC_DIR}/include` is already on the include path and `dl` is already
linked. To build the files by hand in another project:

```sh
g++ -std=c++17 -Iinclude -c MidiInput.cpp
g++ ... MidiInput.o -ldl -pthread          # -ldl only matters on glibc older than 2.34
```

At run time the kernel sequencer must be present (`snd-seq`, loaded by every desktop distribution) and the user must be
able to open `/dev/snd/seq` - on some distributions that means being in the `audio` group (`sudo usermod -aG audio $USER`,
then log in again).

### Android, iPhone, iPad

Not supported. Nothing needs to be linked; the stub compiles everywhere.

---

## API reference

```cpp
#include "MidiInput.h"
```

### Opening and closing

| Call | What it does |
| --- | --- |
| `int OpenAll(int onlyPort = -1)` | Lists the input ports and opens every one of them, or only port `onlyPort` when it is 0 or more. Returns the number opened. Calling it again re-opens (it closes first), so it is also how a game switches between "all devices" and one device. |
| `void CloseAll()` | Closes every open port. Safe when none is open. The destructor calls it. Clears the held-note table. |
| `bool Refresh()` | The hot-plug check: when the number of ports changed since the last open, re-opens them all (keeping the `onlyPort` choice). Cheap when nothing changed (one OS query). Returns `true` when the device set changed. Call it every 1-2 seconds from the game thread. |

### Devices

| Call | What it returns |
| --- | --- |
| `int DeviceCount()` | ports found by the last `OpenAll` / `Refresh` (open or not) |
| `int OpenCount()` | ports actually open: **0 means "MIDI not found"** |
| `bool IsOpen()` | `OpenCount() > 0` |
| `const std::wstring& DeviceName(int i)` | the port's name as the OS reports it, in ASCII (other characters become `?`); `""` for a bad index |
| `bool Supported()` | `false` where there is no MIDI back end (Android, iOS / iPadOS, or Linux when `libasound.so.2` is missing at run time) |

Device indices are positions in the OS's port list and are the same numbers `OpenAll(onlyPort)` takes and
`MidiEvent::device` carries. After a `Refresh()` that returned `true` the list may have changed order: read the names again.

### Events

| Call | What it does |
| --- | --- |
| `size_t Poll(MidiEvent* out, size_t max)` | Moves up to `max` queued events (oldest first) into `out` and returns how many. **Game thread only.** Call it once a frame. |
| `void Flush()` | Throws away everything queued - e.g. when a song starts, so keys pressed in a menu never count. |
| `bool NoteHeld(int note)` | Whether note 0-127 is held right now (any channel, any port). Updated on the driver thread, so it is live between frames. Safe from any thread. |

### Diagnostics and the clock

| Call | What it returns |
| --- | --- |
| `double SecondsSinceActivity()` | seconds since the last event arrived (a huge number if none ever did): drives an "activity" lamp |
| `uint64_t EventsReceived()` | channel messages received since the object was made |
| `uint64_t EventsDropped()` | events lost because the queue was full (or, on Linux, the kernel's queue overran) |
| `static double NowSeconds()` | the monotonic clock every event is stamped with (seconds, `std::chrono::steady_clock`) |

`OnShortMessage` and `OnBytes` are public only so the platform callbacks can reach them; games do not call them.

---

## The MidiEvent

```cpp
enum class MidiEventType : uint8_t { NoteOn = 0, NoteOff, ControlChange, PitchBend, ProgramChange, ChannelPressure, PolyPressure, Other };

struct MidiEvent
{
    double        time;      // arrival time, on MidiInput::NowSeconds()'s clock
    MidiEventType type;
    uint8_t       channel;   // 0..15 (MIDI channels 1..16)
    uint8_t       data1;     // note number / controller number / program
    uint8_t       data2;     // velocity / controller value / pressure
    int16_t       bend;      // PitchBend only: -8192 .. +8191, 0 = centred
    uint8_t       device;    // the port it came from (DeviceName(device))
};
```

| `type` | `data1` | `data2` | Typical source |
| --- | --- | --- | --- |
| `NoteOn` | note 0-127 (60 = middle C) | velocity **1**-127 | a key, a pad, a fret |
| `NoteOff` | note | release velocity | key released; **a NoteOn with velocity 0 arrives as NoteOff** |
| `ControlChange` | controller | value 0-127 | mod wheel (1), sustain pedal (64), volume (7), expression (11) |
| `PitchBend` | (low 7 bits) | (high 7 bits) | the bend wheel / a whammy bar: use `bend` |
| `ProgramChange` | program 0-127 | - | patch buttons |
| `ChannelPressure` | pressure | - | aftertouch |
| `PolyPressure` | note | pressure | polyphonic aftertouch |

Running status, system real-time bytes (clock, active sensing) and SysEx are handled inside the class: a game only ever sees
the channel messages above.

---

## Threading, timing and performance

- **Producers.** The OS delivers MIDI on its own thread: winmm's callback thread on Windows, CoreMIDI's high-priority thread
  on macOS, and on Linux a small reader thread of the class that sleeps in `poll()` (waking at least every 100 ms so
  `CloseAll` never waits longer). Each event is decoded and pushed into a fixed 1024-entry ring; producers serialise on a spin
  lock held only for one 16-byte copy.
- **Consumer.** The game thread drains the ring with `Poll()` without locking (acquire / release on the indices).
- **No allocation** after `OpenAll` on any platform: the hot path is a decode and a copy.
- **Timing.** Every event carries the time it ARRIVED, not the frame that read it. A game at 60 fps reads events up to
  16.7 ms late, but can place each one exactly:

  ```cpp
  const double now = MidiInput::NowSeconds();                 // once, right after Poll()
  const float  playedAt = songTime - static_cast<float>(now - ev.time);
  ```

- **Live held notes.** `NoteHeld` is updated on the driver thread, so a sustain can be checked between frames.
- **Full queue.** When more than 1024 events wait between two polls (over 60,000 a second at 60 fps - far beyond any
  instrument) the newest are dropped and counted in `EventsDropped()`.

---

## Examples

### 1. The smallest program: print every event (all platforms)

```cpp
#include "MidiInput.h"
#include <chrono>
#include <cstdio>
#include <thread>

int main()
{
    MidiInput midi;
    if (!midi.Supported()) { std::printf("No MIDI back end on this platform.\n"); return 0; }
    midi.OpenAll();
    std::printf("%d port(s) found, %d open\n", midi.DeviceCount(), midi.OpenCount());
    for (int i = 0; i < midi.DeviceCount(); ++i) std::printf("  %d: %ls\n", i, midi.DeviceName(i).c_str());

    MidiEvent ev[64];
    for (;;)
    {
        const size_t n = midi.Poll(ev, 64);
        for (size_t i = 0; i < n; ++i)
            std::printf("[%8.3f] dev %u ch %2u type %u  %3u %3u  bend %d\n", ev[i].time, ev[i].device, ev[i].channel + 1,
                        static_cast<unsigned>(ev[i].type), ev[i].data1, ev[i].data2, ev[i].bend);
        if (midi.Refresh()) std::printf("devices changed: %d open\n", midi.OpenCount());
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
```

Build lines:

```sh
# Windows (Developer Command Prompt)
cl /std:c++17 /EHsc /DUNICODE monitor.cpp MidiInput.cpp
# macOS
clang++ -std=c++17 monitor.cpp MidiInput.cpp -framework CoreMIDI -framework CoreFoundation -o monitor
# Linux
g++ -std=c++17 -Iinclude monitor.cpp MidiInput.cpp -ldl -pthread -o monitor
```

### 2. A scene's lifetime: open, refresh, close

```cpp
static MidiInput g_midi;            // one per scene / game; it owns its ports
static float     g_midiRefreshT = 0.0f;

void SceneEnter()
{
    g_midi.OpenAll();               // every port
    g_midi.Flush();                 // nothing pressed before the scene counts
}

void SceneFrame(float dt)
{
    if ((g_midiRefreshT -= dt) <= 0.0f)
    {
        g_midiRefreshT = 2.0f;      // hot-plug every two seconds
        if (g_midi.Refresh())
            ShowMessage(g_midi.IsOpen() ? L"MIDI CONNECTED" : L"MIDI DISCONNECTED");
    }
    // ... poll and use the events (examples below) ...
}

void SceneLeave()
{
    g_midi.CloseAll();              // the ports are free for other programs again
}
```

### 3. Judging notes at the moment they were played (rhythm games)

```cpp
MidiEvent ev[256];
const size_t n   = g_midi.Poll(ev, 256);
const double now = MidiInput::NowSeconds();
for (size_t i = 0; i < n; ++i)
{
    const MidiEvent& e = ev[i];
    if (e.type != MidiEventType::NoteOn) continue;
    const float playedAt = songTime - static_cast<float>(now - e.time);   // frame-independent hit time
    const float strength = e.data2 / 127.0f;                              // velocity: how hard
    JudgeHit(e.data1, playedAt, strength);
}
```

Music Master 2027 uses exactly this (`MmReadInput` in MusicMasterPlay.inl).

### 4. Held notes and sustains

```cpp
// a sustained note keeps scoring while its key is down - checked live, not from events
if (noteBeingHeld >= 0 && g_midi.NoteHeld(noteBeingHeld)) ScoreSustain(dt);
else EndSustain();

// a whole octave as lanes: any C, D, E ... held anywhere on the keyboard
bool laneDown[12] = {};
for (int note = 0; note < 128; ++note) if (g_midi.NoteHeld(note)) laneDown[note % 12] = true;
```

### 5. Controllers: mod wheel, sustain pedal, pitch bend

```cpp
for (size_t i = 0; i < n; ++i)
{
    const MidiEvent& e = ev[i];
    switch (e.type)
    {
    case MidiEventType::ControlChange:
        if (e.data1 == 1)  modWheel = e.data2 / 127.0f;            // CC 1  mod wheel
        if (e.data1 == 64) sustainPedal = e.data2 >= 64;           // CC 64 sustain pedal (on at 64 and up)
        if (e.data1 == 7)  volume = e.data2 / 127.0f;              // CC 7  volume slider
        break;
    case MidiEventType::PitchBend:
        bend = e.bend / 8192.0f;                                    // -1 .. +1 (a whammy bar on a MIDI guitar)
        break;
    case MidiEventType::ProgramChange:
        SelectPreset(e.data1);
        break;
    default: break;
    }
}
```

### 6. Letting the player choose a device

```cpp
// a menu row cycling ALL DEVICES, device 0, device 1, ...
int choice = -1;                                       // -1 = every port
void ChangeDevice(int step)
{
    const int count = g_midi.DeviceCount() + 1;        // + "all"
    int v = (choice + 1 + step + count) % count;
    choice = v - 1;
    g_midi.OpenAll(choice);                            // re-opens with the new choice
}
const wchar_t* DeviceLabel()
{
    if (!g_midi.Supported()) return L"NOT ON THIS SYSTEM";
    if (choice < 0) return g_midi.DeviceCount() ? L"ALL DEVICES" : L"NONE FOUND";
    return g_midi.DeviceName(choice).c_str();
}
// after Refresh() returned true the chosen port may be gone:
if (choice >= g_midi.DeviceCount()) { choice = -1; g_midi.OpenAll(-1); }
```

### 7. Drum kits: the General MIDI drum map

E-drum kits send fixed note numbers (channel 10, `channel == 9`):

```cpp
int DrumPad(uint8_t note)
{
    switch (note)
    {
    case 35: case 36:                     return KICK;
    case 37: case 38: case 40:            return SNARE;      // side stick, snare, rim shot
    case 42: case 44: case 46:            return HIHAT;      // closed, pedal, open
    case 48: case 50:                     return HIGH_TOM;
    case 45: case 47:                     return MID_TOM;
    case 41: case 43:                     return FLOOR_TOM;
    case 49: case 57: case 52: case 55:   return CRASH;
    case 51: case 53: case 59:            return RIDE;
    default:                              return -1;
    }
}
```

### 8. MIDI LEARN: map any controller to game lanes

```cpp
int8_t learnMap[128] = {};                        // note -> lane + 1 (0 = not learned)
int    learnLane = -1;                            // the lane waiting for a note (-1 = not learning)

void OnNoteOn(const MidiEvent& e)
{
    if (learnLane >= 0) { learnMap[e.data1] = static_cast<int8_t>(learnLane + 1); if (++learnLane == laneCount) learnLane = -1; return; }
    const int lane = learnMap[e.data1] ? learnMap[e.data1] - 1 : AutoLane(e.data1);
    PressLane(lane, e);
}
```

### 9. An activity lamp and a "MIDI NOT FOUND" warning

```cpp
const bool  found = g_midi.IsOpen();
const float glow  = static_cast<float>(1.0 - std::min(1.0, g_midi.SecondsSinceActivity() * 4.0));   // flashes on each event
DrawLamp(x, y, found ? Mix(DarkGreen, BrightGreen, glow) : Red);
if (!g_midi.Supported())  DrawText(L"MIDI IS SUPPORTED ON WINDOWS, MACOS AND LINUX");
else if (!found)          DrawText(L"MIDI NOT FOUND - CONNECT A USB MIDI INSTRUMENT");
if (g_midi.EventsDropped() > 0) LogOnce(L"MIDI events dropped: poll more often or with a bigger buffer");
```

---

## Troubleshooting by platform

### Windows

- **The device is listed but no events arrive, or `OpenCount()` is lower than `DeviceCount()`.** winmm ports are
  exclusive: another program (a DAW, a synth, the browser's Web MIDI) has the port open. Close it and call `OpenAll()`
  again (or wait for the next `Refresh()` after re-plugging).
- **A Bluetooth MIDI device does not appear.** winmm lists only devices with a winmm driver: pair it through a BLE-MIDI
  bridge or use a USB cable.
- **Names look truncated.** winmm limits names to 31 characters.

### macOS

- **Nothing is listed.** Open *Audio MIDI Setup* > *Window* > *Show MIDI Studio*: the device must be shown there (and not
  greyed out). Bluetooth MIDI devices are connected from that window first.
- Ports are shared on macOS: a DAW running at the same time does not block the game.

### Linux

- **`Supported()` is false.** `libasound.so.2` was not found (or is incomplete) at run time. Install the ALSA runtime
  library (`libasound2` on Debian/Ubuntu, `alsa-lib` on Fedora/Arch/openSUSE) - no development package is needed.
- **`DeviceCount()` is 0 with the instrument plugged in.** Check `aconnect -i` (package `alsa-utils`): the device must be listed
  there. If `aconnect` reports no sequencer, run `sudo modprobe snd-seq`; if it reports a permission error, add the user to
  the `audio` group.
- **"Midi Through" is ignored on purpose**: the kernel's loop-back port exists on every machine, and counting it would make
  MIDI look connected with nothing plugged in.
- **PipeWire / JACK.** USB MIDI devices appear in the ALSA sequencer under PipeWire (the default on current Fedora and Ubuntu)
  and with JACK's a2jmidid bridge, so no extra setup is needed. Software keyboards (VMPK and the like) work too when they
  create a readable ALSA port.
- Ports are shared on Linux: other programs may read the same device at the same time.

---

## Limits

- **Input only**: no MIDI output (lights, sounds on the instrument).
- **16 ports** at most are opened (`kMaxPorts`); more are listed but ignored.
- **Channel messages only**: SysEx, MIDI clock and MIDI 2.0 / UMP are not delivered.
- **Hot-plug watches the port COUNT**: unplugging one device and plugging another between two `Refresh()` calls keeps the old
  list until the count changes or `OpenAll()` is called.
- **Device names** are ASCII (they are drawn in the engine's stroke font).
- **Android, iPhone and iPad are not supported** (the stub reports no devices).

Used by Music Master 2027: `MusicMasterPlay.inl` (`MmReadInput`: polling, hit times, held notes, MIDI LEARN) and
`MusicMasterUI.inl` (`MmMidiFrame`: open on scene entry, `Refresh()` every 2 s, close on leave; the MIDI panel).
