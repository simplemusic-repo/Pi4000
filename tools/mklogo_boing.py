#!/usr/bin/env python3
"""
Pi4000: Boing-Ball Boot-Splash Generator
Erstellt ein 400x267 Pixel Splash-Bild mit dem klassischen Amiga Boing-Ball
und exportiert es als logo_aga_rgb.h (gleiches Format wie das Original).

Format: RLE-Palettenindiziert, max 96 Farben, RGB565 Palette
"""

from PIL import Image, ImageDraw, ImageFont
import math
import struct
import colorsys
import numpy as np

W, H = 400, 267
MAX_COLORS = 95  # 1 für Hintergrundfarbe reserviert

# --- Boing-Ball zeichnen ---

def draw_boing_ball(draw, cx, cy, r):
    """Zeichnet den klassischen rot-weißen Amiga Boing Ball."""
    # Erstelle ein RGBA-Bild für den Ball
    ball_size = r * 2 + 4
    ball_img = Image.new('RGBA', (ball_size, ball_size), (0, 0, 0, 0))
    bd = ImageDraw.Draw(ball_img)

    # Ball-Mittelpunkt im ball_img
    bx, by = ball_size // 2, ball_size // 2

    # Checkerboard-Rotation (klassisch ~45°)
    rot = math.radians(30)

    # Zeichne Checkerboard-Kacheln auf der Kugeloberfläche
    # 8x8 Raster auf der Kugel
    tiles = 8
    for ty in range(-tiles, tiles + 1):
        for tx in range(-tiles, tiles + 1):
            # Normalize zu -1..1
            nx_start = tx / tiles
            ny_start = ty / tiles
            nx_end = (tx + 1) / tiles
            ny_end = (ty + 1) / tiles

            # Karierte Farbe
            color_flag = (tx + ty) % 2 == 0
            if color_flag:
                fill = (220, 30, 30, 255)   # Rot
            else:
                fill = (255, 255, 255, 255)  # Weiß

            # Polygon auf Kugeloberfläche (perspektivisch vereinfacht)
            # 3D Rotation für sphärische Projektion
            corners = []
            for (nx, ny) in [(nx_start, ny_start), (nx_end, ny_start),
                              (nx_end, ny_end), (nx_start, ny_end)]:
                # Rotation anwenden
                rx = nx * math.cos(rot) - ny * math.sin(rot)
                ry = nx * math.sin(rot) + ny * math.cos(rot)

                # Clamp zu Einheitskreis
                dist = rx * rx + ry * ry
                if dist > 1.0:
                    corners = None
                    break

                # Sphärische Projektion (einfache Orthogonal)
                nz = math.sqrt(max(0, 1.0 - rx * rx - ry * ry))

                # Beleuchtung (Lichtquelle oben-links)
                light = max(0.3, 0.3 + 0.7 * (0.6 * nz - 0.4 * rx + 0.6 * ry))

                # Pixel-Koordinate
                px = bx + int(rx * r)
                py = by - int(ry * r)
                corners.append((px, py, light))

            if corners is None or len(corners) < 4:
                continue

            # Durchschnittliche Beleuchtung
            avg_light = sum(c[2] for c in corners) / len(corners)
            pts = [(c[0], c[1]) for c in corners]

            # Farbe mit Beleuchtung
            if color_flag:
                r2 = int(min(255, 220 * avg_light + 35))
                g2 = int(min(255, 30 * avg_light))
                b2 = int(min(255, 30 * avg_light))
            else:
                v = int(min(255, 240 * avg_light + 15))
                r2, g2, b2 = v, v, v

            bd.polygon(pts, fill=(r2, g2, b2, 255))

    # Glanzlicht
    glare_x = bx - r // 3
    glare_y = by - r // 3
    glare_r = r // 5
    for gr in range(glare_r, 0, -1):
        alpha = int(180 * (1 - gr / glare_r))
        bd.ellipse([glare_x - gr, glare_y - gr, glare_x + gr, glare_y + gr],
                   fill=(255, 255, 255, alpha))

    # Kugelrand (Anti-Aliasing durch mehrere Ringe)
    for edge in range(3):
        er = r - edge
        bd.ellipse([bx - er, by - er, bx + er, by + er],
                   outline=(0, 0, 0, 100 - edge * 30), width=1)

    return ball_img, bx, by


