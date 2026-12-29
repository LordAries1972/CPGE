// translate.cpp - see translate.h.  Stand-alone (C++17 standard library only), so it builds on every platform.
#include "translate.h"
#include "PUNPack.h"                       // the language files are PUNPack sealed archives: encrypted, checksummed, gzip inside
#include <iterator>
#include <sstream>
#include <fstream>
#include <thread>
extern PUNPack punPack;                    // the game's instance (main.cpp)
#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <winhttp.h>
    #pragma comment(lib, "winhttp.lib")
#endif

namespace
{
    // Every language Argos Translate offers from English.  One is listed to the player only when its .lang file exists.
    // The languages this release supports: the selector offers English plus these, and nothing else can be loaded or downloaded.
    // kLanguages below keeps every name (build_lang.py --list rewrites it); add a code here once its pack is complete.
    const char* const kSupported[] = { "de", "es", "fr", "it", "pt", "nl", "pl", "zh", "ja", "ko",
                                       "hi", "ar", "ru", "tr", "bn", "ur", "id", "vi", "fa", "mr" };
    bool Supported(const std::string& code)
    {
        for (const char* c : kSupported)
            if (code == c) return true;
        return false;
    }

    const Translator::Language kLanguages[] =
    {
        { "es", L"Espa\u00F1ol" },
        { "fr", L"Fran\u00E7ais" },
        { "de", L"Deutsch" },
        { "it", L"Italiano" },
        { "pt", L"Portugu\u00EAs" },
        { "nl", L"Nederlands" },
        { "zh", L"\u4E2D\u6587 (\u7B80\u4F53)" },
        { "zt", L"\u4E2D\u6587 (\u7E41\u9AD4)" },
        { "yue", L"\u7CB5\u8A9E" },
        { "ja", L"\u65E5\u672C\u8A9E" },
        { "ko", L"\uD55C\uAD6D\uC5B4" },
        { "ru", L"\u0420\u0443\u0441\u0441\u043A\u0438\u0439" },
        { "uk", L"\u0423\u043A\u0440\u0430\u0457\u043D\u0441\u044C\u043A\u0430" },
        { "be", L"\u0411\u0435\u043B\u0430\u0440\u0443\u0441\u043A\u0430\u044F" },
        { "pl", L"Polski" },
        { "cs", L"\u010Ce\u0161tina" },
        { "sk", L"Sloven\u010Dina" },
        { "sl", L"Sloven\u0161\u010Dina" },
        { "hr", L"Hrvatski" },
        { "bs", L"Bosanski" },
        { "sr", L"\u0421\u0440\u043F\u0441\u043A\u0438" },
        { "mk", L"\u041C\u0430\u043A\u0435\u0434\u043E\u043D\u0441\u043A\u0438" },
        { "bg", L"\u0411\u044A\u043B\u0433\u0430\u0440\u0441\u043A\u0438" },
        { "ro", L"Rom\u00E2n\u0103" },
        { "hu", L"Magyar" },
        { "el", L"\u0395\u03BB\u03BB\u03B7\u03BD\u03B9\u03BA\u03AC" },
        { "sq", L"Shqip" },
        { "sv", L"Svenska" },
        { "da", L"Dansk" },
        { "nb", L"Norsk" },
        { "is", L"\u00CDslenska" },
        { "fi", L"Suomi" },
        { "et", L"Eesti" },
        { "lv", L"Latvie\u0161u" },
        { "lt", L"Lietuvi\u0173" },
        { "ga", L"Gaeilge" },
        { "cy", L"Cymraeg" },
        { "mt", L"Malti" },
        { "lb", L"L\u00EBtzebuergesch" },
        { "ca", L"Catal\u00E0" },
        { "gl", L"Galego" },
        { "eu", L"Euskara" },
        { "hi", L"\u0939\u093F\u0928\u094D\u0926\u0940" },
        { "bn", L"\u09AC\u09BE\u0982\u09B2\u09BE" },
        { "ur", L"\u0627\u0631\u062F\u0648" },
        { "pa", L"\u0A2A\u0A70\u0A1C\u0A3E\u0A2C\u0A40" },
        { "gu", L"\u0A97\u0AC1\u0A9C\u0AB0\u0ABE\u0AA4\u0AC0" },
        { "mr", L"\u092E\u0930\u093E\u0920\u0940" },
        { "ta", L"\u0BA4\u0BAE\u0BBF\u0BB4\u0BCD" },
        { "te", L"\u0C24\u0C46\u0C32\u0C41\u0C17\u0C41" },
        { "kn", L"\u0C95\u0CA8\u0CCD\u0CA8\u0CA1" },
        { "ml", L"\u0D2E\u0D32\u0D2F\u0D3E\u0D33\u0D02" },
        { "or", L"\u0B13\u0B21\u0B3C\u0B3F\u0B06" },
        { "as", L"\u0985\u09B8\u09AE\u09C0\u09AF\u09BC\u09BE" },
        { "ne", L"\u0928\u0947\u092A\u093E\u0932\u0940" },
        { "si", L"\u0DC3\u0DD2\u0D82\u0DC4\u0DBD" },
        { "sa", L"\u0938\u0902\u0938\u094D\u0915\u0943\u0924\u092E\u094D" },
        { "mai", L"\u092E\u0948\u0925\u093F\u0932\u0940" },
        { "sd", L"\u0633\u0646\u068C\u064A" },
        { "ar", L"\u0627\u0644\u0639\u0631\u0628\u064A\u0629" },
        { "fa", L"\u0641\u0627\u0631\u0633\u06CC" },
        { "prs", L"\u062F\u0631\u06CC" },
        { "ps", L"\u067E\u069A\u062A\u0648" },
        { "he", L"\u05E2\u05D1\u05E8\u05D9\u05EA" },
        { "tr", L"T\u00FCrk\u00E7e" },
        { "ku", L"Kurd\u00EE" },
        { "ckb", L"\u06A9\u0648\u0631\u062F\u06CC" },
        { "hy", L"\u0540\u0561\u0575\u0565\u0580\u0565\u0576" },
        { "ka", L"\u10E5\u10D0\u10E0\u10D7\u10E3\u10DA\u10D8" },
        { "az", L"Az\u0259rbaycan" },
        { "kk", L"\u049A\u0430\u0437\u0430\u049B\u0448\u0430" },
        { "ky", L"\u041A\u044B\u0440\u0433\u044B\u0437\u0447\u0430" },
        { "uz", L"O\u02BBzbekcha" },
        { "tk", L"T\u00FCrkmen\u00E7e" },
        { "tg", L"\u0422\u043E\u04B7\u0438\u043A\u04E3" },
        { "ug", L"\u0626\u06C7\u064A\u063A\u06C7\u0631\u0686\u06D5" },
        { "mn", L"\u041C\u043E\u043D\u0433\u043E\u043B" },
        { "vi", L"Ti\u1EBFng Vi\u1EC7t" },
        { "th", L"\u0E44\u0E17\u0E22" },
        { "lo", L"\u0EA5\u0EB2\u0EA7" },
        { "km", L"\u1781\u17D2\u1798\u17C2\u179A" },
        { "my", L"\u1019\u103C\u1014\u103A\u1019\u102C" },
        { "id", L"Bahasa Indonesia" },
        { "ms", L"Bahasa Melayu" },
        { "tl", L"Tagalog" },
        { "jv", L"Basa Jawa" },
        { "su", L"Basa Sunda" },
        { "ceb", L"Cebuano" },
        { "bo", L"\u0F56\u0F7C\u0F51\u0F0B\u0F66\u0F90\u0F51" },
        { "dz", L"\u0F62\u0FAB\u0F7C\u0F44\u0F0B\u0F41" },
        { "sw", L"Kiswahili" },
        { "am", L"\u12A0\u121B\u122D\u129B" },
        { "ti", L"\u1275\u130D\u122D\u129B" },
        { "so", L"Soomaali" },
        { "ha", L"Hausa" },
        { "yo", L"Yor\u00F9b\u00E1" },
        { "ig", L"Igbo" },
        { "zu", L"isiZulu" },
        { "xh", L"isiXhosa" },
        { "af", L"Afrikaans" },
        { "rw", L"Kinyarwanda" },
        { "sn", L"chiShona" },
        { "mg", L"Malagasy" },
        { "om", L"Afaan Oromoo" },
        { "eo", L"Esperanto" },
        { "ht", L"Krey\u00F2l ayisyen" },
        { "mi", L"M\u0101ori" },
        { "sm", L"Gagana Samoa" },
        { "fj", L"Vosa Vakaviti" },
        { "tpi", L"Tok Pisin" },
    };
    bool Digit(wchar_t c) { return c >= L'0' && c <= L'9'; }

