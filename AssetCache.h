#pragma once
// ================================================================================================
//  AssetCache - a PUNPack-compressed, encrypted, checksummed disk cache for DECODED assets (so a repeat run skips the decode).
//
//  Used today by the DX11 2D image loader: a PNG is decoded once to premultiplied BGRA pixels and the pixels are stored under Assets/Cache;
//  the next run reads them back instead of decoding the PNG.  Everything else about an entry is checked before it is trusted:
//    1. the cache file's magic / format / PUNPack version, and the SOURCE file's size and last-write time (edit the PNG and the cache is stale);
//    2. a CRC32 over the whole cache file (catches truncation and bit rot before any decompression is attempted);
//    3. PUNPack::UnpackBuffer, which decrypts and verifies BOTH its own checksums (compressed data and original data);
//    4. the caller's expected payload size (width * height * 4 + header).
//  Any failure returns false and the caller decodes the original file as normal, then calls Store again - the cache can never make a load fail.
//
//  Cost: Load = one file read + decrypt + LZ77 expand + two CRC passes (a few ms for a 3.5 MB picture).  Store compresses with PUNPack's LZ77,
//  whose match search is slow, so Store runs on ONE background worker (never the loading screen's thread) and is skipped while that worker is busy;
//  the entry is simply written on a later run.  Flush() joins the worker (call at shut-down).
// ================================================================================================
#include "LoadTrack.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#include <atomic>
#include "PUNPack.h"

extern PUNPack punPack;                                   // the game's shared instance (main.cpp), initialised at start-up

namespace AssetCache
{
    constexpr uint32_t kMagic = 0x43414347u;              // 'CACG'
    constexpr uint32_t kFormat = 1;                       // bump when the layout below changes: old files are then ignored
    constexpr size_t kMaxBytes = 16u * 1024u * 1024u;     // never cache anything bigger than this (keeps the worker's compress time bounded)

    // Cache file for `src`: Assets/Cache/<tag>_<FNV-1a of the full source path>.pcache.
    inline std::filesystem::path FileFor(const std::wstring& src, const char* tag)
    {
        uint64_t h = 1469598103934665603ull;
        for (wchar_t c : src) { h ^= static_cast<uint64_t>(c); h *= 1099511628211ull; }
        char name[64]; std::snprintf(name, sizeof(name), "%s_%016llx.pcache", tag, static_cast<unsigned long long>(h));
        return AssetsDir / L"Cache" / std::filesystem::path(name);
    }
    // The source file's identity: size and last-write time.  False when the file cannot be inspected (then nothing is cached).
    inline bool Stamp(const std::wstring& src, uint64_t& size, int64_t& mtime)
    {
        std::error_code ec;
        const auto sz = std::filesystem::file_size(src, ec); if (ec) return false;
        const auto tm = std::filesystem::last_write_time(src, ec); if (ec) return false;
        size = static_cast<uint64_t>(sz); mtime = static_cast<int64_t>(tm.time_since_epoch().count());
        return true;
    }
    template <typename T> inline void Put(std::vector<uint8_t>& v, const T& x) { const uint8_t* p = reinterpret_cast<const uint8_t*>(&x); v.insert(v.end(), p, p + sizeof(T)); }
    template <typename T> inline bool Get(const std::vector<uint8_t>& v, size_t& at, T& x)
    {
        if (at + sizeof(T) > v.size()) return false;
        std::memcpy(&x, v.data() + at, sizeof(T)); at += sizeof(T); return true;
    }

