# MicInput - live microphone pitch

`MicInput.h/.cpp` is an independent class (Platform.h only) that reads the system's default recording device and publishes the
**note being sung** many times a second. Music Master 2027 uses it for the MICROPHONE (singing) instrument.

| Platform | Backend |
|---|---|
| Windows | WASAPI shared-mode capture (default `eCapture` endpoint), polled every 10 ms on the worker thread (COM MTA on that thread only) |
| macOS, Linux | miniaudio capture device (f32 mono at 16 kHz; the engine's single miniaudio unit provides the implementation) |
| Android, iOS | stub: `Supported()` is false, `Open()` fails |

macOS asks the user for microphone access; the Metal build sets `NSMicrophoneUsageDescription` (Metal/CMakeLists.txt). If access is
denied, capture delivers silence and no note is ever voiced.

## Pitch
YIN (cumulative mean normalised difference, threshold 0.15, parabolic refinement) on a 1024-sample window at 16 kHz every 256 samples
(one reading per 16 ms), 70 - 1000 Hz. A reading is **voiced** when it is louder than -48 dBFS and YIN finds a clear period (aperiodicity
under 0.25). `level` maps -60 .. 0 dBFS to 0 .. 1.

## Use
```cpp
MicInput mic;
if (mic.Open())                                  // false: no microphone (or unsupported platform)
{
    // once a frame:
    const MicPitch p = mic.Read();               // lock-free
    if (p.voiced)
    {
        const int note = static_cast<int>(std::lround(p.midi));        // 60 = middle C
        const float cents = (p.midi - static_cast<float>(note)) * 100.0f;
        const double lag = MicInput::NowSeconds() - p.time;             // how old the reading is (s)
    }
}
mic.Close();                                     // or let the destructor do it
```
`p.seq` rises with every analysed window: compare it with the last one consumed to tell a fresh reading from a repeat.

## Threading and cost
One worker thread captures (Windows) or drains the miniaudio ring (2 s, single producer / single consumer) and runs YIN: about
1024 x 230 multiply-adds per reading, a few hundredths of one core. Results are published through atomics; nothing is allocated
after `Open()`. On Windows `Open()` waits up to 3 s for the worker to open the device (normally a few milliseconds).
