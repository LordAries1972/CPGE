#pragma once
// ================================================================================================
//  LoadTrack - one tiny, thread-safe registry of everything the engine brings into memory, for the loading screen.
//  Loaders call LoadTrack::Note(kind, name) when they START a file (any thread); the loading screen reads Count / Current / Active.
//  Cost: one relaxed atomic add plus a short lock to copy the name - once per FILE loaded, never per frame, so it is free in play.
//  The sound-effect bank keeps its own exact done/total (SoundManager::BankLoadedCount / BankLoadTotal); this registry covers the rest.
// ================================================================================================
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>

namespace LoadTrack
{
    enum Kind { kImage2D = 0, kTexture3D, kModel, kScene, kMusic, kCache, kDecrypt, kKindCount };

    struct State
    {
        std::atomic<int> count{ 0 };                       // files started so far
        std::atomic<long long> lastTick{ 0 };              // steady-clock ticks (ms) of the latest Note: "is something loading right now?"
        std::mutex mx; std::wstring name;                  // the file named by the latest Note
    };
    inline State& Of(int kind) { static State s[kKindCount]; return s[(kind < 0 || kind >= kKindCount) ? 0 : kind]; }
    inline long long NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    // A loader starts file `name` (a path: only the bare file name is kept).
    inline void Note(int kind, const std::wstring& name)
    {
        State& s = Of(kind);
        const size_t slash = name.find_last_of(L"/\\");
        { std::lock_guard<std::mutex> lk(s.mx); s.name = (slash == std::wstring::npos) ? name : name.substr(slash + 1); }
        s.count.fetch_add(1, std::memory_order_relaxed);
        s.lastTick.store(NowMs(), std::memory_order_relaxed);
    }
    // Narrow paths (OBJ loaders): the file name is plain ASCII in practice, so widen it byte for byte.
    inline void Note(int kind, const std::string& name) { Note(kind, std::wstring(name.begin(), name.end())); }

    inline int Count(int kind) { return Of(kind).count.load(std::memory_order_relaxed); }
    inline std::wstring Current(int kind) { State& s = Of(kind); std::lock_guard<std::mutex> lk(s.mx); return s.name; }
    // True when a file of this kind started within the last `ms` milliseconds (the loader is still busy with it or just finished).
    inline bool Active(int kind, int ms = 400) { return NowMs() - Of(kind).lastTick.load(std::memory_order_relaxed) < ms && Count(kind) > 0; }

    // The KIND of work in progress, for the line under a loading bar.  Never a file name or a count, so nothing about the program's
    // contents is shown.  `idle` is returned when none of the registered loaders is busy.
    inline const wchar_t* StageLabel(const wchar_t* idle)
    {
        static const struct { int kind; const wchar_t* text; } kStage[] = {
            { kDecrypt, L"DECRYPTING DATA" }, { kCache, L"RETRIEVING CACHED DATA" }, { kModel, L"LOADING 3D MODELS" }, { kScene, L"LOADING SCENES" },
            { kTexture3D, L"LOADING TEXTURES" }, { kImage2D, L"LOADING GRAPHICS" }, { kMusic, L"LOADING MUSIC" } };
        for (const auto& s : kStage) if (Active(s.kind)) return s.text;
        return idle;
    }
}
