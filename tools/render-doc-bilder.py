#!/usr/bin/env python3
"""BM-Amiga: Bilder für README/Handbuch aus den Kernel-Quellen erzeugen.

  docs/bilder/startbild.png   Startbild (logo_aga_rgb.h) mit Ladebalken
  docs/bilder/menue-f11.png   F11-Menü (Font und Farben aus aga_hvs.c)
  docs/bilder/menue-f12.png   F12-Diskettenmenü

Die Menüs sind Nachbildungen mit dem echten OSD-Font, keine Screenshots.
Aufruf: python3 tools/render-doc-bilder.py
"""
import pathlib, re
from PIL import Image

root = pathlib.Path(__file__).resolve().parent.parent
out = root / "docs/bilder"
out.mkdir(parents=True, exist_ok=True)

# ---- Startbild ------------------------------------------------------------
h = (root / "machine/Emu68/include/logo/logo_aga_rgb.h").read_text()
W = int(re.search(r"LOGO_AGA_RGB_WIDTH\s+(\d+)", h).group(1))
H = int(re.search(r"LOGO_AGA_RGB_HEIGHT\s+(\d+)", h).group(1))
pal = [int(v, 16) for v in re.findall(r"0x[0-9a-fA-F]{4}", h[h.index("logo_aga_rgb_pal"):h.index("};")])]
data = h[h.index("logo_aga_rgb[]"):]
data = [int(v, 0) for v in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", data[data.index("{") + 1:data.index("}")])]
def rgb565(v): return ((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31)
px = []
for i in range(0, len(data) - 1, 2):
    px += [rgb565(pal[data[i + 1]])] * data[i]
logo = Image.new("RGB", (W, H)); logo.putdata(px[:W * H])
SW, SH = 1280, 720                                   # 16:9 wie 1080p, verkleinert
scr = Image.new("RGB", (SW, SH), (0, 0, 0))
sc = min(SW * 3 // 4 // W, SH * 3 // 4 // H) or 1
lw, lh = W * sc, H * sc
lx, ly = (SW - lw) // 2, (SH - lh) // 2
scr.paste(logo.resize((lw, lh), Image.NEAREST), (lx, ly))
pw, ph = lw * 2 // 3, max(12, SH // 60)
pxx, pyy = (SW - pw) // 2, ly + lh + SH // 30
def rect(img, x, y, w, hh, c):
    for j in range(hh):
        for i in range(w): img.putpixel((x + i, y + j), c)
frame, fill, shine = rgb565(0xc618), rgb565(0xfb20), rgb565(0xfd80)
rect(scr, pxx, pyy, pw, 2, frame); rect(scr, pxx, pyy + ph - 2, pw, 2, frame)
rect(scr, pxx, pyy, 2, ph, frame); rect(scr, pxx + pw - 2, pyy, 2, ph, frame)
fw = (pw - 6) * 62 // 100
rect(scr, pxx + 3, pyy + 3, fw, ph - 6, fill); rect(scr, pxx + 3, pyy + 3, fw, (ph - 6) // 3, shine)
scr.save(out / "startbild.png")

# ---- Menüs ----------------------------------------------------------------
src = (root / "machine/arm/aga_hvs.c").read_text()
chars = re.search(r'osd_chars\[\] = "([^"]*)"', src).group(1)
fb = src[src.index("osd_font["):]; fb = fb[:fb.index("};")]
font = [[int(v, 16) for v in r.split(",")] for r in re.findall(r"\{(0x[0-9A-Fa-f]{2}(?:,0x[0-9A-Fa-f]{2}){6})\}", fb)]
CW, CH = 12, 9
back, white, dim, orange = (0, 0x55, 0xAA), (255, 255, 255), (0xB0, 0xC8, 0xE8), (255, 0x88, 0)
def text(img, x, y, s, col):
    for ch in s:
        c = ch.upper(); g = font[chars.index(c)] if c in chars else font[36]
        for r in range(7):
            for k in range(5):
                if g[r] & (0x10 >> k): rect(img, x + 2 * k, y + r, 2, 1, col)
        x += CW
def panel(cols, rows):
    img = Image.new("RGB", (800, 286), (24, 24, 32))
    w, hh = cols * CW + 16, rows * CH + 14
    x, y = (800 - w) // 2, (286 - hh) // 2
    rect(img, x - 2, y - 2, w + 4, hh + 4, white); rect(img, x, y, w, hh, back)
    return img, x, y, w, hh
def done(img, name): img.resize((1600, 1144), Image.NEAREST).crop((300, 200, 1300, 944)).save(out / name)

items = [("SYSTEM", ">", 0), ("SPEICHER", ">", 0), ("DISPLAY", ">", 0), ("MENUE", ">", 0),
         ("SPEICHERN", "", 1), ("STANDARD", "", 1), ("NEUSTART", "", 1), ("SCHLIESSEN", "", 1)]
img, x, y, w, hh = panel(34, len(items) + 3)
text(img, x + 10, y + 4, "BM-AMIGA EINSTELLUNGEN", white); rect(img, x + 8, y + CH + 4, w - 16, 1, orange)
for j, (l, v, a) in enumerate(items):
    ly = y + 4 + (j + 2) * CH
    if j == 0: rect(img, x + 4, ly - 1, w - 8, CH, white)
    text(img, x + 10, ly, l, back if j == 0 else dim if a else white)
    if v: text(img, x + w - 10 - len(v) * CW, ly, v, back if j == 0 else orange)
by = y + 4 + (len(items) + 2) * CH
rect(img, x + 8, by + 2, w - 16, 1, dim); text(img, x + 10, by + 6, "ENTER OEFFNEN   ESC ZU", dim)
done(img, "menue-f11.png")

rows = [("( AUSWERFEN )", "e"), ("( .. )", "e"), ("/SHOOTER", "d"), ("TURRICAN", "f"),
        ("TURRICAN2", "f"), ("TURRICAN3", "f"), ("PROJECT-X", "f")]
img, x, y, w, hh = panel(36, len(rows) + 6)
text(img, x + 10, y + 4, "DISKETTEN", white); d = "ADF/SPIELE"; text(img, x + w - 10 - len(d) * CW, y + 4, d, dim)
rect(img, x + 8, y + CH + 4, w - 16, 1, orange)
tx, ty = x + 10, y + 4 + 2 * CH
for t, lab in enumerate(["DF0", "DF1", "RESET"]):
    tw = len(lab) * CW
    if t == 0: rect(img, tx - 4, ty - 1, tw + 8, CH, white)
    text(img, tx, ty, lab, back if t == 0 else white); tx += tw + 3 * CW
text(img, x + 10, ty + CH + 2, "IN DF0: TURRICAN2.ADF", dim)
ly0 = ty + 2 * CH + 6
for j, (t, k) in enumerate(rows):
    ly = ly0 + j * CH
    if j == 4: rect(img, x + 4, ly - 1, w - 8, CH, white)
    text(img, x + 10, ly, t, back if j == 4 else dim if k == "e" else orange if k == "d" else white)
by = ly0 + len(rows) * CH
rect(img, x + 8, by + 2, w - 16, 1, dim); text(img, x + 10, by + 6, "EINGELEGT", orange)
done(img, "menue-f12.png")
print("docs/bilder: startbild.png, menue-f11.png, menue-f12.png")
