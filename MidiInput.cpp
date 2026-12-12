// MidiInput.cpp - see MidiInput.h.  Windows: winmm.  macOS: CoreMIDI.  Linux: the ALSA sequencer (./include/AlsaSeqLite.h).  Android / iOS: a stub.
#include "MidiInput.h"
#include <algorithm>
#include <chrono>
#include <cstring>

#if defined(PLATFORM_WINDOWS)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <mmsystem.h>
    #pragma comment(lib, "winmm.lib")
#elif defined(PLATFORM_MACOS)
    #include <CoreMIDI/CoreMIDI.h>
    #include <CoreFoundation/CoreFoundation.h>
#elif defined(PLATFORM_LINUX)
    #include "AlsaSeqLite.h"        // ./include: the ALSA sequencer API, loaded at run time (no ALSA package needed to build)
    #include <cerrno>
#endif

// ---- the clock -------------------------------------------------------------------------------------------------------------------------
double MidiInput::NowSeconds()
{
    using namespace std::chrono;
    static const steady_clock::time_point origin = steady_clock::now();                 // seconds since first use: doubles keep microseconds for years
    return duration<double>(steady_clock::now() - origin).count();
}

MidiInput::MidiInput()
{
    for (std::atomic<uint32_t>& h : m_held) h.store(0u, std::memory_order_relaxed);
}
MidiInput::~MidiInput()
{
    CloseAll();
    #if defined(PLATFORM_LINUX)
        // the sequencer clients outlive CloseAll (like the CoreMIDI client): they go with the object
        const AlsaSeqLite::Api& A = AlsaSeqLite::Get();
        if (A.ok && m_seq) A.close(static_cast<AlsaSeqLite::Seq*>(m_seq));
        if (A.ok && m_seqQuery) A.close(static_cast<AlsaSeqLite::Seq*>(m_seqQuery));
        m_seq = m_seqQuery = nullptr;
    #endif
}

const std::wstring& MidiInput::DeviceName(int i) const
{
    static const std::wstring none;
    return (i >= 0 && i < static_cast<int>(m_names.size())) ? m_names[static_cast<size_t>(i)] : none;
}

// ---- the ring buffer -----------------------------------------------------------------------------------------------------------------------
// Producers (driver threads) take the spin lock for one copy; the consumer (game thread) reads without locking.  When the ring is full the
// NEWEST event is dropped and counted: at 60 fps a full ring means over 60,000 events a second, far beyond any instrument.
void MidiInput::Push(const MidiEvent& e)
{
    while (m_pushLock.test_and_set(std::memory_order_acquire)) {}
    const uint32_t w = m_write.load(std::memory_order_relaxed);
    if (w - m_read.load(std::memory_order_acquire) >= static_cast<uint32_t>(kRingSize)) m_dropped.fetch_add(1, std::memory_order_relaxed);
    else { m_ring[w & (kRingSize - 1)] = e; m_write.store(w + 1, std::memory_order_release); }
    m_pushLock.clear(std::memory_order_release);
}
size_t MidiInput::Poll(MidiEvent* out, size_t max)
{
    size_t n = 0;
    uint32_t r = m_read.load(std::memory_order_relaxed);
    const uint32_t w = m_write.load(std::memory_order_acquire);
    while (r != w && n < max) out[n++] = m_ring[(r++) & (kRingSize - 1)];
    m_read.store(r, std::memory_order_release);
    return n;
}
void MidiInput::Flush() { m_read.store(m_write.load(std::memory_order_acquire), std::memory_order_release); }

bool MidiInput::NoteHeld(int note) const
{
    if (note < 0 || note > 127) return false;
    return (m_held[note >> 5].load(std::memory_order_relaxed) >> (note & 31)) & 1u;
}
double MidiInput::SecondsSinceActivity() const
{
    const double t = m_lastEvent.load(std::memory_order_relaxed);
    return (t < 0.0) ? 1.0e9 : NowSeconds() - t;
}

