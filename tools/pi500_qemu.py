#!/usr/bin/env python3
"""Pi4000: runs the QEMU variant of the Pi 500 kernel and looks at the result.

Called by scripts/test-pi500-amiga-qemu.sh:
    pi500_qemu.py kernel.img kernel.elf initramfs board.dtb card.img outdir

QEMU has no Pi 500 display chip. Its registers are plain memory here; the
display list the kernel leaves there is read the way Linux writes it, and the
picture it describes is drawn into a file.
"""
import mmap, re, socket, struct, subprocess, sys, tempfile, time, zlib

W, H, FB, HVS, KERNEL_VA = 1920, 1080, 0x3a000000, 0xa00000, 0xffffff8000000000


def png(name, w, h, rgb):
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    raw = b''.join(b'\0' + bytes(rgb[y * w * 3:(y + 1) * w * 3]) for y in range(h))
    with open(name, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


class Qemu:
    def __init__(self, tmp, kernel, initramfs, dtb, card):
        self.tmp = tmp
        self.err = open(tmp + '/err', 'w+')
        self.s, theirs = socket.socketpair()         # no file: a Windows drive has no socket files
        self.p = subprocess.Popen(
            ['qemu-system-aarch64', '-M', 'raspi4b', '-kernel', kernel, '-initrd', initramfs, '-dtb', dtb,
             '-drive', f'if=sd,format=raw,file={card}', '-display', 'none', '-serial', 'null',
             '-chardev', f'socket,id=mon,fd={theirs.fileno()}', '-mon', 'mon'],
            stderr=self.err, pass_fds=[theirs.fileno()])
        theirs.close()
        time.sleep(1)
        if self.p.poll() is not None:
            self.err.seek(0)
            sys.exit('QEMU did not start: ' + self.err.read())
        self.answer()

    def answer(self):
        r = b''
        while not r.rstrip().endswith(b'(qemu)'):
            x = self.s.recv(65536)
            if not x:
                sys.exit('QEMU ended early')
            r += x

    def cmd(self, c):
        self.s.sendall((c + '\n').encode())
        self.answer()

    def memory(self, at, size):
        name = self.tmp + '/mem'
        self.cmd(f'pmemsave {at:#x} {size:#x} "{name}"')
        f = open(name, 'rb')
        return mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)

    def end(self):
        self.p.terminate()
        self.p.wait()


def text_screen(m, name):
    """The firmware's picture: the start picture. True if something is drawn."""
    out, lit = bytearray(W // 2 * (H // 2) * 3), 0
    for y in range(H // 2):
        for x in range(W // 2):
            v, = struct.unpack_from('<H', m, y * 2 * W * 2 + x * 4)
            if v:
                lit += 1
                o = (y * (W // 2) + x) * 3
                out[o:o + 3] = bytes((v >> 11 << 3, (v >> 5 & 63) << 2, (v & 31) << 3))
    png(name, W // 2, H // 2, out)
    return lit > 1000


def amiga_screen(m, name):
    """What a Pi 500 would show with the kernel's display list. (planes, different colours)"""
    rd = lambda a: struct.unpack_from('<I', m, HVS + a)[0]
    head, o, planes, s = rd(0x150) & 0xfff, 0, 0, 3
    w, h = W // s, H // s
    out, colours = bytearray(w * h * 3), set()
    while planes < 8:
        c = rd(0x4000 + 4 * (head + o))
        if c == 0x80000000:
            break
        n = c >> 24 & 63
        if not c >> 30 & 1 or not n:
            print(f'  list at {head:#x}, word {o}: {c:#x}; registers', [hex(rd(0x140 + i)) for i in range(0, 32, 4)])
            return 0, 0
        d = [rd(0x4000 + 4 * (head + o + i)) for i in range(n)]
        plain, y, x, k = c >> 15 & 1, d[1] >> 16 & 0x1fff, d[1] & 0x1fff, 3
        if not plain:
            dh, dw, k = (d[3] >> 16 & 0x1fff) + 1, (d[3] & 0x1fff) + 1, 4
        sh, sw = (d[k] >> 16 & 0x1fff) + 1, (d[k] & 0x1fff) + 1
        if plain:
            dh, dw = sh, sw
        phys, pitch = (d[k + 2] & 0xff) << 32 | d[k + 3], d[k + 4] & 0x1ffff
        for yy in range(0, dh, s):
            for xx in range(0, dw, s):
                px, py = (x + xx) // s, (y + yy) // s
                a, r, g, b = m[(q := phys + yy * sh // dh * pitch + xx * sw // dw * 4):q + 4]
                if px < w and py < h and (c >> 18 & 3 == 3 or a > 127):
                    at = (py * w + px) * 3
                    out[at:at + 3] = bytes((r, g, b))
                    colours.add((r, g, b))
        planes += 1
        o += n
    png(name, w, h, out)
    return planes, len(colours)


def kernel_log(m, elf):
    nm = subprocess.check_output(['aarch64-linux-gnu-nm', elf], text=True)
    at = int(re.search(r'^(\w+) \w bm_klog_head$', nm, re.M)[1], 16) - KERNEL_VA
    log = ''
    for base in range(0x4000000, len(m), 0x200000):          # the kernel moves: the longest log is the last
        if m[base + 0x80038:base + 0x8003c] == b'ARMd':
            t = m[base + at:base + at + 65536].split(b'\0')[0].decode('latin1')
            log = max(log, t, key=len)
    return log


def main():
    kernel, elf, initramfs, dtb, card, out = sys.argv[1:7]
    failed = []

    def check(ok, what):
        print(('  ok     ' if ok else '  FAILED ') + what, flush=True)
        if not ok:
            failed.append(what)

    with tempfile.TemporaryDirectory() as tmp:
        q = Qemu(tmp, kernel, initramfs, dtb, card)
        try:
            end, lit = time.time() + 30, False          # it passes by: look often, keep the first good one
            while not lit and time.time() < end:
                time.sleep(.2)
                lit = text_screen(q.memory(FB, W * 2 * H), out + '/pi500-amiga-qemu-text.png')
            check(lit, 'the start picture: pi500-amiga-qemu-text.png')
            time.sleep(60)
            q.cmd('stop')
            m = q.memory(0, 0x80000000)
        finally:
            q.end()
        log = kernel_log(m, elf)
        with open(out + '/pi500-amiga-qemu-log.txt', 'w') as f:
            f.write(log)
        # this line is there only with PI500_BOOT_TEXT; on the screen they pass too fast to be seen here
        check('[PI500] ' in log and '[PI500] screen ' not in log, 'no start messages on the screen (PI500_BOOT_TEXT is 0)')
        check('[PI500] picture 1920x1080' in log, 'device tree and memory read')
        check('EMMC2 card ready' in log, 'SD card answers')
        check('[BM-CFG] 2 ROM(s) on the card' in log, 'settings and ROMs read from the card')
        check(all(f'Started CPU{n}' in log for n in (1, 2, 3)), 'all four cores run')
        check(not re.search('EXCEPTION|Exception with vector|Unhandled', log), 'no crash')
        planes, colours = amiga_screen(m, out + '/pi500-amiga-qemu.png')
        check(planes > 0 and colours > 3, 'the final picture: pi500-amiga-qemu.png')
    print('FAILED' if failed else 'PASSED')
    sys.exit(bool(failed))


main()
