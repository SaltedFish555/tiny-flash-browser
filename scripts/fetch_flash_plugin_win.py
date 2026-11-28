#!/usr/bin/env python3
"""
Fetches the official no-timebomb Adobe Flash Player 32.0.0.371 Windows 64-bit NPAPI plugin
(NPSWF64_32_0_0_371.dll) from the Internet Archive via HTTP Range (~21 MB instead of 400 MB)
and extracts it cleanly into the repository root without installing to Windows system folders.
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.request
import zlib

ARCHIVE_URL = "https://archive.org/download/fp_32.0.0.371_archive/fp_32.0.0.371_archive.zip"
TARGET_ENTRY = "32_0_r0_371/flashplayer32_0r0_371_win.msi"
ROOT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DLL = os.path.join(ROOT_DIR, "NPSWF64_32_0_0_371.dll")


def fetch_range(url, start, end):
    req = urllib.request.Request(url, headers={"Range": f"bytes={start}-{end}", "User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(req, timeout=90) as resp:
        return resp.read()


def download_msi(dest_msi):
    head = urllib.request.Request(ARCHIVE_URL, method="HEAD", headers={"User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(head, timeout=20) as r:
        final_url = r.geturl()
        total_size = int(r.headers["Content-Length"])

    tail_start = max(0, total_size - 65557)
    tail = fetch_range(final_url, tail_start, total_size - 1)
    eocd = tail.rfind(b"PK\x05\x06")
    if eocd == -1:
        raise RuntimeError("ZIP EOCD not found")
    cd_size, cd_offset = struct.unpack_from("<II", tail, eocd + 12)
    cd = fetch_range(final_url, cd_offset, cd_offset + cd_size - 1)

    pos = 0
    match = None
    while pos < len(cd):
        comp_method, _, _, crc, comp_size, _, name_len, extra_len, comment_len = struct.unpack_from("<HHHIIIHHH", cd, pos + 10)
        local_offset = struct.unpack_from("<I", cd, pos + 42)[0]
        name = cd[pos + 46:pos + 46 + name_len].decode("utf-8", errors="replace")
        if name == TARGET_ENTRY:
            match = (comp_method, comp_size, local_offset, crc)
            break
        pos += 46 + name_len + extra_len + comment_len

    if not match:
        raise RuntimeError(f"Entry not found in archive: {TARGET_ENTRY}")

    comp_method, comp_size, local_offset, expected_crc = match
    lh = fetch_range(final_url, local_offset, local_offset + 29)
    lh_name_len, lh_extra_len = struct.unpack_from("<HH", lh, 26)
    data_start = local_offset + 30 + lh_name_len + lh_extra_len

    print(f"Downloading {TARGET_ENTRY} ({comp_size / (1024 * 1024):.2f} MB)...")
    raw = fetch_range(final_url, data_start, data_start + comp_size - 1)
    content = raw if comp_method == 0 else zlib.decompress(raw, -15)
    if (zlib.crc32(content) & 0xFFFFFFFF) != expected_crc:
        raise RuntimeError("CRC32 verification failed")
    with open(dest_msi, "wb") as f:
        f.write(content)
    print("Download complete and CRC32 verified.")


def find_extracted_dll(root):
    for dirpath, _, filenames in os.walk(root):
        for fn in filenames:
            if fn.upper().startswith("NPSWF64") and fn.lower().endswith(".dll"):
                return os.path.join(dirpath, fn)
    return None


def main():
    if os.path.isfile(OUT_DLL):
        print(f"Already exists: {OUT_DLL}")
        return

    tmp = tempfile.mkdtemp(prefix="tfb_win_dl_")
    msi = os.path.join(tmp, "flash371.msi")
    ext = os.path.join(tmp, "extracted")
    os.makedirs(ext, exist_ok=True)

    try:
        download_msi(msi)
        if sys.platform == "win32":
            subprocess.run(["msiexec", "/a", msi, "/qn", f"TARGETDIR={ext}"], check=True)
        elif shutil.which("7z"):
            subprocess.run(["7z", "x", "-y", f"-o{ext}", msi], check=True)
        else:
            raise RuntimeError("Run on Windows (uses built-in msiexec) or install 7z to extract MSI.")

        dll_src = find_extracted_dll(ext)
        if not dll_src:
            raise RuntimeError("Could not locate NPSWF64*.dll inside MSI archive")

        shutil.copy2(dll_src, OUT_DLL)
        print(f"Extracted official no-timebomb Flash Player 32.0.0.371 to: {OUT_DLL} ({os.path.getsize(OUT_DLL):,} bytes)")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
