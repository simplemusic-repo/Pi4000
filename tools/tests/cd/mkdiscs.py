#!/usr/bin/env python3
"""Pi4000 CD test discs (tools/tests/cd/run.sh): writes into DIR
   test.iso                  ISO 9660, 2048-byte sectors
   Raw/raw.bin + raw.cue     the same disc as MODE1/2352
   Mixed/data.bin, audio.bin, mixed.cue   a data track and an audio track, two files
   xa.bin                    the same disc as MODE2/2352 (XA form 1), no cue
   plain.bin                 2048-byte sectors named .bin
needs: pip install pycdlib"""
import io, os, sys, random
import pycdlib

d = sys.argv[1]
os.makedirs(d + "/Raw", exist_ok=True)
os.makedirs(d + "/Mixed", exist_ok=True)
rnd = random.Random(42)

iso = pycdlib.PyCdlib()
iso.new(interchange_level=1, vol_ident="PI4000TEST")
for name, size in (("SMALL.TXT", 1000), ("MID.BIN", 70000), ("BIG.BIN", 300001)):
    data = bytes(rnd.getrandbits(8) for _ in range(size))
    iso.add_fp(io.BytesIO(data), size, "/" + name + ";1")
out = io.BytesIO()
iso.write_fp(out)
img = out.getvalue()
iso.close()
assert len(img) % 2048 == 0
open(d + "/test.iso", "wb").write(img)
n = len(img) // 2048


def msf(lba):
    lba += 150
    b = lambda v: ((v // 10) << 4) | (v % 10)
    return bytes([b(lba // 4500), b(lba // 75 % 60), b(lba % 75)])


sync = bytes([0] + [0xff] * 10 + [0])
raw = bytearray()
xa = bytearray()
for i in range(n):
    s = img[i * 2048:(i + 1) * 2048]
    raw += sync + msf(i) + b"\x01" + s + bytes(288)
    xa += sync + msf(i) + b"\x02" + bytes([0, 0, 8, 0, 0, 0, 8, 0]) + s + bytes(280)
open(d + "/Raw/raw.bin", "wb").write(raw)
open(d + "/Raw/raw.cue", "w").write('FILE "raw.bin" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n')
open(d + "/xa.bin", "wb").write(xa)
open(d + "/plain.bin", "wb").write(img)
open(d + "/Mixed/data.bin", "wb").write(raw)
audio = bytes(rnd.getrandbits(8) for _ in range(2352 * 600))
open(d + "/Mixed/audio.bin", "wb").write(audio)
open(d + "/Mixed/mixed.cue", "w").write(
    'FILE "data.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n'
    'FILE "C:\\Rips\\audio.bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\n')
# v1.68: three tracks in one file, the last with a PREGAP the file does not hold
os.makedirs(d + "/Music", exist_ok=True)
b2 = bytes(rnd.getrandbits(8) for _ in range(2352 * 300))
b3 = bytes(rnd.getrandbits(8) for _ in range(2352 * 200))
open(d + "/Music/music.bin", "wb").write(bytes(raw) + b2 + b3)
t = lambda s: "%02d:%02d:%02d" % (s // 4500, s // 75 % 60, s % 75)
open(d + "/Music/music.cue", "w").write(
    'FILE "music.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    INDEX 01 %s\n'
    '  TRACK 03 AUDIO\n    PREGAP 00:01:00\n    INDEX 01 %s\n' % (t(n), t(n + 300)))
print(n)
