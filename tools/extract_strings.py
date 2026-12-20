#!/usr/bin/env python3
"""Extract candidate ASCII AND UTF-16LE UI strings from VESTA.exe (.rdata section)."""
import os
import re
import struct
import sys

VESTA_EXE = sys.argv[1] if len(sys.argv) > 1 else "/mnt/c/Users/ThinkPad/Apps/VESTA/VESTA-win64/VESTA.exe"
OUT_FILE = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "extracted_strings.txt")

def read_rdata(path):
    with open(path, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    sec_off = pe + 24 + optsz
    for i in range(nsec):
        s = data[sec_off + i * 40 : sec_off + (i + 1) * 40]
        name = s[:8].rstrip(b"\0").decode(errors="ignore")
        vsz, va, rsz, ra = struct.unpack_from("<IIII", s, 8)
        if name == ".rdata":
            return data[ra : ra + rsz]
    raise RuntimeError(".rdata section not found")

SKIP_RE = re.compile(
    r"^(wx[A-Z]|__\w|\.[a-z]|http://|https://|ftp://|C:\\|/usr/|%[-0-9.*+ ]*[sdfgxeiup]|0x[0-9a-fA-F]+$|"
    r"[A-Z0-9_]{3,}$|[0-9.\-+eE ]+$|GL_|WGL_|VK_|WM_|IDC_|IDM_|BITMAP|ICON)"
)
HAS_ALPHA_RE = re.compile(r"[A-Za-z]{2,}")
NOISE_RE = re.compile(r"(::|->|assert|wxMSW|wxWidget|wxFont|wxBitmap|wxWindow|wxSizer|wxEvent|wxDC|wxMenu|wxDialog|"
                      r"wxFrame|wxControl|wxPanel|wxString|wxColour|wxCursor|wxIcon|wxImage|wxGDI|wxThread|"
                      r"wxFile|wxDir|wxReg|wxConfig|wxLog|wxMsg|wxApp|wxClipboard|wxDrop|wxSocket|wxXml|"
                      r"wxHtml|wxPrint|wxPage|wxList|wxTree|wxGrid|wxBook|wxCombo|wxChoice|wxCheck|wxRadio|"
                      r"wxButton|wxStatic|wxText|wxSlider|wxSpin|wxScroll|wxStatus|wxTool|wxTimer|wxCaret|"
                      r"\.cpp$|\.h$|\.hpp$|\.c$|msvc|crt|std::|bad_alloc|exception|nullptr|fprintf|"
                      r"malloc|calloc|realloc|memmove|memcpy|strcmp|strlen|printf|scanf|fopen|fclose|cairo_|"
                      r"gl[A-Z][a-z]+|wgl[A-Z]|glu[A-Z]|png_|jpeg_|jas_|zlib|deflate|inflate|expat)")

def clean_and_filter(s):
    s = s.strip()
    if len(s) < 2 or len(s) > 160:
        return None
    if not HAS_ALPHA_RE.search(s):
        return None
    if SKIP_RE.search(s):
        return None
    if NOISE_RE.search(s):
        return None
    if re.fullmatch(r"[a-z0-9_]+", s) and "_" in s:
        return None
    if re.fullmatch(r"[a-z]+[A-Z][A-Za-z0-9]*", s):
        return None
    return s

def main():
    rdata = read_rdata(VESTA_EXE)
    seen = set()
    rows = []

    # Scan VESTA UI zone in ASCII (0x000000..0x040000) and UTF-16LE (0x000000..0x060000)
    for m in re.finditer(rb"[\x09\x20-\x7e]{2,200}\x00", rdata[:0x45000]):
        s = clean_and_filter(m.group(0)[:-1].decode("ascii", errors="ignore"))
        if s and s not in seen:
            seen.add(s)
            rows.append(("A", m.start(), s))

    for m in re.finditer(rb"(?:[\x09\x20-\x7e]\x00){2,200}\x00\x00", rdata[:0x60000]):
        raw = m.group(0)[:-2]
        if m.start() % 2 != 0:
            continue
        s = clean_and_filter(raw.decode("utf-16le", errors="ignore"))
        if s and s not in seen:
            seen.add(s)
            rows.append(("W", m.start(), s))

    # Also pick up menu-like strings (&File, &Window, &Help) anywhere in .rdata
    for m in re.finditer(rb"(?:[\x09\x20-\x7e]\x00){2,100}\x00\x00", rdata[0x60000:]):
        if m.start() % 2 != 0:
            continue
        s = m.group(0)[:-2].decode("utf-16le", errors="ignore").strip()
        if s in ("&File", "&Edit", "&View", "&Objects", "&Style", "&Utilities", "&Window", "&Help",
                 "&Preferences", "Preferences", "&Close", "About", "Cancel", "OK", "Apply", "Reset"):
            if s not in seen:
                seen.add(s)
                rows.append(("W", 0x60000 + m.start(), s))

    rows.sort(key=lambda x: x[1])
    with open(OUT_FILE, "w", encoding="utf-8") as f:
        for enc, off, s in rows:
            f.write(f"{enc}\t{off:08x}\t{s!r}\n")
    print(f"Extracted {len(rows)} UI strings (A={sum(1 for r in rows if r[0]=='A')}, W={sum(1 for r in rows if r[0]=='W')}) -> {OUT_FILE}")

if __name__ == "__main__":
    main()
