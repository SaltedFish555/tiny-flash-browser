#!/usr/bin/env python3
"""
Fetches the official no-timebomb Adobe Flash Player 32.0.0.371 macOS NPAPI plugin
(Flash Player.plugin) from the Internet Archive via HTTP Range (~13 MB instead of 400 MB)
and extracts it cleanly into ./Flash Player.plugin without touching /Library.
"""
import os
import shutil
import struct
import subprocess
import tempfile
import urllib.request
import zlib

ARCHIVE_URL = "https://archive.org/download/fp_32.0.0.371_archive/fp_32.0.0.371_archive.zip"
TARGET_ENTRY = "32_0_r0_371/flashplayer32_0r0_371_mac_pkg.dmg"
ROOT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_PLUGIN = os.path.join(ROOT_DIR, "Flash Player.plugin")


def fetch_range(url, start, end):
    req = urllib.request.Request(url, headers={"Range": f"bytes={start}-{end}", "User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        return resp.read()


def download_dmg(dest_dmg):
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
    with open(dest_dmg, "wb") as f:
        f.write(content)
    print("Download complete and CRC32 verified.")


def main():
    if os.path.isdir(OUT_PLUGIN):
        print(f"Already exists: {OUT_PLUGIN}")
        return

    tmp = tempfile.mkdtemp(prefix="macflash_dl_")
    mnt = os.path.join(tmp, "mnt")
    exp = os.path.join(tmp, "exp")
    stage = os.path.join(tmp, "stage")
    dmg = os.path.join(tmp, "flash371.dmg")
    mounted = False

    try:
        download_dmg(dmg)
        os.makedirs(mnt, exist_ok=True)
        subprocess.run(["hdiutil", "attach", dmg, "-nobrowse", "-readonly", "-mountpoint", mnt, "-quiet"], check=True)
        mounted = True

        pkg = os.path.join(mnt, "Install Adobe Flash Player.pkg")
        subprocess.run(["pkgutil", "--expand-full", pkg, exp], check=True)

        lzma_src = os.path.join(exp, "AdobeFlashPlayerComponent.pkg/Payload/Library/Internet Plug-Ins/Flash Player.plugin.lzma")
        finalize_bin = os.path.join(exp, "AdobeFlashPlayerComponent.pkg/Scripts/finalize")
        stage_plugins = os.path.join(stage, "Library/Internet Plug-Ins")
        os.makedirs(stage_plugins, exist_ok=True)
        os.makedirs(os.path.join(stage, "Library/Application Support/Macromedia"), exist_ok=True)
        shutil.copy2(lzma_src, stage_plugins)

        subprocess.run([finalize_bin, stage], check=True)
        extracted = os.path.join(stage_plugins, "Flash Player.plugin")
        if not os.path.isdir(extracted):
            raise RuntimeError("Failed to unpack Flash Player.plugin")

        shutil.copytree(extracted, OUT_PLUGIN, symlinks=True)
        print(f"Extracted official Flash Player 32.0.0.371 to: {OUT_PLUGIN}")
    finally:
        if mounted:
            subprocess.run(["hdiutil", "detach", mnt, "-quiet"], check=False)
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
