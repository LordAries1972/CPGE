// AlsaSeqLite.h - the ALSA SEQUENCER (Linux MIDI) without the ALSA development package.
//
// CPGE's MidiInput reads MIDI on Linux through the ALSA sequencer.  Instead of compiling against <alsa/asoundlib.h> and linking
// -lasound (which needs libasound2-dev / alsa-lib-devel on the BUILD machine), this header declares the small part of the sequencer
// API that MidiInput uses and loads the library at RUN time with dlopen("libasound.so.2").  libasound.so.2 is installed on every
// Linux desktop (all desktop audio - PulseAudio, PipeWire, JACK - depends on it), so:
//
//   * building needs nothing beyond the C++ compiler and this header (plus -ldl on glibc older than 2.34, which the engine links);
//   * a machine without libasound simply reports "no MIDI" (Api().ok == false) instead of failing to start.
//
// What is declared here are the library's STABLE ABI facts (unchanged since ALSA 1.0, 2004): the opaque handle types, the
// snd_seq_event_t layout (28 bytes, checked below), the open / capability / type / event constants and the function signatures.
// Written for CPGE; no ALSA source is copied.  Everything sits in namespace AlsaSeqLite, so it never clashes with the real headers.
//
// Usage:
//     const AlsaSeqLite::Api& A = AlsaSeqLite::Get();       // loads once, thread-safe (a function-local static)
//     if (!A.ok) return;                                    // no libasound on this machine
//     AlsaSeqLite::Seq* seq = nullptr;
//     A.open(&seq, "default", AlsaSeqLite::kOpenInput, AlsaSeqLite::kNonBlock);
//
// See Docs/MidiInput-Example-Usage.md.
#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include <dlfcn.h>
#include <poll.h>
#include <type_traits>

namespace AlsaSeqLite
{
    // ---- opaque handles (only ever used through pointers) ----
    struct Seq;                     // snd_seq_t
    struct ClientInfo;              // snd_seq_client_info_t
    struct PortInfo;                // snd_seq_port_info_t

    // ---- the event, exactly as the library hands it out (snd_seq_event_t) ----
    struct Addr { unsigned char client, port; };                                                       // snd_seq_addr_t
    struct EvNote { unsigned char channel, note, velocity, offVelocity; unsigned int duration; };      // snd_seq_ev_note_t
    struct EvCtrl { unsigned char channel, unused[3]; unsigned int param; int value; };                // snd_seq_ev_ctrl_t
    struct Event
    {
        unsigned char type, flags, tag, queue;      // type: kEv* below
        unsigned int  time[2];                      // tick, or real time { seconds, nanoseconds } (not used: MidiInput stamps arrival itself)
        Addr          source, dest;                 // source = the port that sent it
        union { EvNote note; EvCtrl control; unsigned char raw8[12]; } data;
    };
    static_assert(sizeof(Event) == 28, "AlsaSeqLite::Event must match snd_seq_event_t (28 bytes)");

    // ---- constants ----
    constexpr int          kOpenInput         = 2;          // SND_SEQ_OPEN_INPUT
    constexpr int          kNonBlock          = 0x0001;     // SND_SEQ_NONBLOCK
    constexpr int          kClientSystem      = 0;          // SND_SEQ_CLIENT_SYSTEM
    constexpr unsigned int kCapRead           = 1u << 0;    // SND_SEQ_PORT_CAP_READ
    constexpr unsigned int kCapWrite          = 1u << 1;    // SND_SEQ_PORT_CAP_WRITE
    constexpr unsigned int kCapSubsRead       = 1u << 5;    // SND_SEQ_PORT_CAP_SUBS_READ
    constexpr unsigned int kCapSubsWrite      = 1u << 6;    // SND_SEQ_PORT_CAP_SUBS_WRITE
    constexpr unsigned int kCapNoExport       = 1u << 7;    // SND_SEQ_PORT_CAP_NO_EXPORT
    constexpr unsigned int kTypeMidiGeneric   = 1u << 1;    // SND_SEQ_PORT_TYPE_MIDI_GENERIC
    constexpr unsigned int kTypeApplication   = 1u << 20;   // SND_SEQ_PORT_TYPE_APPLICATION
    constexpr unsigned char kEvNoteOn         = 6;          // SND_SEQ_EVENT_NOTEON
    constexpr unsigned char kEvNoteOff        = 7;          // SND_SEQ_EVENT_NOTEOFF
    constexpr unsigned char kEvKeyPress       = 8;          // SND_SEQ_EVENT_KEYPRESS (polyphonic aftertouch)
    constexpr unsigned char kEvController     = 10;         // SND_SEQ_EVENT_CONTROLLER
    constexpr unsigned char kEvPgmChange      = 11;         // SND_SEQ_EVENT_PGMCHANGE
    constexpr unsigned char kEvChanPress      = 12;         // SND_SEQ_EVENT_CHANPRESS
    constexpr unsigned char kEvPitchBend      = 13;         // SND_SEQ_EVENT_PITCHBEND (value -8192 .. 8191)