def create_splash():
    img = Image.new('RGB', (W, H), (8, 8, 24))  # Dunkler Amiga-Blau/Schwarz Hintergrund
    draw = ImageDraw.Draw(img)

    # Hintergrund-Gradient (dunkel)
    for y in range(H):
        t = y / H
        r_bg = int(5 + 15 * t)
        g_bg = int(5 + 10 * t)
        b_bg = int(20 + 20 * t)
        draw.line([(0, y), (W, y)], fill=(r_bg, g_bg, b_bg))

    # Raster-Linien (Amiga-typisch, Boden-Gitter)
    grid_color = (40, 40, 100)
    # Horizontale Linien unten
    for y in range(H * 3 // 4, H, 8):
        alpha = (y - H * 3 // 4) / (H // 4)
        gc = tuple(int(c * alpha * 0.6) for c in (80, 80, 180))
        draw.line([(0, y), (W, y)], fill=gc)

    # Schachbrett-Boden-Perspektive
    vp_x, vp_y = W // 2, H * 2 // 3  # Fluchtpunkt
    for col in range(-8, 9):
        x_bottom = W // 2 + col * 30
        draw.line([(vp_x, vp_y), (x_bottom, H)], fill=(30, 30, 90))

    # Boing Ball (mittig-oben positioniert)
    ball_r = 85
    ball_cx = W // 2
    ball_cy = H // 2 - 10

    ball_img, bx, by = draw_boing_ball(draw, ball_cx, ball_cy, ball_r)

    # Ball auf Hauptbild compositen
    paste_x = ball_cx - bx
    paste_y = ball_cy - by
    img.paste(ball_img, (paste_x, paste_y), ball_img)

    # Schatten unter Ball
    shadow_y = ball_cy + ball_r + 5
    for sr in range(ball_r // 2, 0, -1):
        alpha = int(80 * (1 - sr / (ball_r // 2)))
        shadow_color = (0, 0, 0)
        # Ellipse als Linie zeichnen
        draw.ellipse([ball_cx - sr * 2, shadow_y - sr // 4,
                      ball_cx + sr * 2, shadow_y + sr // 4],
                     fill=(5, 5, 15))

    # Text: "BM-Amiga" oben
    # Manuell gerendert (kein TTF nötig)
    _draw_text_banner(draw, img)

    # Rahmen
    draw.rectangle([0, 0, W-1, H-1], outline=(60, 60, 120), width=2)

    return img


def _draw_text_banner(draw, img):
    """Schreibt "Pi4000" als Pixel-Text (8x8 Font-Simulation)."""
    # Obere Leiste
    draw.rectangle([0, 0, W, 22], fill=(20, 20, 60))
    draw.line([(0, 22), (W, 22)], fill=(80, 80, 160))

    # "PI4000" in der Leiste - einfacher Block-Text
    text = "  PI4000  "
    tx = 8
    ty = 4
    # Jedes Zeichen 10px breit, 14px hoch (vereinfacht mit Rechtecken)
    font_color = (200, 200, 255)
    dim_color = (100, 100, 180)

    # Verwende PIL default font
    try:
        font_large = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 14)
    except:
        font_large = ImageFont.load_default()

    draw.text((tx, ty), "PI4000", font=font_large, fill=(220, 220, 255))
    draw.text((W - 110, ty), "Bare Metal", font=font_large, fill=(120, 120, 200))

    # Untere Leiste
    draw.rectangle([0, H - 20, W, H], fill=(20, 20, 60))
    draw.line([(0, H - 20), (W, H - 20)], fill=(60, 60, 120))

    try:
        font_small = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 11)
    except:
        font_small = ImageFont.load_default()

    draw.text((8, H - 15), "Emu68 AGA · Amiga in your pocket", font=font_small, fill=(100, 160, 100))
    draw.text((W - 100, H - 15), "Pi 3 / 4 / 5", font=font_small, fill=(100, 100, 160))


def quantize_to_palette(img, max_colors):
    """Quantisiert das Bild auf max_colors Farben."""
    img_p = img.quantize(colors=max_colors, method=Image.Quantize.MEDIANCUT, dither=0)
    return img_p


def rgb888_to_rgb565(r, g, b):
    """Konvertiert RGB888 zu RGB565 (little-endian wie im Original)."""
    r5 = (r >> 3) & 0x1F
    g6 = (g >> 2) & 0x3F
    b5 = (b >> 3) & 0x1F
    return (r5 << 11) | (g6 << 5) | b5


def encode_rle(data):
    """Einfaches RLE: (count, value) Paare."""
    if not data:
        return []
    result = []
    i = 0
    while i < len(data):
        val = data[i]
        count = 1
        while i + count < len(data) and data[i + count] == val and count < 255:
            count += 1
        result.append((count, val))
        i += count
    return result


def generate_header(img_rgb, filename):
    """Generiert den C-Header im gleichen Format wie logo_aga_rgb.h."""
    # Quantisieren
    img_q = quantize_to_palette(img_rgb, MAX_COLORS)
    palette_data = img_q.getpalette()  # 256*3 Bytes
    num_colors = MAX_COLORS

    # Echte Anzahl verwendeter Farben ermitteln
    pixels = list(img_q.getdata())
    used = set(pixels)
    num_colors = min(len(used) + 2, 96)  # +2 Puffer, max 96

    # Nochmals mit exakter Farbanazhl quantisieren
    img_q = quantize_to_palette(img_rgb, num_colors - 1)
    palette_data = img_q.getpalette()
    pixels = list(img_q.getdata())
    used_indices = sorted(set(pixels))
    num_colors = len(used_indices)

    # Remap: verwendete Indizes auf 0..N-1
    remap = {old: new for new, old in enumerate(used_indices)}
    remapped = [remap[p] for p in pixels]

    # RGB565 Palette
    palette_565 = []
    for idx in used_indices:
        r = palette_data[idx * 3]
        g = palette_data[idx * 3 + 1]
        b = palette_data[idx * 3 + 2]
        palette_565.append(rgb888_to_rgb565(r, g, b))

    # Auf 96 auffüllen
    while len(palette_565) < 96:
        palette_565.append(0x0000)

    # RLE kodieren
    rle = encode_rle(remapped)

    with open(filename, 'w') as f:
        f.write(f"/* Pi4000 boot splash, generated by tools/mklogo_boing.py - do not edit.\n")
        f.write(f"   {W}x{H}, {num_colors} colours. Classic Amiga Boing Ball. */\n")
        f.write(f"#define LOGO_AGA_RGB_WIDTH  {W}\n")
        f.write(f"#define LOGO_AGA_RGB_HEIGHT {H}\n")
        f.write(f"#define LOGO_AGA_RGB_COLORS {num_colors}\n")
        f.write(f"#define LOGO_AGA_RGB_LEN {len(rle)*2}\n")
        f.write(f"static const unsigned short logo_aga_rgb_pal[96] = {{\n")

        # Palette in Zeilen zu 8
        for i in range(0, 96, 8):
            vals = [f"0x{v:04x}" for v in palette_565[i:i+8]]
            f.write("  " + ", ".join(vals) + ",\n")

        f.write("};\n")
        f.write(f"static const unsigned char logo_aga_rgb[] = {{\n")

        # RLE-Daten: count, palette_index
        line = "  "
        count_total = 0
        for i, (cnt, val) in enumerate(rle):
            entry = f"0x{cnt:02x}, 0x{val:02x}"
            if i < len(rle) - 1:
                entry += ", "
            if len(line) + len(entry) > 78:
                f.write(line + "\n")
                line = "  " + entry
            else:
                line += entry
            count_total += cnt

        if line.strip():
            f.write(line + "\n")

        f.write("};\n")
        print(f"Generiert: {filename}")
        print(f"  Bildgröße: {W}x{H} = {W*H} Pixel")
        print(f"  Farben: {num_colors}/96")
        print(f"  RLE-Einträge: {len(rle)} ({len(rle)*2} Bytes)")
        print(f"  Dekodiert: {count_total} Pixel (erwartet: {W*H})")


if __name__ == '__main__':
    import sys
    out_dir = sys.argv[1] if len(sys.argv) > 1 else '/tmp'

    print("Erstelle Boing-Ball Splash...")
    img = create_splash()
    img.save(f'{out_dir}/bm_amiga_splash_preview.png')
    print(f"Vorschau gespeichert: {out_dir}/bm_amiga_splash_preview.png")

    generate_header(img, f'{out_dir}/logo_aga_rgb.h')
    print("Fertig!")