    // WHERE THE LANGUAGE FILES ARE PUBLISHED: <host><path><code>.lang over HTTPS.  The files must be publicly readable there.
    const wchar_t* const kLangHost = L"raw.githubusercontent.com";
    const wchar_t* const kLangPath = L"/LordAries1972/CPGE2026Vectors/main/Assets/Lang/";
    constexpr size_t kMaxLangBytes = 16u * 1024u * 1024u;                  // a larger reply is not a language file

#if defined(_WIN32)
    constexpr bool kCanDownload = true;
    // Fetches one file to `target` (written beside it first, then renamed, so a broken download is never loaded).
    bool Fetch(const std::wstring& path, const std::filesystem::path& target, std::atomic<size_t>& done, std::atomic<size_t>& total, const std::atomic<bool>& cancel)
    {
        bool ok = false;
        HINTERNET session = WinHttpOpen(L"CPGE-Language/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        HINTERNET connect = session ? WinHttpConnect(session, kLangHost, INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
        HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
        if (session) WinHttpSetTimeouts(session, 10000, 10000, 15000, 15000);
        std::filesystem::path part = target; part += L".part";
        if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr))
        {
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
            DWORD length = 0; size = sizeof(length);
            if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &length, &size, WINHTTP_NO_HEADER_INDEX)) total = length;
            std::ofstream out;
            if (status == 200) out.open(part, std::ios::binary | std::ios::trunc);
            std::vector<char> buffer(16384);
            size_t got = 0;
            while (out.is_open() && !cancel.load() && got <= kMaxLangBytes)
            {
                DWORD read = 0;
                if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) break;
                if (read == 0) { ok = got > 0; break; }                    // the whole file has arrived
                out.write(buffer.data(), static_cast<std::streamsize>(read));
                got += read; done = got;
            }
            if (out.is_open()) { out.close(); ok = ok && out.good(); }
        }
        if (request) WinHttpCloseHandle(request);
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
        std::error_code ec;
        if (ok) { std::filesystem::rename(part, target, ec); ok = !ec; }
        if (!ok) std::filesystem::remove(part, ec);
        return ok;
    }