    // ---- the functions, resolved from libasound.so.2 ----
    struct Api
    {
        bool  ok  = false;                          // every function below was found
        void* lib = nullptr;                        // the dlopen handle (kept for the life of the program)
        int          (*open)(Seq** seq, const char* name, int streams, int mode) = nullptr;
        int          (*close)(Seq* seq) = nullptr;
        int          (*setClientName)(Seq* seq, const char* name) = nullptr;
        int          (*createSimplePort)(Seq* seq, const char* name, unsigned int caps, unsigned int type) = nullptr;
        int          (*connectFrom)(Seq* seq, int myPort, int srcClient, int srcPort) = nullptr;
        int          (*disconnectFrom)(Seq* seq, int myPort, int srcClient, int srcPort) = nullptr;
        int          (*pollDescriptorsCount)(Seq* seq, short events) = nullptr;
        int          (*pollDescriptors)(Seq* seq, struct pollfd* fds, unsigned int space, short events) = nullptr;
        int          (*eventInput)(Seq* seq, Event** ev) = nullptr;              // returns -EAGAIN when drained (non-blocking), -ENOSPC on overrun
        int          (*clientInfoMalloc)(ClientInfo** info) = nullptr;
        void         (*clientInfoFree)(ClientInfo* info) = nullptr;
        void         (*clientInfoSetClient)(ClientInfo* info, int client) = nullptr;
        int          (*clientInfoGetClient)(const ClientInfo* info) = nullptr;
        const char*  (*clientInfoGetName)(ClientInfo* info) = nullptr;
        int          (*queryNextClient)(Seq* seq, ClientInfo* info) = nullptr;
        int          (*portInfoMalloc)(PortInfo** info) = nullptr;
        void         (*portInfoFree)(PortInfo* info) = nullptr;
        void         (*portInfoSetClient)(PortInfo* info, int client) = nullptr;
        void         (*portInfoSetPort)(PortInfo* info, int port) = nullptr;
        int          (*portInfoGetPort)(const PortInfo* info) = nullptr;
        unsigned int (*portInfoGetCapability)(const PortInfo* info) = nullptr;
        unsigned int (*portInfoGetType)(const PortInfo* info) = nullptr;
        const char*  (*portInfoGetName)(const PortInfo* info) = nullptr;
        int          (*queryNextPort)(Seq* seq, PortInfo* info) = nullptr;
    };

    // Loads libasound.so.2 (or the unversioned name) and resolves every function; ok stays false when anything is missing.
    inline Api Load()
    {
        Api a;
        a.lib = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
        if (!a.lib) a.lib = dlopen("libasound.so", RTLD_NOW | RTLD_LOCAL);
        if (!a.lib) return a;
        bool all = true;
        auto bind = [&](auto& fn, const char* name) { fn = reinterpret_cast<typename std::remove_reference<decltype(fn)>::type>(dlsym(a.lib, name)); all = all && fn != nullptr; };
        bind(a.open, "snd_seq_open");
        bind(a.close, "snd_seq_close");
        bind(a.setClientName, "snd_seq_set_client_name");
        bind(a.createSimplePort, "snd_seq_create_simple_port");
        bind(a.connectFrom, "snd_seq_connect_from");
        bind(a.disconnectFrom, "snd_seq_disconnect_from");
        bind(a.pollDescriptorsCount, "snd_seq_poll_descriptors_count");
        bind(a.pollDescriptors, "snd_seq_poll_descriptors");
        bind(a.eventInput, "snd_seq_event_input");
        bind(a.clientInfoMalloc, "snd_seq_client_info_malloc");
        bind(a.clientInfoFree, "snd_seq_client_info_free");
        bind(a.clientInfoSetClient, "snd_seq_client_info_set_client");
        bind(a.clientInfoGetClient, "snd_seq_client_info_get_client");
        bind(a.clientInfoGetName, "snd_seq_client_info_get_name");
        bind(a.queryNextClient, "snd_seq_query_next_client");
        bind(a.portInfoMalloc, "snd_seq_port_info_malloc");
        bind(a.portInfoFree, "snd_seq_port_info_free");
        bind(a.portInfoSetClient, "snd_seq_port_info_set_client");
        bind(a.portInfoSetPort, "snd_seq_port_info_set_port");
        bind(a.portInfoGetPort, "snd_seq_port_info_get_port");
        bind(a.portInfoGetCapability, "snd_seq_port_info_get_capability");
        bind(a.portInfoGetType, "snd_seq_port_info_get_type");
        bind(a.portInfoGetName, "snd_seq_port_info_get_name");
        bind(a.queryNextPort, "snd_seq_query_next_port");
        a.ok = all;
        return a;
    }
    // The loaded API: resolved on first use (C++11 guarantees the static is initialised once, even from several threads).
    inline const Api& Get() { static const Api api = Load(); return api; }
}

#endif