// ---- decoding (shared by every back end) ---------------------------------------------------------------------------------------------------
// One complete channel-voice message.  System messages (0xF0 and up: clock, active sensing, sysex) are ignored: a rhythm game has no use
// for them, and active sensing alone would arrive every 300 ms.
void MidiInput::OnShortMessage(uint8_t status, uint8_t d1, uint8_t d2, uint8_t device, double time)
{
    if (status < 0x80 || status >= 0xF0) return;
    MidiEvent e;
    e.time = time; e.channel = status & 0x0F; e.data1 = d1 & 0x7F; e.data2 = d2 & 0x7F; e.device = device;
    switch (status & 0xF0)
    {
    case 0x90: e.type = (e.data2 > 0) ? MidiEventType::NoteOn : MidiEventType::NoteOff; break;   // velocity 0 = note off (running-status keyboards)
    case 0x80: e.type = MidiEventType::NoteOff; break;
    case 0xA0: e.type = MidiEventType::PolyPressure; break;
    case 0xB0: e.type = MidiEventType::ControlChange; break;
    case 0xC0: e.type = MidiEventType::ProgramChange; break;
    case 0xD0: e.type = MidiEventType::ChannelPressure; break;
    case 0xE0: e.type = MidiEventType::PitchBend; e.bend = static_cast<int16_t>((static_cast<int>(e.data2) << 7 | e.data1) - 8192); break;
    default:   return;
    }
    if (e.type == MidiEventType::NoteOn || e.type == MidiEventType::NoteOff)
    {
        const uint32_t bit = 1u << (e.data1 & 31);
        if (e.type == MidiEventType::NoteOn) m_held[e.data1 >> 5].fetch_or(bit, std::memory_order_relaxed);
        else m_held[e.data1 >> 5].fetch_and(~bit, std::memory_order_relaxed);
    }
    m_received.fetch_add(1, std::memory_order_relaxed);
    m_lastEvent.store(time, std::memory_order_relaxed);
    Push(e);
}
// A raw MIDI byte stream (CoreMIDI packets): handles running status, skips system real-time bytes anywhere and sysex blocks.
void MidiInput::OnBytes(const uint8_t* bytes, size_t n, uint8_t device, double time)
{
    if (device >= kMaxPorts) return;
    uint8_t& run = m_runStatus[device];
    size_t i = 0;
    while (i < n)
    {
        const uint8_t b = bytes[i];
        if (b >= 0xF8) { ++i; continue; }                                                 // real-time (clock, sensing): one byte, may sit anywhere
        if (b == 0xF0) { while (i < n && bytes[i] != 0xF7) ++i; ++i; run = 0; continue; }  // sysex: skip to its end
        if (b >= 0xF0) { run = 0; ++i; continue; }                                         // other system common: cancels running status
        if (b & 0x80) { run = b; ++i; }
        if (!run) { ++i; continue; }                                                       // data without a status: nothing to attach it to
        const uint8_t hi = run & 0xF0;
        const size_t need = (hi == 0xC0 || hi == 0xD0) ? 1u : 2u;
        if (i + need > n) break;
        OnShortMessage(run, bytes[i], need > 1 ? bytes[i + 1] : 0, device, time);
        i += need;
    }
}