#else
    constexpr bool kCanDownload = false;                                   // (not written yet for this platform: only files already present are offered)
    bool Fetch(const std::wstring&, const std::filesystem::path&, std::atomic<size_t>&, std::atomic<size_t>&, const std::atomic<bool>&) { return false; }
#endif
}

Translator& Translator::Get()
{
    static Translator instance;
    return instance;
}

void Translator::SetDirectory(const std::filesystem::path& langDir)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_dir = langDir;
}

std::vector<Translator::Language> Translator::Available() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<Language> list{ { "en", L"English" } };
    std::error_code ec;
    for (const Language& l : kLanguages)
        if (Supported(l.code) && (kCanDownload || std::filesystem::exists(m_dir / (std::string(l.code) + ".lpk"), ec))) list.push_back(l);
    return list;
}

std::string Translator::Code() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_code;
}

std::wstring Translator::FromUtf8(const std::string& s)
{
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const int extra = (c < 0x80) ? 0 : ((c >> 5) == 6) ? 1 : ((c >> 4) == 14) ? 2 : 3;
        unsigned v = (extra == 0) ? c : (c & (0x3F >> extra));
        for (int k = 1; k <= extra && i + k < s.size(); ++k) v = (v << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        out.push_back(v > 0xFFFF && sizeof(wchar_t) == 2 ? L'?' : static_cast<wchar_t>(v));
        i += static_cast<size_t>(extra) + 1;
    }
    return out;
}

