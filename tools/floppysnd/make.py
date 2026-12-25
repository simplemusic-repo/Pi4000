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
the second one, then how the last one dies away. Those make the rattle of a seek.

A single step sounds different: longer and fuller, the arm swings out and the
case thuds. The recordings have none, so singles() makes them: a real click for
the attack, then the arm's tone (about 1.1 kHz, 20 ms) and a thud (77 and 169 Hz)
calculated here. body() gives the disk going in and out the low end that the
microphone (a tablet's) missed.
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
    lift = butter(1, 700, "high", fs=R, output="sos")          # the tablet's boxy 250-500 Hz
    return [(.35 * G[i] + .65 * sosfiltfilt(lift, G[i])) * 9000 / p for i in best]

def singles(G):
    out = []
    n = np.arange(int(.1 * R)) / R
    for q in range(4):
        rng = np.random.default_rng(600 + q)
        arm = np.zeros(len(n))
        for f, a in ((541, .3), (1040, .35), (1088, .6), (1130, .55), (1155, .8), (1181, .4), (1238, .4), (720, .16), (1480, .3), (1840, .24), (2310, .22), (2900, .13), (3480, .12), (4600, .07)):
            arm += a * np.sin(2 * np.pi * f * (1 + rng.normal(0, .004)) * n + rng.uniform(0, 6.28))
        arm *= np.minimum(1, .35 + n / .006) * np.where(n < .017, 1, np.exp(-(n - .017) / .005))
        ring = sum(a * np.sin(2 * np.pi * f * n + rng.uniform(0, 6.28)) for f, a in ((1130, .5), (541, .5), (330, .4))) * np.exp(-n / .016)
        thud = np.sin(2 * np.pi * 77 * n - 2.2 + rng.normal(0, .15)) * np.minimum(1, n / .006) * np.exp(-n / .021)
        thud += .75 * np.sin(2 * np.pi * 169 * n + rng.uniform(-.4, .4)) * np.minimum(1, n / .004) * np.exp(-n / .022)
        x = 1.0 * arm + .34 * ring + .62 * thud
        g = G[q] / np.abs(G[q]).max()
        x[:len(g)] += .5 * g
        x += .16 * np.exp(-n / .022) * sosfiltfilt(butter(1, [900, 6000], "band", fs=R, output="sos"), rng.normal(0, 1, len(n)))
        x = np.tanh(3.2 * x)                                  # as hard as a small case gives it back
        x[:12] *= np.linspace(0, 1, 12); x[-600:] *= np.linspace(1, 0, 600) ** 2
        out.append(10500 * x / np.abs(x).max())
    return out

def body(x, at, thud):
    y = x + 1.3 * sosfiltfilt(butter(1, 600, "low", fs=R, output="sos"), x)
    n = np.arange(len(x) - at) / R
    y[at:] += thud * np.abs(x).max() * np.sin(2 * np.pi * 68 * n) * np.minimum(1, n / .003) * np.exp(-n / .026)
    y[-400:] *= np.linspace(1, 0, 400)
    return y

def cut(name, a, b, peak):
    x = load(name)[int(a * R):int(b * R)].copy()
    x[:120] *= np.linspace(0, 1, 120); x[-1200:] *= np.linspace(1, 0, 1200) ** 2
    x = body(x, int(np.argmax(np.abs(x) > .3 * np.abs(x).max())), .9)
    return x * peak / np.abs(x).max()

def rows(x):
    v = [str(int(round(q))) for q in x]
    return ",\n".join("  " + ",".join(v[i:i + 20]) for i in range(0, len(v), 20))

G = clicks(); S = singles(G); I = cut("floppy_insert", .125, .32, 18000); O = cut("floppy_eject", .185, .33, 18000)
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../machine/arm/bm_floppysnd_tab.h")
with open(out, "w") as f:
    f.write(f"""/* made by tools/floppysnd/make.py - do not edit.
 * A real Amiga 600's floppy drive, 24 kHz: six clicks of the head's rattle, a
 * disk going in and coming out; and four single steps built on them. From "Amiga 600 floppy drive sounds" by asie, CC0 1.0:
 * https://opengameart.org/content/amiga-600-floppy-drive-sounds
 * SPDX-License-Identifier: CC0-1.0
 */
#define FS_CLICKS 6
#define FS_CLICK_LEN {LEN}
static const int16_t fs_click[FS_CLICKS][FS_CLICK_LEN] = {{
""" + ",\n".join("{\n" + rows(g) + " }" for g in G) + f""" }};
#define FS_SINGLES 4
#define FS_SINGLE_LEN {len(S[0])}
static const int16_t fs_single[FS_SINGLES][FS_SINGLE_LEN] = {{
""" + ",\n".join("{\n" + rows(g) + " }" for g in S) + f""" }};
static const int16_t fs_disk_in[{len(I)}] = {{
{rows(I)} }};
static const int16_t fs_disk_out[{len(O)}] = {{
{rows(O)} }};
""")
print(len(G), "clicks,", [int(abs(g).max()) for g in G], len(I), len(O))
