// MidiInput.h
//
// A small, INDEPENDENT real-time MIDI input class for CPGE (no engine dependencies beyond Platform.h), written to be copied
// into the master CPGE project as-is.  It opens every connected MIDI input port (USB MIDI keyboards, e-drum kits, MIDI
// guitars / basses / keytars, Rock Band style MIDI adapters, USB-MIDI cables) and hands the game a stream of decoded,
// time-stamped events.
//
//   Windows : winmm (midiInOpen with a CALLBACK_FUNCTION).  Linked with #pragma comment(lib, "winmm.lib").
//   macOS   : CoreMIDI (MIDIClientCreate + MIDIInputPortCreate, every source connected).  Link "-framework CoreMIDI"
//             and "-framework CoreFoundation".
//   Linux   : the ALSA SEQUENCER (snd_seq: every readable hardware / software MIDI port subscribed to one input port, read
//             on a small poll() thread).  Works on every desktop (X11, Wayland; PipeWire, PulseAudio and JACK all expose USB
//             MIDI through it).  NO ALSA PACKAGE is needed to build: ./include/AlsaSeqLite.h declares the API and loads
//             libasound.so.2 (present on every Linux desktop) at run time with dlopen - link only -ldl (glibc < 2.34) and
//             -pthread.  Supported() is false on a machine without libasound.  The user needs read access to /dev/snd/seq
//             (the "audio" group on some distributions).
//   others  : a stub that reports no devices (Android, iOS / iPadOS: not supported).  The class still compiles and links,
//             so shared code needs no #if.
//
// THREADING.  The OS delivers MIDI on its own driver thread(s).  The callback decodes the message, stamps it with the
// receive time on MidiInput::NowSeconds()'s clock (std::chrono::steady_clock) and pushes it into a fixed 1024-entry
// ring buffer; the game thread drains the ring with Poll() once a frame.  Producers (one or several driver threads)
// serialise on a tiny spin lock that is held only for the copy of one 16-byte event; the consumer never locks
// (acquire / release on the indices).  Nothing is allocated after Open(): the hot path is allocation-free.
//
// LATENCY.  Events carry the time they ARRIVED (not the time the game saw them), so a game running at 60 fps can place a
// hit to well under a millisecond by comparing ev.time with NowSeconds() at the moment it polls: songTimeOfHit =
// songTimeNow - (NowSeconds() - ev.time).  The held-note table (NoteHeld) is updated on the driver thread as well, so
// sustains read the live state of every key without waiting for a frame.
//
// HOT-PLUG.  Call Refresh() now and then (every second or two) from the game thread: when the number of ports changed it
// closes and re-opens them all, so a device plugged in during play starts working without a restart.  Refresh() returns
// true when the device set changed.
//
// See Docs/MidiInput-Example-Usage.md.
#pragma once

#include "Platform.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#if defined(PLATFORM_LINUX)
    #include <thread>                                  // the ALSA sequencer reader thread
#endif

// One decoded MIDI channel message.  Running status and the "note on with velocity 0 means note off" rule are already
// resolved: a game only ever sees NoteOn (velocity 1..127) and NoteOff.
enum class MidiEventType : uint8_t { NoteOn = 0, NoteOff, ControlChange, PitchBend, ProgramChange, ChannelPressure, PolyPressure, Other };
struct MidiEvent
{
    double        time = 0.0;               // arrival time in seconds on MidiInput::NowSeconds()'s clock
    MidiEventType type = MidiEventType::Other;
    uint8_t       channel = 0;              // 0..15
    uint8_t       data1 = 0;                // note number / controller number / program
    uint8_t       data2 = 0;                // velocity / controller value / pressure
    int16_t       bend = 0;                 // PitchBend only: -8192 .. +8191 (0 = centred)
    uint8_t       device = 0;               // the index of the port it came from (DeviceName)
};

class MidiInput
{
public:
    static constexpr int kMaxPorts = 16;                    // ports opened at most (more are ignored)
    static constexpr int kRingSize = 1024;                  // events buffered between two Poll() calls (power of two)

