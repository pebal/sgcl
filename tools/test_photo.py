#!/usr/bin/env python3
# The tests' photo: a landscape of 227 x 149 made here from a fixed seed
# (sky with clouds and a sun, mountains, hills of grass, a house, a fence, a
# lit ball, a checkered sign, sensor noise and a vignette), so the JPEG
# decoder's seeds and the codec benchmarks' "detail" image are our own and
# can be made again. Only integer arithmetic and IEEE +, -, *, / and sqrt
# (no libm), so every machine writes the same bytes. 227 x 149 leaves
# partial blocks and MCUs on both edges (227 = 14 * 16 + 3, 149 = 9 * 16 + 5).
#
#   python3 tools/test_photo.py photo.ppm          the picture (binary PPM)
#   python3 tools/test_photo.py --seeds <dir>      the picture and the JPEG
#                                                  seeds below, into <dir>
#
# --seeds needs cjpeg and djpeg (libjpeg-turbo 3.2.0, Homebrew's) and writes
# what tests/codec/fuzz/seeds/jpeg_decode/ holds of it:
#   photo.jpg         cjpeg -quality 75 -dct int: baseline 4:2:0, JFIF, the
#                     typical Huffman tables, no restart interval
#   photo_fast.jpg    the same with -dct fast: the same headers and tables,
#                     another forward DCT, so other coefficients
#   close-codec-mcu-row        photo.jpg with its frame header saying
#                     36323 x 1: a row of MCUs far wider than the scan holds
#   idct_past_range_color      photo.jpg with the luma's DC quantizer 64 (it
#                     was 8): the brighter and darker luma blocks' inverse
#                     DCT leaves [-512, 511], the scan untouched
#   idct_past_range_upsampled  photo.jpg with the chroma's DC quantizer 128
#                     (it was 9): the same in the chroma alone, the blocks
#                     fancy upsampling reads
# The last two are checked for what they are kept for: djpeg -dct int gives
# other samples with libjpeg-turbo's SIMD than with its C code alone
# (JSIMD_FORCENONE=1; tests/codec/fuzz/libjpeg_oracle.h), in the luma
# (-grayscale) for the first and only in the color output for the second.
import math
import os
import shutil
import subprocess
import sys
import tempfile

W, H = 227, 149
SEED = 20261018
LUMA_DC, CHROMA_DC = 64, 128


def hash32(*v):
    h = SEED & 0xFFFFFFFF
    for x in v:
        h = (h ^ (x & 0xFFFFFFFF)) * 0x9E3779B1 & 0xFFFFFFFF
        h ^= h >> 15
        h = h * 0x85EBCA77 & 0xFFFFFFFF
        h ^= h >> 13
    return h


def unit(*v):
    return hash32(*v) / 4294967296.0


def smooth(t):
    return t * t * (3 - 2 * t)