bool Translator::IsInstalled(const std::string& code) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (code == "en") return true;
    if (!Supported(code)) return false;                                   // a saved language no longer offered falls back to English
    std::error_code ec;
    for (const Language& l : kLanguages)
        if (code == l.code) return std::filesystem::exists(m_dir / (code + ".lpk"), ec);
    return false;
}

std::wstring Translator::NameOf(const std::string& code)
{
    for (const Language& l : kLanguages)
        if (code == l.code) return l.name;
    return L"English";
}

bool Translator::LoadFile(const std::string& code)
{
    std::unordered_map<std::wstring, std::wstring> table;
    // UNPACK: <code>.lpk -> verify and decrypt -> gunzip -> "English<TAB>translation" lines.  A damaged or edited file gives no table (English).
    std::string plain;
    {
        std::ifstream file(m_dir / (code + ".lpk"), std::ios::binary);
        const std::vector<uint8_t> blob((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::vector<uint8_t> packed, text;
        if (blob.size() <= kMaxLangBytes && punPack.OpenArchive(blob, packed) && punPack.GzipDecompress(packed, text) && text.size() <= 4 * kMaxLangBytes)
            plain.assign(text.begin(), text.end());
    }
    std::istringstream in(plain);
    std::string row;
    while (std::getline(in, row))
    {
        if (!row.empty() && row.back() == '\r') row.pop_back();
        const size_t tab = row.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= row.size()) continue;
        table.emplace(FromUtf8(row.substr(0, tab)), FromUtf8(row.substr(tab + 1)));
    }
    // the old cache is kept (not destroyed) so that a reference another thread is still drawing from stays valid
    if (!m_cache.empty()) { m_old.push_back(std::make_unique<std::unordered_map<std::wstring, std::wstring>>(std::move(m_cache))); m_cache.clear(); }
    m_translated.clear();
    for (const auto& row : table) m_translated.emplace(row.second, true);
    m_table = std::move(table);
    m_active.store(!m_table.empty());
    m_generation.fetch_add(1);
    return !m_table.empty();
}

bool Translator::SetLanguage(const std::string& code)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_job) { m_job->cancel = true; m_job.reset(); }
    m_code = code;                                                          // (remembered even when it fails, so the caller does not retry every frame)
    bool known = code == "en";
    known = known || Supported(code);                                        // only supported codes reach a file name or a web address
    const bool loaded = LoadFile(known && code != "en" ? code : std::string("-"));
    if (code == "en") return true;
    if (!loaded && known && kCanDownload) StartDownload(code);
    return loaded;
}

void Translator::StartDownload(const std::string& code)
{
    std::error_code ec;
    std::filesystem::create_directories(m_dir, ec);
    auto job = std::make_shared<Job>();
    m_job = job;
    const std::wstring path = std::wstring(kLangPath) + std::wstring(code.begin(), code.end()) + L".lpk";
    const std::filesystem::path target = m_dir / (code + ".lpk");
    std::thread([job, path, target]() { job->result = Fetch(path, target, job->done, job->total, job->cancel) ? 1 : -1; }).detach();
}

Translator::Progress Translator::Status() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    Progress p;
    p.code = m_code;
    if (m_job)
    {
        p.state = m_job->result.load() < 0 ? Download::Failed : Download::Running;
        p.done = m_job->done.load(); p.total = m_job->total.load();
    }
    return p;
}

void Translator::Poll()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_job || m_job->result.load() != 1) return;
    if (LoadFile(m_code)) { m_job.reset(); return; }
    std::error_code ec;
    std::filesystem::remove(m_dir / (m_code + ".lpk"), ec);                  // not a language file: do not keep it
    m_job->result = -1;
}

void Translator::CancelDownload()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_job) { m_job->cancel = true; m_job.reset(); }
    m_code = "en";
}