// =====================================================================================================================================
#if defined(PLATFORM_WINDOWS)
// winmm calls this on its own thread.  Only the decode and the ring push happen here: winmm forbids calling other midi* functions inside it.
// dwInstance carries the port index; the MidiInput object is found through a table set before the port is started.
static MidiInput* g_midiOwner[MidiInput::kMaxPorts] = {};
static void CALLBACK MidiInProc(HMIDIIN, UINT msg, DWORD_PTR instance, DWORD_PTR p1, DWORD_PTR)
{
    if (msg != MIM_DATA) return;                                                           // (MIM_LONGDATA: sysex is not used; no buffers are queued)
    const size_t port = static_cast<size_t>(instance);
    if (port >= static_cast<size_t>(MidiInput::kMaxPorts) || !g_midiOwner[port]) return;
    const DWORD m = static_cast<DWORD>(p1);
    g_midiOwner[port]->OnShortMessage(static_cast<uint8_t>(m & 0xFF), static_cast<uint8_t>((m >> 8) & 0xFF), static_cast<uint8_t>((m >> 16) & 0xFF),
                                      static_cast<uint8_t>(port), MidiInput::NowSeconds());
}
bool MidiInput::Supported() const { return true; }
int  MidiInput::QueryPortCount() const { return static_cast<int>(midiInGetNumDevs()); }
int  MidiInput::OpenAll(int onlyPort)
{
    CloseAll();
    m_onlyPort = onlyPort;
    m_deviceCount = QueryPortCount();
    m_names.assign(static_cast<size_t>(m_deviceCount), std::wstring());
    for (int i = 0; i < m_deviceCount; ++i)
    {
        MIDIINCAPSW caps = {};
        if (midiInGetDevCapsW(static_cast<UINT_PTR>(i), &caps, sizeof(caps)) == MMSYSERR_NOERROR) m_names[static_cast<size_t>(i)] = caps.szPname;
        if (i >= kMaxPorts || (onlyPort >= 0 && i != onlyPort)) continue;
        g_midiOwner[i] = this;
        HMIDIIN h = nullptr;
        if (midiInOpen(&h, static_cast<UINT>(i), reinterpret_cast<DWORD_PTR>(&MidiInProc), static_cast<DWORD_PTR>(i), CALLBACK_FUNCTION) != MMSYSERR_NOERROR) { g_midiOwner[i] = nullptr; continue; }
        if (midiInStart(h) != MMSYSERR_NOERROR) { midiInClose(h); g_midiOwner[i] = nullptr; continue; }
        m_handles[i] = h;
        ++m_openCount;
    }
    return m_openCount;
}
void MidiInput::CloseAll()
{
    for (int i = 0; i < kMaxPorts; ++i)
    {
        HMIDIIN h = static_cast<HMIDIIN>(m_handles[i]);
        if (!h) continue;
        midiInStop(h); midiInReset(h); midiInClose(h);                                     // after close no callback runs for this port
        m_handles[i] = nullptr;
        g_midiOwner[i] = nullptr;
    }
    m_openCount = 0;
    for (std::atomic<uint32_t>& h : m_held) h.store(0u, std::memory_order_relaxed);
}
bool MidiInput::Refresh()
{
    if (QueryPortCount() == m_deviceCount) return false;
    OpenAll(m_onlyPort);
    return true;
}

// =====================================================================================================================================
#elif defined(PLATFORM_MACOS)
// CoreMIDI calls this on its own high-priority thread with a list of packets from one source; refCon is the MidiInput, srcConnRefCon the
// port index given to MIDIPortConnectSource.
static void MidiReadProc(const MIDIPacketList* list, void* refCon, void* srcConnRefCon)
{
    MidiInput* self = static_cast<MidiInput*>(refCon);
    if (!self || !list) return;
    const uint8_t dev = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(srcConnRefCon));
    const double now = MidiInput::NowSeconds();                                           // the arrival time (CoreMIDI's own stamp is a host time)
    const MIDIPacket* p = &list->packet[0];
    for (UInt32 k = 0; k < list->numPackets; ++k)
    {
        self->OnBytes(p->data, p->length, dev, now);
        p = MIDIPacketNext(p);
    }
}
static std::wstring MidiCfToWide(CFStringRef s)
{
    std::wstring out;
    if (!s) return out;
    char buf[256] = {};
    if (CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8))
        for (const char* c = buf; *c; ++c) out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*c) < 0x80 ? *c : '?'));   // names are shown in the stroke font (ASCII)
    return out;
}
bool MidiInput::Supported() const { return true; }
int  MidiInput::QueryPortCount() const { return static_cast<int>(MIDIGetNumberOfSources()); }
int  MidiInput::OpenAll(int onlyPort)
{
    CloseAll();
    m_onlyPort = onlyPort;
    if (!m_client)
    {
        MIDIClientRef c = 0; MIDIPortRef p = 0;
        if (MIDIClientCreate(CFSTR("CPGE MidiInput"), nullptr, nullptr, &c) != noErr) return 0;
        if (MIDIInputPortCreate(c, CFSTR("CPGE In"), MidiReadProc, this, &p) != noErr) { MIDIClientDispose(c); return 0; }
        m_client = c; m_port = p;
    }
    m_deviceCount = QueryPortCount();
    m_names.assign(static_cast<size_t>(m_deviceCount), std::wstring());
    for (int i = 0; i < m_deviceCount; ++i)
    {
        const MIDIEndpointRef src = MIDIGetSource(static_cast<ItemCount>(i));
        CFStringRef name = nullptr;
        if (MIDIObjectGetStringProperty(src, kMIDIPropertyDisplayName, &name) == noErr && name) { m_names[static_cast<size_t>(i)] = MidiCfToWide(name); CFRelease(name); }
        if (i >= kMaxPorts || (onlyPort >= 0 && i != onlyPort)) continue;
        m_runStatus[i] = 0;
        if (MIDIPortConnectSource(m_port, src, reinterpret_cast<void*>(static_cast<uintptr_t>(i))) == noErr) { m_handles[i] = reinterpret_cast<void*>(static_cast<uintptr_t>(src)); ++m_openCount; }
    }
    return m_openCount;
}
void MidiInput::CloseAll()
{
    for (int i = 0; i < kMaxPorts; ++i)
    {
        if (!m_handles[i]) continue;
        if (m_port) MIDIPortDisconnectSource(m_port, static_cast<MIDIEndpointRef>(reinterpret_cast<uintptr_t>(m_handles[i])));
        m_handles[i] = nullptr;
    }
    m_openCount = 0;
    for (std::atomic<uint32_t>& h : m_held) h.store(0u, std::memory_order_relaxed);
    // (the client and port live until the object dies: CoreMIDI clients are cheap to keep and slow to recreate)
}
bool MidiInput::Refresh()
{
    if (QueryPortCount() == m_deviceCount) return false;
    OpenAll(m_onlyPort);
    return true;
}

