#!/usr/bin/env python3
"""
Fetches the official no-timebomb Adobe Flash Player 32.0.0.371 Windows 64-bit NPAPI plugin
(NPSWF64_32_0_0_371.dll) from the Internet Archive via HTTP Range (~20.8 MB instead of 400 MB)
and extracts it in pure Python directly from the installer PE .rsrc LZMA payloads —
no msiexec, no 7z, no UAC elevation, no Windows registry/system folder modifications.
"""
import lzma
import os
import struct
import urllib.request
import zlib

ARCHIVE_URL = "https://archive.org/download/fp_32.0.0.371_archive/fp_32.0.0.371_archive.zip"
TARGET_ENTRY = "32_0_r0_371/flashplayer32_0r0_371_win.exe"
ROOT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DLL = os.path.join(ROOT_DIR, "NPSWF64_32_0_0_371.dll")


def fetch_range(url, start, end):
    req = urllib.request.Request(url, headers={"Range": f"bytes={start}-{end}", "User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(req, timeout=90) as resp:
        return resp.read()


def download_installer_bytes():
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
    print("Download complete and CRC32 verified.")
    return content


def list_pe_rsrc(buf):
    if buf[:2] != b"MZ":
        return []
    pe_off = struct.unpack_from("<I", buf, 0x3C)[0]
    if buf[pe_off:pe_off + 4] != b"PE\x00\x00":
        return []
    nsec = struct.unpack_from("<H", buf, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", buf, pe_off + 20)[0]
    sec_off = pe_off + 24 + opt_sz

    rsrc_vaddr = rsrc_rptr = 0
    for i in range(nsec):
        s = sec_off + i * 40
        if buf[s:s + 8].rstrip(b"\x00") == b".rsrc":
            _, rsrc_vaddr, _, rsrc_rptr = struct.unpack_from("<IIII", buf, s + 8)
            break
    if not rsrc_rptr:
        return []

    entries = []

    def walk(off, path=""):
        n_named, n_id = struct.unpack_from("<HH", buf, rsrc_rptr + off + 12)
        for i in range(n_named + n_id):
            nid, sub = struct.unpack_from("<II", buf, rsrc_rptr + off + 16 + i * 8)
            if nid & 0x80000000:
                so = rsrc_rptr + (nid & 0x7FFFFFFF)
                slen = struct.unpack_from("<H", buf, so)[0]
                label = buf[so + 2:so + 2 + slen * 2].decode("utf-16le", errors="replace")
            else:
                label = str(nid)
            cur = f"{path}/{label}"
            if sub & 0x80000000:
                walk(sub & 0x7FFFFFFF, cur)
            else:
                d_rva, d_sz, _, _ = struct.unpack_from("<IIII", buf, rsrc_rptr + sub)
                file_off = rsrc_rptr + (d_rva - rsrc_vaddr)
                entries.append((cur, file_off, d_sz))

    walk(0)
    return entries


def unpack_adobe_lzma(blob):
    # Adobe Flash installer RCDATA format: 3-byte magic (02 01 00) + BE uint32 comp_len + BE uint32 uncomp_len + 5-byte LZMA1 props + stream
    if len(blob) < 16 or blob[:3] != b"\x02\x01\x00":
        raise ValueError("Not an Adobe LZMA resource payload")
    _, uncomp_sz = struct.unpack_from(">II", blob, 3)
    lzma_stream = blob[11:16] + struct.pack("<Q", uncomp_sz) + blob[16:]
    return lzma.decompress(lzma_stream, format=lzma.FORMAT_ALONE)


def is_x64_npapi_dll(buf):
    if len(buf) < 0x100 or buf[:2] != b"MZ":
        return False
    pe_off = struct.unpack_from("<I", buf, 0x3C)[0]
    if pe_off + 6 > len(buf) or buf[pe_off:pe_off + 4] != b"PE\x00\x00":
        return False
    machine = struct.unpack_from("<H", buf, pe_off + 4)[0]
    return machine == 0x8664 and b"NP_GetEntryPoints" in buf and b"NP_Initialize" in buf and b"NP_Shutdown" in buf


def extract_npswf64(installer_bytes):
    # Outer 32-bit installer holds a 64-bit helper installer in /10/206/0,
    # whose /10/204/0 resource holds the compressed NPSWF64_32_0_0_371.dll.
    for _, off, sz in list_pe_rsrc(installer_bytes):
        if sz < 1_000_000:
            continue
        blob = installer_bytes[off:off + sz]
        if blob[:3] != b"\x02\x01\x00":
            continue
        payload = unpack_adobe_lzma(blob)
        if is_x64_npapi_dll(payload):
            return payload
        if payload[:2] == b"MZ":
            for _, ioff, isz in list_pe_rsrc(payload):
                if isz < 1_000_000:
                    continue
                iblob = payload[ioff:ioff + isz]
                if iblob[:3] != b"\x02\x01\x00":
                    continue
                inner = unpack_adobe_lzma(iblob)
                if is_x64_npapi_dll(inner):
                    return inner
    raise RuntimeError("Could not locate x64 NPSWF64 DLL inside installer resources")


def main():
    if os.path.isfile(OUT_DLL):
        print(f"Already exists: {OUT_DLL}")
        return

    installer_bytes = download_installer_bytes()
    dll_bytes = extract_npswf64(installer_bytes)

    tmp_out = OUT_DLL + ".tmp"
    with open(tmp_out, "wb") as f:
        f.write(dll_bytes)
    os.replace(tmp_out, OUT_DLL)
    print(f"Extracted official no-timebomb Flash Player 32.0.0.371 to: {OUT_DLL} ({len(dll_bytes):,} bytes)")


if __name__ == "__main__":
    main()