std::wstring Translator::Part(const std::wstring& english, int depth) const
{
    // leading / trailing spaces are layout: kept as they are, not part of the key
    const size_t a = english.find_first_not_of(L' ');
    if (a == std::wstring::npos) return english;
    const size_t b = english.find_last_not_of(L' ') + 1;
    std::wstring key;
    std::vector<std::wstring> numbers;
    for (size_t i = a; i < b;)
    {
        if (!Digit(english[i])) { key.push_back(english[i++]); continue; }
        size_t j = i; while (j < b && Digit(english[j])) ++j;
        numbers.push_back(english.substr(i, j - i)); key.push_back(L'#'); i = j;
    }
    // a literal '#' in the text would shift the numbers: leave such a string in English
    if (english.find(L'#') != std::wstring::npos) return english;
    const auto it = m_table.find(key);
    if (it == m_table.end())
    {   // a line put together while the game runs ("SCORE 10  -  LIVES 3", "LEVEL 2: THE CAVES"): translate its parts
        if (depth < 3)
            for (const wchar_t* sep : { L"  ", L" - ", L": " })
            {
                const size_t at = english.find(sep, a);
                const size_t len = std::char_traits<wchar_t>::length(sep);
                if (at == std::wstring::npos || at <= a || at + len >= b) continue;
                return Part(english.substr(0, at), depth + 1) + sep + Part(english.substr(at + len), depth + 1);
            }
        return english;
    }
    std::wstring out = english.substr(0, a);
    size_t n = 0;
    for (const wchar_t c : it->second)
        if (c == L'#' && n < numbers.size()) out += numbers[n++]; else out.push_back(c);
    out += english.substr(b);
    return out;
}

std::wstring Translator::Lookup(const std::wstring& english) const { return Part(english, 0); }

void Translator::NoteMissing(const std::wstring& english)
{
    std::wstring key;
    bool letters = false, digits = false;
    for (const wchar_t ch : english)
    {
        if (Digit(ch)) { if (!digits) key.push_back(L'#'); digits = true; continue; }
        digits = false;
        if (ch == L'\t' || ch == L'\n' || ch == L'\r') return;
        letters = letters || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
        key.push_back(ch);
    }
    const size_t a = key.find_first_not_of(L' ');
    if (!letters || a == std::wstring::npos || m_missing.size() >= 20000) return;
    key = key.substr(a, key.find_last_not_of(L' ') + 1 - a);
    if (!m_missing.emplace(key, true).second) return;   // (first: the search below runs once per new line, not once a frame)
    // drawn a second time by a lower routine: it is a translation, or a piece of one (a wrapped or clipped line)
    if (m_translated.count(key)) return;
    if (key.size() > 12)
        for (const auto& row : m_translated)
            if (row.first.find(key) != std::wstring::npos) return;
    std::string utf8;                                                       // (the game's text is all in the basic plane)
    for (const wchar_t ch : key)
    {
        const unsigned v = static_cast<unsigned>(ch);
        if (v < 0x80) utf8.push_back(static_cast<char>(v));
        else if (v < 0x800) { utf8.push_back(static_cast<char>(0xC0 | (v >> 6))); utf8.push_back(static_cast<char>(0x80 | (v & 0x3F))); }
        else { utf8.push_back(static_cast<char>(0xE0 | ((v >> 12) & 0x0F))); utf8.push_back(static_cast<char>(0x80 | ((v >> 6) & 0x3F))); utf8.push_back(static_cast<char>(0x80 | (v & 0x3F))); }
    }
    std::ofstream out(m_dir / "missing.txt", std::ios::binary | std::ios::app);
    out << utf8 << '\n';
}

const std::wstring& Translator::Tr(const std::wstring& english)
{
    if (!Active() || english.empty()) return english;
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_cache.find(english);
    if (it != m_cache.end()) return it->second;
    // scores and clocks make endless new strings: retire a very large cache instead of letting it grow for ever
    if (m_cache.size() >= 20000)
    {
        if (m_old.size() >= 4) m_old.erase(m_old.begin());
        m_old.push_back(std::make_unique<std::unordered_map<std::wstring, std::wstring>>(std::move(m_cache)));
        m_cache.clear();
    }
    const std::wstring& out = m_cache.emplace(english, Lookup(english)).first->second;
    if (out == english) NoteMissing(english);                               // (once per string: the next time it comes from the cache)
    return out;
}
