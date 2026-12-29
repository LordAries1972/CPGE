#pragma once
// ================================================================================================
//  SecureSave.h - every GAME SAVE is written encrypted and checksummed, and verified when it is read back.
//
//  The cipher and checksum are PUNPack's (PunStatic::StreamCipher / Crc32), in the layout of PUNPack::SealArchive:
//      "PUNA" | CRC32 of the payload | payload size | key length | random key | encrypted payload
//  The instance-free PunStatic forms are used so that a save made while the program is closing (a destructor) never depends
//  on the punPack object still being alive.  Inside the encrypted payload a second checksum is SALTED with a value built into
//  the program, so re-sealing an edited file with the key it carries is not enough:
//      "GSV1" | CRC32(salt + data + salt) | data
//  A file that is not in this form, or fails either check, is treated as NO SAVE (that is also what resets the old plain saves).
//  This stops casual reading and editing.  It is not proof against someone who takes the program apart.
// ================================================================================================
#include "PUNPack.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace SecureSave
{
    inline void Put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>(x >> (8 * i))); }
    inline uint32_t Get32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }
    inline uint32_t SaltedCrc(const void* data, size_t size)
    {
        static const char kSalt[] = "CPGE-GameSave-Integrity-2026";
        std::vector<uint8_t> b(kSalt, kSalt + sizeof(kSalt) - 1);
        const uint8_t* p = static_cast<const uint8_t*>(data);
        b.insert(b.end(), p, p + size);
        b.insert(b.end(), kSalt, kSalt + sizeof(kSalt) - 1);
        return PunStatic::Crc32(b.data(), b.size());
    }
    inline std::vector<uint8_t> Seal(const std::string& data)
    {
        std::vector<uint8_t> body = { 'G', 'S', 'V', '1' };
        Put32(body, SaltedCrc(data.data(), data.size()));
        body.insert(body.end(), data.begin(), data.end());
        std::random_device rd; std::vector<uint8_t> key(32);
        for (uint8_t& k : key) k = static_cast<uint8_t>(rd() & 0xFFu);          // a fresh key every save
        std::vector<uint8_t> blob = { 'P', 'U', 'N', 'A' };
        Put32(blob, PunStatic::Crc32(body.data(), body.size())); Put32(blob, static_cast<uint32_t>(body.size())); Put32(blob, static_cast<uint32_t>(key.size()));
        blob.insert(blob.end(), key.begin(), key.end());
        PunStatic::StreamCipher(body, key);
        blob.insert(blob.end(), body.begin(), body.end());
        return blob;
    }
    inline bool Open(const std::vector<uint8_t>& blob, std::string& data)
    {
        data.clear();
        if (blob.size() < 16 || std::memcmp(blob.data(), "PUNA", 4) != 0) return false;
        const uint32_t crc = Get32(&blob[4]), size = Get32(&blob[8]), keyLen = Get32(&blob[12]);
        if (keyLen == 0 || keyLen > 4096 || 16 + static_cast<size_t>(keyLen) + size != blob.size()) return false;        // exact layout
        const std::vector<uint8_t> key(blob.begin() + 16, blob.begin() + 16 + keyLen);
        std::vector<uint8_t> body(blob.begin() + 16 + keyLen, blob.end());
        PunStatic::StreamCipher(body, key);
        if (body.size() < 8 || PunStatic::Crc32(body.data(), body.size()) != crc || std::memcmp(body.data(), "GSV1", 4) != 0) return false;
        if (SaltedCrc(body.data() + 8, body.size() - 8) != Get32(&body[4])) return false;
        data.assign(body.begin() + 8, body.end());
        return true;
    }
    // Seals and writes atomically: a crash part way through leaves the previous save as it was.
    inline bool Write(const std::filesystem::path& file, const std::string& data)
    {
        const std::vector<uint8_t> blob = Seal(data);
        std::filesystem::path tmp = file; tmp += L".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc); if (!out) return false;
            out.write(reinterpret_cast<const char*>(blob.data()), static_cast<std::streamsize>(blob.size()));
            out.flush(); if (!out.good()) return false;
        }
        std::error_code ec; std::filesystem::rename(tmp, file, ec);
        if (ec) { std::filesystem::remove(tmp, ec); return false; }
        return true;
    }
    inline bool Read(const std::filesystem::path& file, std::string& data)
    {
        std::ifstream in(file, std::ios::binary); if (!in) { data.clear(); return false; }
        const std::vector<uint8_t> blob((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return Open(blob, data);
    }

    // ---- for the binary savers that use FILE*: a scratch file (deleted on close) holds the plain form while it is built or read ----
    inline std::FILE* Scratch(const std::filesystem::path& beside)
    {
    #if defined(_WIN32)
        static unsigned n = 0;
        std::filesystem::path p = beside; p += L".scratch" + std::to_wstring(++n);
        std::FILE* f = nullptr;
        return (_wfopen_s(&f, p.c_str(), L"w+bTD") == 0) ? f : nullptr;          // T: short lived, D: deleted when closed
    #else
        (void)beside; return std::tmpfile();
    #endif
    }
    inline std::FILE* BeginWrite(const std::filesystem::path& file) { return Scratch(file); }
    // Seals what was written to the scratch file into `file` (only when `ok`), and closes the scratch.
    inline bool Commit(std::FILE* f, const std::filesystem::path& file, bool ok)
    {
        if (!f) return false;
        std::string data;
        if (ok && std::fflush(f) == 0 && std::fseek(f, 0, SEEK_END) == 0)
        {
            const long size = std::ftell(f);
            if (size > 0 && std::fseek(f, 0, SEEK_SET) == 0) { data.resize(static_cast<size_t>(size)); ok = std::fread(&data[0], 1, data.size(), f) == data.size(); }
            else ok = false;
        }
        else ok = false;
        std::fclose(f);
        return ok && Write(file, data);
    }
    // The verified plain contents of a save as a readable FILE*, or nullptr when there is none (or it has been altered).
    inline std::FILE* OpenRead(const std::filesystem::path& file)
    {
        std::string data;
        if (!Read(file, data)) return nullptr;
        std::FILE* f = Scratch(file); if (!f) return nullptr;
        if (std::fwrite(data.data(), 1, data.size(), f) != data.size() || std::fseek(f, 0, SEEK_SET) != 0) { std::fclose(f); return nullptr; }
        return f;
    }
}
