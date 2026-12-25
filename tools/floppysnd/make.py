#!/usr/bin/env python3
"""Makes machine/arm/bm_floppysnd_tab.h: the clicks of a real floppy drive.

    tools/floppysnd/make.py FOLDER

FOLDER holds floppy_access1..6.ogg, floppy_insert.ogg and floppy_eject.ogg:
"Amiga 600 floppy drive sounds" by asie, CC0 (public domain),
https://opengameart.org/content/amiga-600-floppy-drive-sounds
(the same files are in the Minecraft mod OpenComputers). Needs ffmpeg, numpy,
scipy.

The recordings hold no single step, only the head's rattle: steps 4.19 ms
apart. A click is put together from both ends of a rattle: the first step until
the second one, then how the last one dies away.
"""
import os, subprocess, sys
import numpy as np
from scipy.signal import butter, sosfiltfilt
R = 24000
T = 4.19e-3 * R
LEN = 1100
HP = butter(2, 150, "high", fs=R, output="sos")

def load(name):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", os.path.join(sys.argv[1], name + ".ogg"), "-ac", "1",
                          "-ar", str(R), "-f", "f32le", "-"], capture_output=True, check=True).stdout
    return sosfiltfilt(HP, np.frombuffer(raw, "<f4").astype(float) * 32768)

def bursts(x):
    on = np.sqrt(np.convolve(x ** 2, np.ones(72) / 72, "same")) > 500
    out, i = [], 0
    while i < len(x):
        if on[i]:
            j = i
            while j < len(x) and on[j:j + 240].any(): j += 1
            if j - i > 300: out.append((i, j))
            i = j
        i += 1
    return out

def clicks():
    G = []
    for k in range(1, 7):
        x = load(f"floppy_access{k}")
        bs = bursts(x)
        for i, (a, b) in enumerate(bs):
            s = x[max(0, a - 300):b + 300]
            on = max(0, a - 300) + np.argmax(np.abs(s) > .25 * np.percentile(np.abs(s), 99)) - 8
            nx = bs[i + 1][0] - 200 if i + 1 < len(bs) else len(x)
            E = [np.sqrt((x[int(on + j * T):int(on + (j + 1) * T)] ** 2).mean()) for j in range(int((nx - on) // T))]
            med = np.median(E[:max(1, int((b - on) // T) - 1)])
            n = max(j for j, e in enumerate(E) if e > .55 * med) + 1
            X = int(.0012 * R); c = int(T) - X; t0 = int(round(on + n * T))
            tail = x[t0 - X:min(nx, t0 + LEN)] * .75
            w = np.linspace(0, np.pi / 2, X)
            g = np.zeros(c + len(tail))
            g[:c + X] = x[on:on + c + X]; g[c:c + X] *= np.cos(w)
            tail[:X] *= np.sin(w); g[c:] += tail
            g = np.pad(g, (0, max(0, LEN - len(g))))[:LEN]
            G.append(g * np.concatenate([np.linspace(0, 1, 6), np.ones(LEN - 306), np.linspace(1, 0, 300) ** 2]))
    # the six most ordinary ones, equally loud
    G = [g / np.sqrt((g[:400] ** 2).mean()) for g in G]
    S = [np.log(np.abs(np.fft.rfft(g, 2048)).reshape(-1)[1:].reshape(64, -1).mean(1)) for g in G]
    m = np.median(S, axis=0)
    best = sorted(range(len(G)), key=lambda i: ((S[i] - m) ** 2).sum())[:6]
    p = np.mean([np.abs(G[i]).max() for i in best])
    return [G[i] * 8000 / p for i in best]

def cut(name, a, b, peak):
    x = load(name)[int(a * R):int(b * R)].copy()
    x[:120] *= np.linspace(0, 1, 120); x[-1200:] *= np.linspace(1, 0, 1200) ** 2
    return x * peak / np.abs(x).max()

def rows(x):
    v = [str(int(round(q))) for q in x]
    return ",\n".join("  " + ",".join(v[i:i + 20]) for i in range(0, len(v), 20))

G = clicks(); I = cut("floppy_insert", .125, .32, 18000); O = cut("floppy_eject", .185, .33, 18000)
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../machine/arm/bm_floppysnd_tab.h")
with open(out, "w") as f:
    f.write(f"""/* made by tools/floppysnd/make.py - do not edit.
 * A real Amiga 600's floppy drive, 24 kHz: six clicks of the head, a disk going
 * in and coming out. From "Amiga 600 floppy drive sounds" by asie, CC0 1.0:
 * https://opengameart.org/content/amiga-600-floppy-drive-sounds
 * SPDX-License-Identifier: CC0-1.0
 */
#define FS_CLICKS 6
#define FS_CLICK_LEN {LEN}
static const int16_t fs_click[FS_CLICKS][FS_CLICK_LEN] = {{
""" + ",\n".join("{\n" + rows(g) + " }" for g in G) + f""" }};
static const int16_t fs_disk_in[{len(I)}] = {{
{rows(I)} }};
static const int16_t fs_disk_out[{len(O)}] = {{
{rows(O)} }};
""")
print(len(G), "clicks,", [int(abs(g).max()) for g in G], len(I), len(O))