    // Read a verified payload for `src`.  `expectBytes` is the exact payload size the caller needs (0 = any).  True only if every check passed.
    inline bool Load(const std::wstring& src, const char* tag, size_t expectBytes, std::vector<uint8_t>& payload)
    {
        if (!punPack.IsInitialized()) return false;
        uint64_t sSize = 0; int64_t sTime = 0;
        if (!Stamp(src, sSize, sTime)) return false;
        std::ifstream f(FileFor(src, tag), std::ios::binary | std::ios::ate);
        if (!f.is_open()) return false;
        const std::streamoff len = f.tellg();
        if (len < 64 || static_cast<size_t>(len) > kMaxBytes + 4096) return false;
        std::vector<uint8_t> file(static_cast<size_t>(len));
        f.seekg(0); if (!f.read(reinterpret_cast<char*>(file.data()), len)) return false;
        LoadTrack::Note(LoadTrack::kCache, std::wstring());   // loading-screen stage (no name is kept)
        // (2) whole-file CRC: the last 4 bytes hold the CRC32 of everything before them.
        uint32_t stored = 0; std::memcpy(&stored, file.data() + file.size() - 4, 4);
        if (punPack.CalculateChecksum(file.data(), file.size() - 4) != stored) return false;
        // (1) header: format, PUNPack version and the source stamp.
        size_t at = 0; uint32_t magic = 0, fmt = 0, ver = 0; uint64_t cSize = 0; int64_t cTime = 0;
        if (!Get(file, at, magic) || !Get(file, at, fmt) || !Get(file, at, ver) || !Get(file, at, cSize) || !Get(file, at, cTime)) return false;
        if (magic != kMagic || fmt != kFormat || ver != PUNPACK_VERSION || cSize != sSize || cTime != sTime) return false;
        // The PackResult, field by field.
        PackResult pr; uint8_t comp = 0, enc = 0; uint64_t orig = 0, packed = 0, stamp = 0; uint32_t keyLen = 0;
        if (!Get(file, at, comp) || !Get(file, at, enc) || !Get(file, at, orig) || !Get(file, at, packed) || !Get(file, at, pr.checksum) ||
            !Get(file, at, pr.compressedChecksum) || !Get(file, at, stamp) || !Get(file, at, keyLen)) return false;
        if (comp > static_cast<uint8_t>(CompressionType::HYBRID) || keyLen > 4096 || orig == 0 || orig > kMaxBytes || packed == 0 || packed > kMaxBytes + 4096) return false;
        if (at + keyLen + packed + 4 != file.size()) return false;                       // exact layout: no slack, no truncation
        pr.compressionType = static_cast<CompressionType>(comp); pr.isEncrypted = false;     // the stream cipher below is undone here, so UnpackBuffer sees plain compressed data
        pr.originalSize = static_cast<size_t>(orig); pr.compressedSize = static_cast<size_t>(packed);
        pr.timestamp = stamp;
        pr.decipherKey.assign(file.begin() + at, file.begin() + at + keyLen); at += keyLen;
        pr.compressedData.assign(file.begin() + at, file.begin() + at + static_cast<size_t>(packed));
        if (enc != 0) LoadTrack::Note(LoadTrack::kDecrypt, std::wstring());
        if (enc != 0) punPack.StreamCipher(pr.compressedData, pr.decipherKey);               // decrypt (ChaCha20-style stream cipher, per-entry random key)
        pr.decipherKey.clear();
        pr.totalPacketSize = pr.compressedSize + keyLen;
        // (3) decompress; PUNPack verifies the compressed AND the original CRC32 itself (computed over the plain data, so a wrong key or a flipped bit fails here).
        UnpackResult ur = punPack.UnpackBuffer(pr);
        if (!ur.success || ur.data.size() != pr.originalSize) return false;
        if (expectBytes != 0 && ur.data.size() != expectBytes) return false;             // (4)
        payload = std::move(ur.data);
        return true;
    }

    // One background worker; a Store while it is busy is skipped (the entry is written on a later run).
    struct Worker { std::thread t; std::atomic<bool> busy{ false }; ~Worker() { if (t.joinable()) t.join(); } };
    inline Worker& TheWorker() { static Worker w; return w; }
    inline void Flush() { Worker& w = TheWorker(); if (w.t.joinable()) w.t.join(); }       // join at shut-down

    // Write `payload` as the cache entry for `src` (copies the bytes, returns at once).
    inline void Store(const std::wstring& src, const char* tag, const void* data, size_t bytes)
    {
        if (!punPack.IsInitialized() || !data || bytes == 0 || bytes > kMaxBytes) return;
        Worker& w = TheWorker();
        if (w.busy.load()) return;
        uint64_t sSize = 0; int64_t sTime = 0;
        if (!Stamp(src, sSize, sTime)) return;
        if (w.t.joinable()) w.t.join();                                                  // the previous job has finished (busy is false)
        w.busy.store(true);
        std::vector<uint8_t> copy(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + bytes);
        const std::filesystem::path out = FileFor(src, tag);
        w.t = std::thread([copy = std::move(copy), out, sSize, sTime]()
        {
            PackResult pr = punPack.PackBuffer(copy, CompressionType::LZ77, false);      // compress (+ both CRC32s); encrypted below with the stream cipher
            if (pr.IsValid() && pr.compressedSize == pr.compressedData.size())
            {
                const std::vector<uint8_t> key = punPack.GenerateDecipherKey();            // fresh random key for this entry
                punPack.StreamCipher(pr.compressedData, key);
                pr.decipherKey = key; pr.isEncrypted = true;
                std::vector<uint8_t> file; file.reserve(pr.compressedData.size() + pr.decipherKey.size() + 96);
                Put(file, kMagic); Put(file, kFormat); Put(file, static_cast<uint32_t>(PUNPACK_VERSION)); Put(file, sSize); Put(file, sTime);
                Put(file, static_cast<uint8_t>(pr.compressionType)); Put(file, static_cast<uint8_t>(pr.isEncrypted ? 1 : 0));
                Put(file, static_cast<uint64_t>(pr.originalSize)); Put(file, static_cast<uint64_t>(pr.compressedSize));
                Put(file, pr.checksum); Put(file, pr.compressedChecksum); Put(file, static_cast<uint64_t>(pr.timestamp));
                Put(file, static_cast<uint32_t>(pr.decipherKey.size()));
                file.insert(file.end(), pr.decipherKey.begin(), pr.decipherKey.end());
                file.insert(file.end(), pr.compressedData.begin(), pr.compressedData.end());
                Put(file, punPack.CalculateChecksum(file.data(), file.size()));          // trailing whole-file CRC32
                std::error_code ec; std::filesystem::create_directories(out.parent_path(), ec);
                const std::filesystem::path tmp = out.wstring() + L".tmp";                 // write aside, then rename: a crash never leaves a half file
                { std::ofstream o(tmp, std::ios::binary | std::ios::trunc); o.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size())); }
                std::filesystem::rename(tmp, out, ec);
            }
            TheWorker().busy.store(false);
        });
    }
}
