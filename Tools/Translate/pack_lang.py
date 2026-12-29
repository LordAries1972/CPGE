#!/usr/bin/env python3
"""Packs and encrypts language files: Assets/Lang/<code>.lang  ->  Assets/Lang/<code>.lpk  (the file the game loads and ships).

.lpk = PUNPack::SealArchive( gzip(text) ): "PUNA" | CRC32 | size | key length | key | ciphertext, with PUNPack's stream cipher.
    python Tools/Translate/pack_lang.py            (all)     or     python Tools/Translate/pack_lang.py de fr
"""
import glob, gzip, hashlib, os, struct, sys, zlib

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "Tools"))
from SealCredits import stream_cipher  # noqa: E402


def pack(code):
    folder = os.path.join(ROOT, "Assets", "Lang")
    with open(os.path.join(folder, code + ".lang"), "rb") as f:
        body = gzip.compress(f.read(), 9, mtime=0)
    key = hashlib.sha256(b"CPGE-language" + body).digest()
    blob = b"PUNA" + struct.pack("<3I", zlib.crc32(body) & 0xFFFFFFFF, len(body), len(key)) + key + stream_cipher(body, key)
    path = os.path.join(folder, code + ".lpk")
    with open(path + ".tmp", "wb") as f:
        f.write(blob)
    os.replace(path + ".tmp", path)
    return len(blob)


if __name__ == "__main__":
    codes = sys.argv[1:] or [os.path.basename(p)[:-5] for p in glob.glob(os.path.join(ROOT, "Assets", "Lang", "*.lang"))]
    for c in codes:
        print(c, pack(c), "bytes")