// =====================================================================================================================================
#elif defined(PLATFORM_LINUX)
// The ALSA SEQUENCER: every desktop Linux routes MIDI hardware through it (the kernel's snd-seq; PipeWire and JACK bridge to it too), so a
// USB keyboard appears as a sequencer client the moment it is plugged in.  One input port of ours is SUBSCRIBED to each source; a reader
// thread waits on poll() and turns the already-parsed sequencer events back into channel messages for the shared decoder.
// The library is loaded at RUN time through ./include/AlsaSeqLite.h (dlopen of libasound.so.2), so building needs no ALSA package and a
// machine without libasound simply reports no MIDI.
using AlsaSeqLite::Seq;

// ASCII for the stroke font (like the CoreMIDI names): other characters show as '?'.
static void MidiAppendAscii(std::wstring& w, const char* s)
{
    if (!s) return;
    for (; *s; ++s) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*s) < 0x80 ? *s : '?'));
}
// Lists the ports MIDI can be read from, in a stable order (client, then port): readable, subscribable, exported MIDI ports - but not the
// system client and not the kernel's "Midi Through" loop-back, which exists on every machine and would make MIDI look connected with
// nothing plugged in.  Fills the names and the (client << 8 | port) addresses when given; returns the count.  Game thread only (the two
// info records are allocated once and reused).
static int MidiAlsaList(Seq* seq, std::vector<std::wstring>* names, int* addrs, int maxAddrs)
{
    const AlsaSeqLite::Api& A = AlsaSeqLite::Get();
    if (!seq || !A.ok) return 0;
    static AlsaSeqLite::ClientInfo* ci = nullptr;
    static AlsaSeqLite::PortInfo* pi = nullptr;
    if (!ci && A.clientInfoMalloc(&ci) < 0) { ci = nullptr; return 0; }
    if (!pi && A.portInfoMalloc(&pi) < 0) { pi = nullptr; return 0; }
    A.clientInfoSetClient(ci, -1);
    int n = 0;
    while (A.queryNextClient(seq, ci) >= 0)
    {
        const int client = A.clientInfoGetClient(ci);
        const char* cname = A.clientInfoGetName(ci);
        if (client == AlsaSeqLite::kClientSystem || (cname && std::strncmp(cname, "Midi Through", 12) == 0)) continue;
        A.portInfoSetClient(pi, client);
        A.portInfoSetPort(pi, -1);
        while (A.queryNextPort(seq, pi) >= 0)
        {
            const unsigned caps = A.portInfoGetCapability(pi), type = A.portInfoGetType(pi);
            const unsigned need = AlsaSeqLite::kCapRead | AlsaSeqLite::kCapSubsRead;
            if ((caps & need) != need || (caps & AlsaSeqLite::kCapNoExport) || !(type & AlsaSeqLite::kTypeMidiGeneric)) continue;
            if (names)
            {
                // the device's name, plus the port's when it adds something ("Keystation 49 MK3", "U-Turn: Port 2")
                std::wstring w;
                const char* pname = A.portInfoGetName(pi);
                MidiAppendAscii(w, cname);
                if (pname && (!cname || std::strncmp(pname, cname, std::strlen(cname)) != 0)) { w += L": "; MidiAppendAscii(w, pname); }
                names->push_back(w);
            }
            if (addrs && n < maxAddrs) addrs[n] = (client << 8) | A.portInfoGetPort(pi);
            ++n;
        }
    }
    return n;
}
// The reader thread: waits on the sequencer's descriptors (100 ms at most, so CloseAll never waits longer), drains every queued event and
// hands it on as a channel message, stamped with its arrival time.
void MidiInput::AlsaLoop()
{
    const AlsaSeqLite::Api& A = AlsaSeqLite::Get();
    Seq* seq = static_cast<Seq*>(m_seq);
    pollfd fds[8];
    const int nfd = (std::min)(8, A.pollDescriptorsCount(seq, POLLIN));
    if (nfd <= 0) return;
    A.pollDescriptors(seq, fds, static_cast<unsigned int>(nfd), POLLIN);
    while (!m_alsaStop.load(std::memory_order_acquire))
    {
        if (poll(fds, static_cast<nfds_t>(nfd), 100) <= 0) continue;
        for (;;)
        {
            AlsaSeqLite::Event* ev = nullptr;
            const int r = A.eventInput(seq, &ev);
            if (r == -ENOSPC) { m_dropped.fetch_add(1, std::memory_order_relaxed); continue; }   // the kernel queue overran (events lost): read on
            if (r < 0 || !ev) break;                                                              // -EAGAIN: drained
            const double now = NowSeconds();
            const int from = (static_cast<int>(ev->source.client) << 8) | static_cast<int>(ev->source.port);
            int dev = -1;
            for (int i = 0; i < kMaxPorts; ++i) if (m_handles[i] && m_srcAddr[i] == from) { dev = i; break; }
            if (dev < 0) continue;                                                                // a sender we did not subscribe to
            const uint8_t d = static_cast<uint8_t>(dev);
            const AlsaSeqLite::EvNote& nt = ev->data.note;
            const AlsaSeqLite::EvCtrl& cc = ev->data.control;
            switch (ev->type)
            {
            case AlsaSeqLite::kEvNoteOn:     OnShortMessage(static_cast<uint8_t>(0x90 | (nt.channel & 0x0F)), nt.note, nt.velocity, d, now); break;
            case AlsaSeqLite::kEvNoteOff:    OnShortMessage(static_cast<uint8_t>(0x80 | (nt.channel & 0x0F)), nt.note, nt.velocity, d, now); break;
            case AlsaSeqLite::kEvKeyPress:   OnShortMessage(static_cast<uint8_t>(0xA0 | (nt.channel & 0x0F)), nt.note, nt.velocity, d, now); break;
            case AlsaSeqLite::kEvController: OnShortMessage(static_cast<uint8_t>(0xB0 | (cc.channel & 0x0F)), static_cast<uint8_t>(cc.param), static_cast<uint8_t>(cc.value), d, now); break;
            case AlsaSeqLite::kEvPgmChange:  OnShortMessage(static_cast<uint8_t>(0xC0 | (cc.channel & 0x0F)), static_cast<uint8_t>(cc.value), 0, d, now); break;
            case AlsaSeqLite::kEvChanPress:  OnShortMessage(static_cast<uint8_t>(0xD0 | (cc.channel & 0x0F)), static_cast<uint8_t>(cc.value), 0, d, now); break;
            case AlsaSeqLite::kEvPitchBend:                                                       // ALSA gives -8192 .. 8191: back to the 14-bit message
            {
                const int v = (std::clamp)(cc.value + 8192, 0, 16383);
                OnShortMessage(static_cast<uint8_t>(0xE0 | (cc.channel & 0x0F)), static_cast<uint8_t>(v & 0x7F), static_cast<uint8_t>(v >> 7), d, now);
                break;
            }
            default: break;                                                                       // clock, sysex, port announcements: not used
            }
        }
    }
}
bool MidiInput::Supported() const { return AlsaSeqLite::Get().ok; }                               // libasound.so.2 found and complete
int  MidiInput::QueryPortCount() const { return MidiAlsaList(static_cast<Seq*>(m_seqQuery), nullptr, nullptr, 0); }
int  MidiInput::OpenAll(int onlyPort)
{
    CloseAll();
    m_onlyPort = onlyPort;
    const AlsaSeqLite::Api& A = AlsaSeqLite::Get();
    if (!m_seq)                                                                                   // the two clients, once (they live until the object dies)
    {
        Seq* in = nullptr;
        Seq* q = nullptr;
        if (!A.ok || A.open(&in, "default", AlsaSeqLite::kOpenInput, AlsaSeqLite::kNonBlock) < 0) { m_deviceCount = 0; m_names.clear(); return 0; }   // no libasound / no sequencer / no access
        if (A.open(&q, "default", AlsaSeqLite::kOpenInput, AlsaSeqLite::kNonBlock) < 0) { A.close(in); m_deviceCount = 0; m_names.clear(); return 0; }
        A.setClientName(in, "CPGE MidiInput");
        A.setClientName(q, "CPGE MidiInput list");
        const int port = A.createSimplePort(in, "CPGE In", AlsaSeqLite::kCapWrite | AlsaSeqLite::kCapSubsWrite, AlsaSeqLite::kTypeMidiGeneric | AlsaSeqLite::kTypeApplication);
        if (port < 0) { A.close(in); A.close(q); m_deviceCount = 0; m_names.clear(); return 0; }
        m_seq = in; m_seqQuery = q; m_alsaPort = port;
    }
    int addrs[kMaxPorts] = {};
    m_names.clear();
    m_deviceCount = MidiAlsaList(static_cast<Seq*>(m_seqQuery), &m_names, addrs, kMaxPorts);
    Seq* seq = static_cast<Seq*>(m_seq);
    for (int i = 0; i < kMaxPorts; ++i) m_srcAddr[i] = -1;
    for (int i = 0; i < m_deviceCount && i < kMaxPorts; ++i)
    {
        if (onlyPort >= 0 && i != onlyPort) continue;
        if (A.connectFrom(seq, m_alsaPort, addrs[i] >> 8, addrs[i] & 0xFF) < 0) continue;         // (it vanished between the listing and now)
        m_srcAddr[i] = addrs[i];
        m_handles[i] = reinterpret_cast<void*>(static_cast<uintptr_t>(1));                         // (only "open" is recorded: the address is in m_srcAddr)
        ++m_openCount;
    }
    if (m_openCount > 0)                                                                          // the reader starts after the table is complete
    {
        m_alsaStop.store(false, std::memory_order_release);
        m_alsaThread = std::thread(&MidiInput::AlsaLoop, this);
    }
    return m_openCount;
}
void MidiInput::CloseAll()
{
    if (m_alsaThread.joinable()) { m_alsaStop.store(true, std::memory_order_release); m_alsaThread.join(); }   // the reader stops first: then the table may change
    const AlsaSeqLite::Api& A = AlsaSeqLite::Get();
    Seq* seq = static_cast<Seq*>(m_seq);
    for (int i = 0; i < kMaxPorts; ++i)
    {
        if (!m_handles[i]) continue;
        if (seq && A.ok && m_srcAddr[i] >= 0) A.disconnectFrom(seq, m_alsaPort, m_srcAddr[i] >> 8, m_srcAddr[i] & 0xFF);
        m_handles[i] = nullptr;
        m_srcAddr[i] = -1;
    }
    m_openCount = 0;
    for (std::atomic<uint32_t>& h : m_held) h.store(0u, std::memory_order_relaxed);
}
bool MidiInput::Refresh()
{
    if (!m_seqQuery) { if (!AlsaSeqLite::Get().ok) return false; OpenAll(m_onlyPort); return m_deviceCount > 0; }   // (never opened: try now)
    if (QueryPortCount() == m_deviceCount) return false;
    OpenAll(m_onlyPort);
    return true;
}

// =====================================================================================================================================
#else
// No MIDI back end on this platform (Android, iOS / iPadOS: not supported): the class reports no devices.
bool MidiInput::Supported() const { return false; }
int  MidiInput::QueryPortCount() const { return 0; }
int  MidiInput::OpenAll(int onlyPort) { m_onlyPort = onlyPort; m_deviceCount = 0; m_openCount = 0; m_names.clear(); return 0; }
void MidiInput::CloseAll() { m_openCount = 0; }
bool MidiInput::Refresh() { return false; }
#endif