def noise2(x, y, cell, salt):
    gx, gy = int(x // cell), int(y // cell)
    fx, fy = smooth((x - gx * cell) / cell), smooth((y - gy * cell) / cell)
    a, b = unit(gx, gy, salt), unit(gx + 1, gy, salt)
    c, d = unit(gx, gy + 1, salt), unit(gx + 1, gy + 1, salt)
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy


def fbm2(x, y, cell, salt, octaves=4):
    s, amp, norm = 0.0, 1.0, 0.0
    for o in range(octaves):
        s += amp * noise2(x, y, cell, salt + o)
        norm += amp
        amp *= 0.5
        cell /= 2
    return s / norm


def fbm1(x, cell, salt, octaves=4):
    return fbm2(x, 0.5, cell, salt, octaves)


def mix(a, b, t):
    return tuple(p + (q - p) * t for p, q in zip(a, b))


def clamp01(t):
    return 0.0 if t < 0 else 1.0 if t > 1 else t


def pixel(x, y):
    mountains = 62 + 90 * (fbm1(x, 64.0, 100) - 0.5)
    hills = 92 + 16 * fbm1(x, 48.0, 200, 3)
    # sky: a gradient, clouds, the sun's disc and halo
    if y < mountains:
        c = mix((62, 112, 196), (196, 216, 236), y / mountains)
        cloud = clamp01((fbm2(x * 0.7, y * 1.6, 40.0, 300, 5) - 0.52) * 4)
        c = mix(c, (248, 248, 250), cloud)
        dx, dy = x - 178.5, y - 26.5
        d2 = dx * dx + dy * dy
        c = mix(c, (255, 240, 190), clamp01(60.0 / (60.0 + d2)) * 0.9)
        if d2 < 81:
            c = mix(c, (255, 252, 230), clamp01((81 - d2) / 12))
    elif y < hills:
        shade = fbm2(x, y, 16.0, 400, 4)
        c = mix((92, 102, 128), (150, 156, 172), shade)
        c = mix(c, (238, 240, 246), clamp01((mountains + 6 - y) / 6) * clamp01((fbm1(x, 20.0, 450) - 0.45) * 3))
    else:
        depth = (y - hills) / (H - hills)
        c = mix((92, 136, 56), (48, 92, 28), depth)
        blade = unit(x, y, 500) - 0.5
        c = tuple(v + blade * 46 for v in c)
        stripe = fbm2(x * 3, y * 0.4, 6.0, 600, 2)
        c = mix(c, (130, 120, 60), clamp01((stripe - 0.6) * 3))
    # the house: wall, roof, windows with frames, door
    if 34 <= x < 82 and 76 <= y < 116:
        c = mix((206, 184, 152), (176, 150, 120), unit(x // 3, y // 2, 700) * 0.6)
        for wx, wy in ((40, 82), (66, 82), (40, 98), (66, 98)):
            if wx - 1 <= x < wx + 11 and wy - 1 <= y < wy + 9:
                c = (244, 244, 240)
                if wx <= x < wx + 10 and wy <= y < wy + 8 and x != wx + 5 and y != wy + 4:
                    c = mix((28, 38, 64), (90, 120, 160), (y - wy) / 8)
        if 54 <= x < 63 and 98 <= y < 116:
            c = (96, 52, 30) if x != 61 or y != 107 else (230, 200, 90)
    if 72 - (x - 30) * 0.5 <= y < 77 and 28 <= x < 88 and y >= 72 - (88 - x) * 0.5:
        c = (132, 42, 32) if (x + y) % 4 else (104, 30, 24)
    if 70 <= x < 75 and 50 <= y < 66:
        c = (90, 80, 78)
    # the ball, lit from the upper left
    dx, dy = x - 150.0, y - 124.0
    r2 = dx * dx + dy * dy
    if r2 < 144:
        nz = math.sqrt(144 - r2) / 12
        lit = clamp01((-dx * 0.5 - dy * 0.6 + nz * 12 * 0.62) / 12)
        c = mix((60, 10, 14), (236, 64, 52), lit)
        if lit > 0.92:
            c = mix(c, (255, 255, 255), (lit - 0.92) * 12)
    # the sign: black and white squares of 2 pixels on a post
    if 196 <= x < 216 and 98 <= y < 114:
        c = (250, 250, 250) if ((x - 196) // 2 + (y - 98) // 2) % 2 else (12, 12, 12)
    elif 205 <= x < 207 and 114 <= y < 132:
        c = (80, 60, 40)
    # the fence: posts every 7 pixels and two rails
    if 118 <= y < 140 and (x % 7 in (0, 1) or y in (123, 124, 133, 134)) and not (138 <= x < 163):
        c = (232, 228, 214) if x % 7 == 0 or y in (123, 133) else (180, 176, 164)
    # sensor noise and a vignette
    nx, ny = (x - W / 2) / (W / 2), (y - H / 2) / (H / 2)
    v = 1 - 0.18 * (nx * nx + ny * ny)
    return bytes(max(0, min(255, int(ch * v + (unit(x, y, 900 + k) - 0.5) * 9 + 0.5))) for k, ch in enumerate(c))


def picture():
    rows = bytearray(b"P6\n%d %d\n255\n" % (W, H))
    for y in range(H):
        for x in range(W):
            rows += pixel(x, y)
    return bytes(rows)


def run(cmd, env=None):
    subprocess.run(cmd, check=True, env=env)


def djpeg_differs(path, *opts):
    with tempfile.TemporaryDirectory() as t:
        a, b = os.path.join(t, "a.pnm"), os.path.join(t, "b.pnm")
        run(["djpeg", "-dct", "int", *opts, "-pnm", "-outfile", a, path])
        run(["djpeg", "-dct", "int", *opts, "-pnm", "-outfile", b, path], dict(os.environ, JSIMD_FORCENONE="1"))
        return open(a, "rb").read() != open(b, "rb").read()


def coarse(data, table, q):
    # the DC quantizer of 8-bit table `table` set to q: the scan, coded with
    # the old one, now dequantizes the brighter and darker blocks past the range
    data = bytearray(data)
    at = 2
    while data[at + 1] != 0xDA:
        size = data[at + 2] << 8 | data[at + 3]
        if data[at + 1] == 0xDB:
            j = at + 4
            while j < at + 2 + size:
                if data[j] == table:
                    data[j + 1] = q
                j += 1 + 64 * (2 if data[j] >> 4 else 1)
        at += 2 + size
    return bytes(data)


def seeds(out):
    os.makedirs(out, exist_ok=True)
    ppm = os.path.join(out, "photo.ppm")
    with open(ppm, "wb") as f:
        f.write(picture())
    jpg = os.path.join(out, "photo.jpg")
    run(["cjpeg", "-quality", "75", "-dct", "int", "-outfile", jpg, ppm])
    run(["cjpeg", "-quality", "75", "-dct", "fast", "-outfile", os.path.join(out, "photo_fast.jpg"), ppm])
    data = bytearray(open(jpg, "rb").read())
    sof = data.index(b"\xff\xc0")
    data[sof + 5:sof + 9] = (1).to_bytes(2, "big") + (36323).to_bytes(2, "big")
    with open(os.path.join(out, "close-codec-mcu-row"), "wb") as f:
        f.write(data)
    color = os.path.join(out, "idct_past_range_color")
    upsampled = os.path.join(out, "idct_past_range_upsampled")
    with open(color, "wb") as f:
        f.write(coarse(open(jpg, "rb").read(), 0, LUMA_DC))
    with open(upsampled, "wb") as f:
        f.write(coarse(open(jpg, "rb").read(), 1, CHROMA_DC))
    if not djpeg_differs(color, "-grayscale"):
        sys.exit("idct_past_range_color: SIMD and C agree on the luma")
    if djpeg_differs(upsampled, "-grayscale") or not djpeg_differs(upsampled):
        sys.exit("idct_past_range_upsampled: not a difference of the chroma alone")
    os.remove(ppm)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--seeds":
        if not shutil.which("cjpeg") or not shutil.which("djpeg"):
            sys.exit("--seeds needs cjpeg and djpeg")
        seeds(sys.argv[2])
    elif len(sys.argv) == 2:
        with open(sys.argv[1], "wb") as f:
            f.write(picture())
    else:
        sys.exit("usage: test_photo.py <out.ppm> | --seeds <dir>")
