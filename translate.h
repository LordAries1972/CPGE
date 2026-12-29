#pragma once
// ====================================================================================================================================
//  translate.h / translate.cpp - the game's translation system.  See docs/translate-usage-example.md.
//
//  English is the source language.  A language file Assets/Lang/<code>.lang (UTF-8, one "English<TAB>Translation" per line) is made
//  ahead of time by Tools/Translate/build_lang.py with the free, offline Argos Translate engine - nothing is sent anywhere while the
//  game runs.  Code that draws text asks Tr(english); a string with no translation comes back unchanged.
//
//  NUMBERS: every run of digits is looked up as '#', so "SCORE 1500" uses the entry "SCORE #" and keeps its own number.
//  PERFORMANCE: English costs one atomic read.  Another language costs one hash lookup per draw; each result is cached.
//  THREADS: all members may be called from any thread.
// ====================================================================================================================================
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

class Translator
{
public:
    struct Language { const char* code; const wchar_t* name; };            // name = what the language calls itself

    // A language that is not on this machine is DOWNLOADED when it is chosen (the release ships none).  The screen draws from Status().
    enum class Download { Idle, Running, Failed };
    struct Progress { Download state = Download::Idle; size_t done = 0, total = 0; std::string code; };
    Progress Status() const;
    void Poll();                                                           // once per frame: loads a finished download
    bool IsInstalled(const std::string& code) const;                       // English, or its .lpk file is on this machine
    void CancelDownload();                                                 // stops it (or clears a failure) and returns to English
    static std::wstring NameOf(const std::string& code);

    static Translator& Get();

    void SetDirectory(const std::filesystem::path& langDir);                // where the .lang files are (Assets/Lang)
    // English plus every supported language whose file is present: the drop-down list.
    std::vector<Language> Available() const;
    // Loads <code>.lang.  "en", an unknown code or a missing file gives English and returns false for the last two.
    bool SetLanguage(const std::string& code);
    std::string Code() const;
    bool Active() const { return m_active.load(std::memory_order_relaxed); }
    // Counts up at every language change, so that screens which keep prepared text know to rebuild it.
    unsigned Generation() const { return m_generation.load(std::memory_order_relaxed); }

    // The translation of `english`, or `english` itself.  The reference stays valid until the next language change.
    const std::wstring& Tr(const std::wstring& english);
    std::wstring Tr(const wchar_t* english) { return Tr(std::wstring(english ? english : L"")); }
    // For drawing helpers that take a plain pointer: the translation, or `english` itself; valid as long as Tr's reference.
    const wchar_t* TrC(const wchar_t* english)
    {
        if (!Active() || !english) return english;
        const std::wstring source(english);
        const std::wstring& out = Tr(source);
        return (&out == &source) ? english : out.c_str();
    }

private:
    Translator() = default;
    static std::wstring FromUtf8(const std::string& s);
    std::wstring Lookup(const std::wstring& english) const;                 // (m_mutex held)

    struct Job { std::atomic<size_t> done{ 0 }, total{ 0 }; std::atomic<int> result{ 0 }; std::atomic<bool> cancel{ false }; };   // result: 0 running, 1 saved, -1 failed
    bool LoadFile(const std::string& code);                                 // (m_mutex held)
    void StartDownload(const std::string& code);                            // (m_mutex held)
    std::shared_ptr<Job> m_job;                                             // shared with the download thread, which may outlive a cancel
    std::wstring Part(const std::wstring& english, int depth) const;        // (m_mutex held)

    // Lines a loaded language could not translate are appended (digits as '#', once each) to Assets/Lang/missing.txt, which
    // Tools/Translate/build_lang.py translates on its next run.  Play the game in another language to find what is left.
    void NoteMissing(const std::wstring& english);                          // (m_mutex held)
    std::unordered_map<std::wstring, bool> m_missing;
    std::unordered_map<std::wstring, bool> m_translated;                    // the loaded translations: text that is already translated is not "missing"

    mutable std::mutex m_mutex;
    std::filesystem::path m_dir;
    std::string m_code = "en";
    std::atomic<bool> m_active{ false };
    std::atomic<unsigned> m_generation{ 0 };
    std::unordered_map<std::wstring, std::wstring> m_table;                 // English (digits as '#') -> translation
    std::unordered_map<std::wstring, std::wstring> m_cache;                 // exact English string -> result
    std::vector<std::unique_ptr<std::unordered_map<std::wstring, std::wstring>>> m_old;   // earlier caches: references handed out stay valid
};