    MidiInput();
    ~MidiInput();
    MidiInput(const MidiInput&) = delete;
    MidiInput& operator=(const MidiInput&) = delete;

    // Enumerates the input ports and opens every one of them (or only `onlyPort` when >= 0).  Returns the number opened.
    int  OpenAll(int onlyPort = -1);
    // Closes every open port (safe when none is open).  Called by the destructor.
    void CloseAll();
    // Hot-plug check: when the number of ports changed since the last open, closes and re-opens them (keeping the
    // `onlyPort` choice of the last OpenAll).  Cheap (one OS count query) when nothing changed.  True when the set changed.
    bool Refresh();

    int  DeviceCount() const { return m_deviceCount; }       // ports found by the last OpenAll / Refresh
    int  OpenCount() const { return m_openCount; }           // ports actually open (0 = "MIDI NOT FOUND")
    bool IsOpen() const { return m_openCount > 0; }
    const std::wstring& DeviceName(int i) const;             // "" for a bad index
    bool Supported() const;                                   // false on platforms without a MIDI back end

    // Drains up to `max` events (oldest first) into `out`; returns how many.  Game thread only.
    size_t Poll(MidiEvent* out, size_t max);
    // Throws away everything queued (e.g. when a song starts, so stale presses do not count).
    void   Flush();

    // The live state of a note (any channel, any port): held between its NoteOn and NoteOff.  Safe from any thread.
    bool   NoteHeld(int note) const;
    // Seconds since the last event arrived (a large number when none ever did): drives "activity" lamps.
    double SecondsSinceActivity() const;
    uint64_t EventsReceived() const { return m_received.load(std::memory_order_relaxed); }
    uint64_t EventsDropped() const { return m_dropped.load(std::memory_order_relaxed); }

    // The clock every event is stamped with (seconds, monotonic).
    static double NowSeconds();

    // ---- used by the platform callbacks (public so the C callbacks can reach them; not part of the game-facing API) ----
    void   OnShortMessage(uint8_t status, uint8_t d1, uint8_t d2, uint8_t device, double time);   // one complete channel message
    void   OnBytes(const uint8_t* bytes, size_t n, uint8_t device, double time);                   // a raw byte stream (macOS packets)

private:
    void Push(const MidiEvent& e);
    int  QueryPortCount() const;

    MidiEvent              m_ring[kRingSize];
    std::atomic<uint32_t>  m_write{ 0 }, m_read{ 0 };
    std::atomic_flag       m_pushLock = ATOMIC_FLAG_INIT;     // producers only (driver threads)
    std::atomic<uint32_t>  m_held[4];                         // 128-bit held-note table (bit n = note n; zeroed by the constructor)
    std::atomic<uint64_t>  m_received{ 0 }, m_dropped{ 0 };
    std::atomic<double>    m_lastEvent{ -1.0 };
    uint8_t                m_runStatus[kMaxPorts] = {};      // running status per port (byte-stream back ends)
    int                    m_deviceCount = 0, m_openCount = 0, m_onlyPort = -1;
    std::vector<std::wstring> m_names;
    void*                  m_handles[kMaxPorts] = {};        // Windows: HMIDIIN per port
    #if defined(PLATFORM_MACOS)
        uint32_t           m_client = 0, m_port = 0;          // MIDIClientRef / MIDIPortRef (UInt32 on macOS)
    #endif
    #if defined(PLATFORM_LINUX)
        // ALSA sequencer.  Two client handles: m_seq is READ only by the reader thread (events) and changed only while that thread is
        // stopped (connections); m_seqQuery serves the game thread's port listing (Refresh), so the two never share a handle at once.
        void               AlsaLoop();                       // the reader thread's body
        void*              m_seq = nullptr;                  // snd_seq_t* (input, non-blocking)
        void*              m_seqQuery = nullptr;             // snd_seq_t* (port listing only)
        int                m_alsaPort = -1;                  // our input port on m_seq
        int                m_srcAddr[kMaxPorts] = {};        // each open source as (client << 8) | port: an event's sender -> its device index
        std::thread        m_alsaThread;
        std::atomic<bool>  m_alsaStop{ false };
    #endif
};
