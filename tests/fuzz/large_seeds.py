#!/usr/bin/env python3
# The large seeds of the harnesses (DESIGN 562: libFuzzer saw inputs of at
# most 4 KB): 64 KB to 1 MB each, compressible text next to high-entropy
# noise, long repeats, deep nesting within the formats' limits, written to
# tests/<module>/fuzz/seeds/<harness>/large-<what>. run.sh leaves the
# large-* seeds out of its default -max_len and reads them whole under
# SGCL_FUZZ_MAX_LEN=1048576. Deterministic (a fixed PRNG): a second run
# writes the same bytes. The streams of other formats are made by their
# reference tools (brotli, bzip2, lz4, xz, zstd, gzip, cwebp, ffmpeg),
# which the tests use as oracles already; a missing tool skips its seeds.
#
#   python3 -I tests/fuzz/large_seeds.py [module...]
import os
import random
import struct
import subprocess
import sys
import tarfile
import io
import zipfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
KB = 1024

WORDS = ("the of and to in is was that for on are with as his they be at one have this from or had by "
         "word but what some we can out other were all there when up use your how said an each she which "
         "do their time if will way about many then them write would like so these her long make thing see "
         "him two has look more day could go come did number sound no most people my over know water than "
         "call first who may down side been now find any new work part take get place made live where after "
         "back little only round man year came show every good me give our under name very through just form "
         "zażółć gęślą jaźń Grüße naïve café 東京 данные ελληνικά").split()


def rng(tag):
    return random.Random(tag)


def text(n, tag="text"):
    r = rng(tag)
    out = []
    size = 0
    line = 0
    while size < n:
        w = r.choice(WORDS)
        line += len(w) + 1
        if line > 72:
            w += ".\n" if r.random() < 0.3 else "\n"
            line = 0
        else:
            w += " "
        b = w.encode()
        out.append(b)
        size += len(b)
    return b"".join(out)[:n].decode("utf-8", "ignore").encode()   # cut at a whole character


def noise(n, tag="noise"):
    return rng(tag).randbytes(n)


def repeats(n, tag="repeats"):
    # long runs of one byte, short periods, a long period: the matches and
    # runs of every length a coder has a path for
    r = rng(tag)
    out = bytearray()
    while len(out) < n:
        k = r.choice((1, 2, 3, 7, 64, 255, 4093))
        unit = r.randbytes(k)
        out += unit * (r.randint(16, 70000) // k + 1)
    return bytes(out[:n])


def mixed(n, tag="mixed"):
    # chunks of 16 KB, text and repeats in turn, with 64 KB of noise in four
    # chunks spread over them (a third of n when n is under 192 KB): the
    # high-entropy part the coders' paths of raw literals and incompressible
    # blocks need, the rest compressible (and small in the repository)
    chunks = (n + 16 * KB - 1) // (16 * KB)
    noisy = min(4, chunks // 3) if n >= 192 * KB else chunks // 3
    every = max(1, chunks // max(1, noisy))
    out = bytearray()
    made = 0
    for i in range(chunks):
        if made < noisy and i % every == every // 2:
            out += noise(16 * KB, f"{tag}{i}")
            made += 1
        else:
            out += (text if i % 2 else repeats)(16 * KB, f"{tag}{i}")
    return bytes(out[:n])


def tool(*args, data=b""):
    try:
        return subprocess.run(args, input=data, capture_output=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"  skipped ({args[0]}: {e})", file=sys.stderr)
        return None


def deflate_raw(data, level):
    # a raw stream whose last byte is 0x00 (a sync flush, then the final
    # empty block of fixed codes, 03 00): the inflate harness's last byte
    # picks pieces of 1 byte and the plain DEFLATE road
    c = zlib.compressobj(level, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush(zlib.Z_SYNC_FLUSH) + c.flush(zlib.Z_FINISH)


def crc32c(data):
    table = crc32c.table
    if table is None:
        table = []
        for i in range(256):
            c = i
            for _ in range(8):
                c = (c >> 1) ^ 0x82F63B78 if c & 1 else c >> 1
            table.append(c)
        crc32c.table = table
    c = 0xFFFFFFFF
    for b in data:
        c = table[(c ^ b) & 0xFF] ^ (c >> 8)
    return c ^ 0xFFFFFFFF


crc32c.table = None


def snappy_framed_uncompressed(data):
    # the framing format's stream identifier, then chunks of uncompressed
    # data (type 0x01) of 64 KB, each with its masked CRC-32C
    out = bytearray(b"\xff\x06\x00\x00sNaPpY")
    for at in range(0, len(data), 65536):
        piece = data[at:at + 65536]
        c = crc32c(piece)
        masked = (((c >> 15) | (c << 17)) + 0xA282EAD8) & 0xFFFFFFFF
        body = struct.pack("<I", masked) + piece
        out += b"\x01" + struct.pack("<I", len(body))[:3] + body
    return bytes(out)


def tar_of(entries, mode="w"):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode=mode, format=tarfile.PAX_FORMAT) as t:
        for name, data in entries:
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mtime = 1700000000
            t.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def zip_of(entries):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        for name, data, method in entries:
            info = zipfile.ZipInfo(name, (2023, 11, 14, 22, 13, 20))
            info.compress_type = method
            z.writestr(info, data)
    return buf.getvalue()


SEEDS = {}


def seeds(module, harness):
    def register(f):
        SEEDS.setdefault(module, []).append((harness, f))
        return f
    return register


# --- compress ----------------------------------------------------------------

@seeds("compress", "inflate")
def _inflate():
    return {
        "large-mixed-level6": deflate_raw(mixed(256 * KB, "inflate"), 6),
        "large-repeats-level1": deflate_raw(repeats(1024 * KB, "inflate-r") + text(64 * KB), 1),
        "large-stored": deflate_raw(mixed(192 * KB, "inflate-s"), 0),
    }


@seeds("compress", "deflater")
def _deflater():
    # byte 0: the level (index into 0..9, huffman only) and bit 7 filtered;
    # byte 1: the piece (1 + 2 x low 7 bits) and bit 7 a flush every 4th
    return {
        "large-mixed-level6": bytes([6, 0x7F]) + mixed(256 * KB, "deflater"),
        "large-repeats-filtered-flushes": bytes([0x80 | 9, 0x85]) + repeats(256 * KB, "deflater-r") + text(64 * KB),
        "large-huffman-only-pieces": bytes([10, 0x00]) + mixed(192 * KB, "deflater-h"),
    }


@seeds("compress", "brotli")
def _brotli():
    out = {
        # byte 0: quality % 12, byte 1: window 10 + % 15 and bit 7 a flush
        "large-data-q4-w22": bytes([4, 12]) + mixed(256 * KB, "brotli"),
        "large-data-q11-flushes": bytes([11, 0x80 | 12]) + mixed(96 * KB, "brotli-11"),
    }
    s = tool("brotli", "-c", "-q", "5", "-w", "22", data=mixed(384 * KB, "brotli-s"))
    if s:
        out["large-stream-q5"] = s
    s = tool("brotli", "-c", "-q", "11", "-w", "24", data=repeats(1024 * KB, "brotli-r") + text(128 * KB))
    if s:
        out["large-stream-repeats-q11"] = s
    return out


@seeds("compress", "bzip2")
def _bzip2():
    out = {
        # byte 0: level 1 + % 9, bit 7 a flush
        "large-data-level9-runs": bytes([8]) + repeats(384 * KB, "bzip2-r") + text(128 * KB),
        "large-data-level7-flush": bytes([0x84]) + mixed(192 * KB, "bzip2"),
    }
    s = tool("bzip2", "-c", "-9", data=mixed(256 * KB, "bzip2-s"))
    if s:
        out["large-stream"] = s
    return out


@seeds("compress", "lz4")
def _lz4():
    out = {"large-data-level3": bytes([2, 0]) + mixed(256 * KB, "lz4")}
    s = tool("lz4", "-c", "-9", "-BD", "--content-size", data=mixed(256 * KB, "lz4-s"))
    if s:
        out["large-frame-hc-linked"] = s
    s = tool("lz4", "-c", "-1", "-B4", "-BX", data=repeats(1024 * KB, "lz4-r"))
    if s:
        out["large-frame-repeats-checksums"] = s
    return out


@seeds("compress", "lzma")
def _lzma():
    out = {}
    s = tool("xz", "-c", "--format=lzma", "-6", data=mixed(256 * KB, "lzma"))
    if s:
        out["large-mixed"] = s
    s = tool("xz", "-c", "--format=lzma", "--lzma1=preset=0,lc=4,lp=0,pb=0", data=repeats(1024 * KB, "lzma-r") + text(64 * KB))
    if s:
        out["large-repeats-lc4"] = s
    return out


@seeds("compress", "xz")
def _xz():
    out = {}
    s = tool("xz", "-c", "-6", "--check=crc64", data=mixed(256 * KB, "xz"))
    if s:
        out["large-mixed"] = s
    s = tool("xz", "-c", "--check=sha256", "--block-size=65536", "--arm64", "--lzma2=preset=1", data=text(256 * KB, "xz-t"))
    if s:
        out["large-blocks-filter-sha256"] = s
    s = tool("xz", "-c", "--delta=dist=4", "--lzma2=preset=0", data=repeats(1024 * KB, "xz-r"))
    if s:
        out["large-delta-repeats"] = s
    return out


@seeds("compress", "zstd")
def _zstd():
    out = {
        # byte 0: the level (index, 3 is level 4), byte 1: the options
        "large-data-level4": bytes([3, 0]) + mixed(256 * KB, "zstd"),
    }
    s = tool("zstd", "-c", "-q", "-6", data=mixed(256 * KB, "zstd-s"))
    if s:
        out["large-frame"] = s
    return out


@seeds("compress", "zstd_decode")
def _zstd_decode():
    out = {}
    s = tool("zstd", "-c", "-q", "-19", "--check", data=mixed(384 * KB, "zstd-d"))
    if s:
        out["large-frame-19"] = s
    a = tool("zstd", "-c", "-q", "-1", "--no-check", data=repeats(1024 * KB, "zstd-r"))
    b = tool("zstd", "-c", "-q", "--ultra", "-22", data=text(256 * KB, "zstd-t"))
    if a and b:
        out["large-two-frames"] = a + b
    return out


@seeds("compress", "snappy")
def _snappy():
    return {
        "large-framed-uncompressed": snappy_framed_uncompressed(mixed(256 * KB, "snappy")),
        # byte 0: bit 0 a flush between pieces
        "large-data": bytes([1]) + mixed(256 * KB, "snappy-d") + bytes([7]),
    }


@seeds("compress", "ppmd")
def _ppmd():
    # byte 0: order 2 + % 63, byte 1: memory 2 KiB << % 10, byte 2: pieces
    return {
        "large-text-order6-1m": bytes([4, 9, 40]) + text(192 * KB, "ppmd"),
        "large-mixed-order64-small-memory": bytes([62, 3, 5]) + mixed(128 * KB, "ppmd-m"),
    }


@seeds("compress", "tar")
def _tar():
    return {
        "large-entries": tar_of([("big/mixed.bin", mixed(256 * KB, "tar"))] +
                                [(f"many/{i:04}.txt", text(97 + i, f"tar{i}")) for i in range(200)]),
    }


@seeds("compress", "tar_wrapped")
def _tar_wrapped():
    plain = tar_of([("a/mixed.bin", mixed(256 * KB, "tarw")), ("a/text.txt", text(128 * KB, "tarw-t"))])
    out = {}
    for name, args in (("gzip", ("gzip", "-c", "-6")), ("xz", ("xz", "-c", "-3")), ("zstd", ("zstd", "-c", "-q", "-3"))):
        s = tool(*args, data=plain)
        if s:
            out[f"large-tar-{name}"] = s
    return out


@seeds("compress", "zip")
def _zip():
    # the source-* seeds feed the harness's open through an io::random_source
    # of the input (DESIGN 790), against from(bytes): a stored entry read in
    # many reads of the source, a central directory past the opener's piece
    # of 256 KB (5000 records), and the data cut away under a whole end record
    stored = zip_of([("big.bin", mixed(288 * KB, "zip-src"), zipfile.ZIP_STORED),
                     ("text.txt", text(20 * KB, "zip-src-t"), zipfile.ZIP_DEFLATED)])
    return {
        "large-entries": zip_of([("mixed.bin", mixed(192 * KB, "zip"), zipfile.ZIP_DEFLATED),
                                 ("stored.txt", text(128 * KB, "zip-t"), zipfile.ZIP_STORED),
                                 ("runs.bin", repeats(512 * KB, "zip-r"), zipfile.ZIP_DEFLATED)]),
        "large-source-stored": stored,
        "large-source-directory": zip_of([("d/e%05d.txt" % i, b"entry %d" % i, zipfile.ZIP_DEFLATED) for i in range(5000)]),
        "large-source-cut": stored[:len(stored) // 2] + stored[-22:],
    }


@seeds("compress", "writers")
def _writers():
    # byte 0: the format (0 deflate, 1 gzip, 3 lzma, 4 xz), 1: the level, 2:
    # the flags (flushes; lzma's dictionary, lc, lp; xz's check, filter), 3..6:
    # the pieces (1 + 8 x byte)
    return {
        "large-gzip-flushes": bytes([1, 6, 0x55, 255, 3, 128, 17]) + mixed(192 * KB, "writers-g"),
        "large-lzma-lc3": bytes([3, 1, 0x1C, 200, 255, 9, 64]) + mixed(192 * KB, "writers-l"),
        "large-xz-sha256-arm64": bytes([4, 0x31, 0x38, 255, 255, 1, 100]) + text(128 * KB, "writers-x") + repeats(64 * KB, "writers-xr"),
    }


# --- codec -------------------------------------------------------------------

def ffmpeg(src, *out_args, frames=1, fmt=None):
    # a picture of ffmpeg's test sources (testsrc2: gradients, text, sharp
    # edges, and a moving part between frames), encoded as out_args say
    args = ["ffmpeg", "-v", "error", "-f", "lavfi", "-i", src, "-frames:v", str(frames)]
    args += list(out_args)
    args += ["-f", fmt or "image2pipe", "-"]
    return tool(*args)


def png_chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))


def adam7_png(w, h):
    # an interlaced RGBA 8 PNG (ffmpeg writes none): a gradient with a
    # noisy square, every filter type in turn over the passes' rows, the
    # data in IDAT chunks of 8 KB
    r = rng("adam7")
    pix = bytearray()
    for y in range(h):
        for x in range(w):
            if 64 <= x < 192 and 64 <= y < 192:
                pix += r.randbytes(4)
            else:
                pix += bytes(((x * 255) // w, (y * 255) // h, (x ^ y) & 255, 255))
    passes = ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2))
    raw = bytearray()
    row_no = 0
    for x0, y0, dx, dy in passes:
        prev = None
        for y in range(y0, h, dy):
            row = bytearray()
            for x in range(x0, w, dx):
                row += pix[(y * w + x) * 4:(y * w + x) * 4 + 4]
            if not row:
                continue
            f = row_no % 5
            row_no += 1
            out = bytearray(len(row))
            for i in range(len(row)):
                a = row[i - 4] if i >= 4 else 0
                b = prev[i] if prev else 0
                c = prev[i - 4] if prev and i >= 4 else 0
                if f == 0:
                    pr = 0
                elif f == 1:
                    pr = a
                elif f == 2:
                    pr = b
                elif f == 3:
                    pr = (a + b) // 2
                else:
                    pp = a + b - c
                    pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                    pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                out[i] = (row[i] - pr) & 255
            raw += bytes([f]) + out
            prev = row
    data = zlib.compress(bytes(raw), 9)
    png = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 1))
    for at in range(0, len(data), 8192):
        png += png_chunk(b"IDAT", data[at:at + 8192])
    return png + png_chunk(b"IEND", b"")


def radiance_rle(w, h):
    # Radiance HDR with new-style run-length scanlines: runs and literal
    # stretches in every channel
    r = rng("hdr")
    out = bytearray(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\nEXPOSURE=1.0\n\n" + f"-Y {h} +X {w}\n".encode())
    for y in range(h):
        out += bytes([2, 2, w >> 8, w & 255])
        for ch in range(4):
            vals = [((x * 7 + y * (ch + 1)) // 16) & 255 if ch < 3 else 128 + (y % 4) for x in range(w)]
            if y % 3 == 0:
                vals[w // 2:w // 2 + 40] = r.randbytes(40)
            x = 0
            while x < w:
                run = 1
                while x + run < w and run < 127 and vals[x + run] == vals[x]:
                    run += 1
                if run >= 4:
                    out += bytes([128 + run, vals[x]])
                    x += run
                else:
                    lit = []
                    while x < w and len(lit) < 128:
                        if x + 3 < w and vals[x] == vals[x + 1] == vals[x + 2] == vals[x + 3]:
                            break
                        lit.append(vals[x])
                        x += 1
                    out += bytes([len(lit)]) + bytes(lit)
    return bytes(out)


@seeds("codec", "png_decode")
def _png_decode():
    out = {"large-adam7-rgba8": adam7_png(512, 384)}
    s = ffmpeg("testsrc2=size=1024x768", "-pix_fmt", "rgba64be", "-c:v", "png", "-pred", "mixed")
    if s:
        out["large-rgba16-mixed-filters"] = s
    s = ffmpeg("testsrc2=size=2048x1024", "-pix_fmt", "pal8", "-c:v", "png")
    if s:
        out["large-palette"] = s
    return out


@seeds("codec", "jpeg_decode")
def _jpeg_decode():
    out = {}
    ppm = ffmpeg("testsrc2=size=1024x768", "-pix_fmt", "rgb24", "-c:v", "ppm")
    if ppm:
        for name, args in (("progressive-restarts", ("-progressive", "-restart", "3", "-quality", "85")),
                           ("baseline-444-optimized", ("-sample", "1x1", "-optimize", "-quality", "95")),
                           ("progressive-gray", ("-progressive", "-grayscale", "-quality", "70"))):
            s = tool("/opt/homebrew/opt/jpeg-turbo/bin/cjpeg", *args, data=ppm)
            if s:
                out[f"large-{name}"] = s
    return out


@seeds("codec", "gif_decode")
def _gif_decode():
    s = ffmpeg("testsrc2=size=320x240:rate=10", "-c:v", "gif", "-loop", "0", frames=12, fmt="gif")
    return {"large-animation": s} if s else {}


@seeds("codec", "apng_frames")
def _apng_frames():
    # byte 0: the format asked for (13: the file's own)
    s = ffmpeg("testsrc2=size=256x192:rate=10", "-c:v", "apng", "-plays", "0", frames=10, fmt="apng")
    return {"large-animation": bytes([13]) + s} if s else {}


@seeds("codec", "webp_decode")
def _webp_decode():
    out = {}
    png = ffmpeg("testsrc2=size=1024x768", "-pix_fmt", "rgba", "-c:v", "png")
    if png:
        for name, args in (("lossy-alpha", ("-q", "80", "-alpha_q", "60")), ("lossless", ("-lossless", "-z", "6"))):
            s = tool("sh", "-c", "f=$(mktemp); cat > $f; cwebp -quiet " + " ".join(args) + " $f -o -; rm -f $f", data=png)
            if s:
                out[f"large-{name}"] = s
    return out


@seeds("codec", "hdr_decode")
def _hdr_decode():
    # byte 0: 0 the HDR decoder, the file's own format
    return {"large-rle": bytes([0]) + radiance_rle(512, 256)}


@seeds("codec", "exr_decode")
def _exr_decode():
    # byte 0: 13 the file's own format, read by exr::decode
    out = {}
    for name, comp in (("zip", "zip16"), ("rle", "rle")):
        s = ffmpeg("testsrc2=size=320x240", "-pix_fmt", "gbrapf32le", "-c:v", "exr", "-compression", comp, fmt="image2pipe")
        if s:
            out[f"large-{name}"] = bytes([13]) + s
    return out


@seeds("codec", "formats_decode")
def _formats_decode():
    # byte 0: 0 BMP, 1 TIFF, 3 QOI, 4 PNM
    out = {}
    for name, which, size, args in (("bmp", 0, "320x240", ("-pix_fmt", "bgra", "-c:v", "bmp")),
                                    ("tiff-deflate", 1, "1024x1000", ("-pix_fmt", "rgb24", "-c:v", "tiff", "-compression_algo", "deflate")),
                                    ("tiff-lzw-16", 1, "800x600", ("-pix_fmt", "rgb48le", "-c:v", "tiff", "-compression_algo", "lzw")),
                                    ("qoi", 3, "1024x768", ("-pix_fmt", "rgba", "-c:v", "qoi")),
                                    ("pam", 4, "320x240", ("-pix_fmt", "rgba", "-c:v", "pam"))):
        s = ffmpeg(f"testsrc2=size={size}", *args)
        if s:
            out[f"large-{name}"] = bytes([which]) + s
    return out


@seeds("codec", "jxl_decode")
def _jxl_decode():
    png = ffmpeg("testsrc2=size=1024x768", "-pix_fmt", "rgb24", "-c:v", "png")
    if not png:
        return {}
    s = tool("sh", "-c", "d=$(mktemp -d); f=$d/in.png; g=$d/out.jxl; cat > $f; cjxl --quiet -d 1 $f $g && cat $g; rm -f $f $g; rmdir $d", data=png)
    return {"large-lossy": s} if s else {}


# ---- txt (close-txt: the harnesses read inputs up to 1 MB since) ----
def _md_doc(n, tag):
    r = rng(tag)
    out = []
    size = 0
    while size < n:
        k = r.randrange(8)
        if k == 0:
            b = "#" * r.randint(1, 6) + " " + text(60, tag + str(size)).decode().replace("\n", " ") + "\n\n"
        elif k == 1:
            b = "".join(f"- item *{w}* and **{w}**\n" for w in r.sample(WORDS, 8)) + "\n"
        elif k == 2:
            cols = r.randint(2, 6)
            b = "|" + "|".join(r.sample(WORDS, cols)) + "|\n|" + "|".join("-" * 3 for _ in range(cols)) + "|\n"
            b += "".join("|" + "|".join(r.sample(WORDS, r.randint(1, cols))) + "|\n" for _ in range(r.randint(1, 20))) + "\n"
        elif k == 3:
            b = "```cpp\n" + text(300, tag + "c" + str(size)).decode() + "\n```\n\n"
        elif k == 4:
            b = "> " + "\n> ".join(r.sample(WORDS, 6)) + "\n\n"
        elif k == 5:
            b = f"[{r.choice(WORDS)}](https://example.com/{r.choice(WORDS)} \"t\") <b>x</b> `code` ~~del~~ www.x.org\n\n"
        else:
            b = text(400, tag + "p" + str(size)).decode() + "\n\n"
        out.append(b)
        size += len(b.encode())
    return "".join(out).encode()[:n].decode("utf-8", "ignore").encode()


def _html_doc(n, tag):
    r = rng(tag)
    names = ("div", "p", "span", "b", "i", "a", "table", "tr", "td", "ul", "li", "svg", "math", "template", "em", "font")
    out = ["<!DOCTYPE html><html><head><title>t</title></head><body>"]
    size = 0
    depth = 0
    while size < n:
        k = r.randrange(5)
        if k == 0 or depth == 0:
            nm = r.choice(names)
            b = f"<{nm} id=x{size} class='c {r.choice(WORDS)}'>"
            depth += 1
        elif k == 1:
            b = f"</{r.choice(names)}>"
            depth -= 1
        elif k == 2:
            b = text(120, tag + str(size)).decode().replace("<", "&lt;")
        elif k == 3:
            b = "&amp;&nbsp;&#x41;<!-- c -->"
        else:
            b = "<p>" + r.choice(WORDS) + "<b><i>" + r.choice(WORDS)
        out.append(b)
        size += len(b.encode())
    return "".join(out).encode()[:n].decode("utf-8", "ignore").encode()


@seeds("txt", "markdown")
def _markdown():
    return {"large-document": bytes([0x3F]) + _md_doc(192 * KB, "md"),
            "large-tables-wide": bytes([0x01]) + ("|" + "a|" * 300 + "\n|" + "-|" * 300 + "\n" + "x\n" * 20000).encode()}


@seeds("txt", "html")
def _html():
    return {"large-document": bytes([0x00]) + _html_doc(192 * KB, "html"),
            "large-sanitize": bytes([0x80]) + _html_doc(128 * KB, "html-s")}


@seeds("txt", "css")
def _css():
    return {"large-document": b"div > p.c ~ span, ul li:nth-child(2n+1), a[id^=x1]:not(.c)\0" + _html_doc(192 * KB, "css")}


@seeds("txt", "html_stencil")
def _html_stencil():
    body = "".join(f"<p class=\"{{{{.c}}}}\">{{{{.t}}}} {w}</p>\n" for w in WORDS) * 40
    return {"large-template": bytes([0x00]) + body.encode()}


@seeds("txt", "stencil")
def _stencil():
    body = "{{ range .xs }}[{{ . }}]{{ end }} {{ .n }} {{ .s | upper }}\n" + text(128 * KB, "stencil").decode()
    return {"large-template": bytes([0x00]) + body.encode()}


@seeds("txt", "stencil_set")
def _stencil_set():
    page = "{{ define \"content\" }}" + text(96 * KB, "stencil-set").decode() + "{{ end }}{{ template \"layout\" . }}"
    layout = "<main>{{ block \"content\" . }}d{{ end }}</main>{{ range .xs }}{{ template \"_p\" . }}{{ end }}"
    files = "page\x1f" + page + "\x1elayout\x1f" + layout + "\x1e_p\x1f<i>{{ . }}</i>"
    return {"large-set": bytes([0x01]) + files.encode()}


@seeds("txt", "css_sheet")
def _css_sheet():
    r = rng("css-sheet")
    rules = "".join(f".c{k} > p, #i{k}:hover {{ color: #{r.randrange(1 << 24):06x}; margin: 0px {r.random():.2f}em; "
                    f"background: url(\"a{k}.png\") }}\n@media (min-width: {k}px) {{ .m{k} {{ x: y }} }}\n"
                    for k in range(1600))
    return {"large-sheet": rules.encode()[:192 * KB] + noise(16 * KB, "css-sheet-noise")}


@seeds("txt", "html_text")
def _html_text():
    return {"large-page": bytes([0x01]) + _html_doc(192 * KB, "html-text")}


@seeds("txt", "transform_rules")
def _transform_rules():
    r = rng("rules")
    rules = "".join(f"{w} > {w[::-1]} ;\n" for w in r.choices(WORDS, k=6000))
    return {"large-rules": (":: [:L:] ;\n:: NFD (NFC) ;\n" + rules).encode()[:128 * KB]}


@seeds("txt", "transliterate")
def _transliterate():
    return {"large-text": bytes([0x00]) + mixed(128 * KB, "translit")}


@seeds("txt", "tab_writer")
def _tab_writer():
    r = rng("tab")
    lines = "".join("\t".join(r.sample(WORDS, r.randint(1, 6))) + "\n" for _ in range(20000))
    return {"large-columns": bytes([0x40, 0x00, 0x05]) + lines.encode()[:128 * KB]}


@seeds("txt", "multi_search")
def _multi_search():
    pats = b"\0".join(w.encode() for w in WORDS[:15]) + b"\0"
    return {"large-text": bytes([0]) + pats + text(192 * KB, "ms"),
            "large-patterns": bytes([1]) + noise(32 * KB, "msp")[:32 * KB].replace(b"\0", b"\2") + b"\0" + mixed(128 * KB, "mst")}


@seeds("txt", "regex")
def _regex():
    return {"large-text": bytes([3]) + rb"(\w+)\s+(\d*)|[A-Z][a-z]+(?:ing|ed)\b" + b"\0" + text(192 * KB, "rx"),
            "large-pattern": bytes([0]) + b"|".join(w.encode() for w in WORDS) * 20 + b"\0" + text(64 * KB, "rxp")}


@seeds("txt", "regex_set")
def _regex_set():
    return {"large-text": rb"\d{3}-\d{4}" + b"\0" + rb"(?i)water" + b"\0" + rb"^the" + b"\0" + text(192 * KB, "rs")}


@seeds("txt", "diff")
def _diff():
    a = text(96 * KB, "diff-a")
    b = bytearray(a)
    r = rng("diff-b")
    for _ in range(200):
        at = r.randrange(len(b))
        b[at:at + r.randint(0, 40)] = text(r.randint(0, 60), f"diff-{at}")
    out = {}
    for name, mode in (("lines", 0x00), ("chars", 0x04), ("merge", 0xC0)):
        out[f"large-{name}"] = bytes([mode]) + a + b"\0" + bytes(b) + (b"\0" + a if mode == 0xC0 else b"")
    return out


@seeds("txt", "distance")
def _distance():
    return {"large-long-short": bytes([0x00]) + text(192 * KB, "dist") + b"\0" + text(80, "dist-b"),
            "large-bytes": bytes([0x01]) + noise(128 * KB, "dist-n").replace(b"\0", b"\1") + b"\0" + noise(200, "dist-nb").replace(b"\0", b"\1")}


@seeds("txt", "number_parse")
def _number_parse():
    return {"large-digits": bytes([0x10]) + b"1" * (128 * KB) + b".5E-99999"}


@seeds("txt", "layout")
def _layout():
    return {"large-segments": bytes([1]) + text(192 * KB, "seg"),
            "large-bidi": bytes([2]) + (text(64 * KB, "bidi") + "שלום עולם مرحبا ".encode() * 4000)}


@seeds("txt", "fuzzy")
def _fuzzy():
    return {"large-text": bytes([1]) + b"wtr\0" + text(192 * KB, "fz")}


@seeds("txt", "search")
def _search():
    # the worst text of the walk (a run and a pattern of half of it closed by
    # another letter) for the fold and the collation, and words with
    # characters that fold or decompose to more than one
    return {"large-run-fold": bytes([0]) + b"a" * 4096 + b"b\0" + b"a" * (192 * KB),
            "large-run-collated": bytes([2]) + b"a" * 200 + b"b\0" + b"a" * (96 * KB),
            "large-text": bytes([1]) + "Straße naïve".encode() + b"\0" + text(192 * KB, "search"),
            # the most elements and code points a byte: U+FDFA weighs as the
            # 18 letters and spaces of its decomposition, U+0390 folds to 3
            "large-ligatures-collated": bytes([2]) + "\ufdfa\ufdfa".encode() + b"\0" + "\ufdfa".encode() * (64 * KB),
            "large-folds-fold": bytes([0]) + "\u0390\u0390\u0390".encode() + b"\0" + "\u0390".encode() * (96 * KB),
            "large-decomposed-normalized": bytes([1]) + "\u1f82\u1f82".encode() + b"\0" + "\u1f82".encode() * (64 * KB)}


@seeds("txt", "messages")
def _messages():
    po = "".join(f'msgid "{w} {i}"\nmsgstr "{w.upper()} {i}"\n\n' for i, w in enumerate(WORDS * 400))
    return {"large-po": bytes([0]) + po.encode()[:192 * KB],
            "large-message": bytes([3]) + ("{n, plural, one {# item} other {# items}} {who} " * 4000).encode()}


@seeds("txt", "txt_icu")
def _txt_icu():
    return {"large-normalize": bytes([0]) + text(128 * KB, "icu"),
            "large-case": bytes([1]) + text(128 * KB, "icu-c")}


@seeds("txt", "cldr")
def _cldr():
    return {"large-number": bytes([1]) + ("1 234 567,89 " * 20000).encode(),
            "large-locale": bytes([0]) + ("en-Latn-US-u-ca-gregory-" * 10000).encode()}


# --- encoding ----------------------------------------------------------------

@seeds("encoding", "xml_stream")
def _xml_stream():
    # a header (xml_stream_fuzz.cpp: byte 0 the number of piece sizes less
    # one and max_depth 4 in bit 3, then the sizes: b + 1 bytes below 192,
    # else (b - 191) KB), then the document: a long text, many small
    # elements, noise in a CDATA section (an error where the UTF-8 breaks),
    # UTF-16 and ISO-8859-2 transcoded, nesting to 500 levels, a long comment
    # and a long attribute value
    pieces = bytes([2, 199, 4, 255])       # 8 KB, 5 bytes, 64 KB
    small = bytes([1, 0x0F, 0xC4])         # 16 bytes, 5 KB
    many = b"".join(b"<i n='%d'>%s</i>" % (i, w) for i, w in
                    enumerate(text(160 * KB, "xm").split()))
    deep = b"".join(b"<e%d>%s" % (i % 7, text(512, f"xd{i}")) for i in range(500))
    deep += b"".join(b"</e%d>" % (i % 7) for i in reversed(range(500)))
    first = b"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_"
    rest = first + b"0123456789.-"
    names = [bytes([a]) for a in first] + [bytes([a, b]) for a in first for b in rest]
    names += [bytes([a, b, c]) for a in first for b in rest for c in rest]
    names = names[:20000]
    return {"large-text": pieces + b"<doc>" + text(512 * KB, "xt") + b"</doc>",
            "large-many": small + b"<r>" + many + b"</r>",
            "large-cdata-noise": pieces + b"<r>" + text(64 * KB, "xc") + b"<![CDATA[" + noise(64 * KB, "xn") + b"]]></r>",
            "large-utf16": small + ("﻿<r a='é'>" + text(256 * KB, "xu").decode() + "</r>").encode("utf-16-le"),
            "large-latin2": pieces + b"<?xml version='1.0' encoding='ISO-8859-2'?><r>" +
                            text(256 * KB, "xl").decode().encode("iso-8859-2", "replace") + b"</r>",
            "large-deep": small + deep,
            "large-comment-attr": pieces + b"<r a='" + text(300 * KB, "xa") + b"'><!--" +
                                  text(300 * KB, "xk").replace(b"-", b" ") + b"--></r>",
            # one start tag of 20 000 namespace declarations and 20 000
            # attributes in them, the names as short as they go: the
            # densest attribute lists (memory_bounds.txt, encoding/xml_stream)
            "large-attributes": small + b"<a" + b"".join(b" xmlns:%s='u%s'" % (n, n) for n in names) +
                                b"".join(b" %s:x=''" % n for n in names) + b"/>"}


# ---- txt and encoding, the Asian languages (c1-g15, DESIGN 538 [25] [27]) ----
CJK_WORDS = ("日本語 の テキスト です カタカナ ｱｲｳｴｵ ひらがな 東京 中文 汉字 繁體字 한국어 문장 ภาษาไทย ລາວ "
             "ភាសាខ្មែរ မြန်မာ ¥ € 😀 一 丂 the water").split()


def cjk_text(n, tag):
    r = rng(tag)
    out, size = [], 0
    while size < n:
        w = r.choice(CJK_WORDS) + r.choice(("", "", " ", "。", "\n"))
        out.append(w)
        size += len(w.encode())
    return "".join(out)


def _encoded(text, codec):
    return text.encode(codec, errors="replace")


# byte 0 of encoding_fuzz.cpp: the encoding (34 + its place among the multi
# byte ones in the enum), the pieces 1 + (byte 0 >> 5) bytes, times one more
# a 4 KB of the input
@seeds("txt", "encoding")
def _encoding():
    t = cjk_text(160 * KB, "enc")
    return {"large-sjis": bytes([34]) + _encoded(t, "shift_jis"),
            "large-iso2022jp": bytes([36]) + _encoded(t, "iso2022_jp"),
            "large-gb18030": bytes([38]) + _encoded(t, "gb18030"),
            "large-big5": bytes([39]) + _encoded(t, "big5"),
            "large-euckr-noise": bytes([40]) + _encoded(t[:40000], "euc_kr") + noise(96 * KB, "enc-n"),
            "large-utf8-mixed": bytes([0]) + mixed(192 * KB, "enc-m")}


# byte 0 of segment_fuzz.cpp: odd, the text as it stands; even, every byte
# an index into its alphabet
@seeds("txt", "segment")
def _segment():
    return {"large-text": bytes([1]) + cjk_text(192 * KB, "seg").encode(),
            "large-alphabet": bytes([0]) + noise(128 * KB, "seg-a")}


@seeds("encoding", "xml_cjk")
def _xml_cjk():
    # xml_cjk_fuzz.cpp: byte 0 the number of piece sizes less one and the
    # encoding in bits 3-5, the sizes (b + 1 bytes below 192, else (b - 191)
    # KB), then the document after its declaration, in that encoding
    body = "<doc>" + "".join(f"<p n='{i}'>{cjk_text(300, f'x{i}')}</p>" for i in range(400)) + "</doc>"
    out = {}
    for i, codec in enumerate(("shift_jis", "euc_jp", "iso2022_jp", "gbk", "gb18030", "big5", "euc_kr")):
        out[f"large-{codec}"] = bytes([2 | (i << 3), 199, 4, 255]) + _encoded(body, codec)
    return out


# --- inputs of the harnesses that took at most 2-64 KB before fuzz-caps -----

@seeds("core", "text")
def _core_text():
    # mode 0: UTF-8 walked (text of 2- to 3-byte characters, noise between);
    # mode 1: UTF-16 units; mode 68 (% 3 == 2, base 10, double): digits
    return {"large-utf8": bytes([0]) + text(192 * KB, "ct") + noise(16 * KB, "ctn") + text(64 * KB, "ct2"),
            "large-utf16": bytes([1]) + mixed(128 * KB, "cu"),
            "large-digits": bytes([68, 10]) + b"1" * (128 * KB) + b".5e-99999"}


@seeds("core", "string_builder")
def _core_string_builder():
    # operations of tests/core/fuzz/string_builder_fuzz.cpp: a byte (case << 1
    # | builder, bit 7 a variant) and its arguments; case 0 a character, 2 a
    # piece of the input (a length and its bytes), 3 a piece of the builder's
    # own text (an offset, a length: 255 all of it), 4 a code point, 5..11 the
    # numbers, 12 clear, 13 reserve, 14 finish, 15 a move to the other builder
    def piece(data):
        out = bytearray()
        for at in range(0, len(data), 255):
            part = data[at:at + 255]
            out += bytes([2 << 1, len(part)]) + part
        return bytes(out)
    def chars(data, b=0):
        return b"".join(bytes([b, c]) for c in data)
    numbers = b"".join(bytes([k << 1]) + struct.pack("<Q", v) for k in range(5, 12)
                       for v in (0, 1, 2**63, 2**64 - 1, 0x7FF0000000000000, 0x7FF8000000000001, 0x8000000000000000, 0x3FB999999999999A))
    code_points = b"".join(bytes([4 << 1 | 0x80]) + struct.pack("<I", c)
                           for c in (0x41, 0x7F, 0x80, 0x7FF, 0x800, 0xD800, 0xDFFF, 0xFFFF, 0x10000, 0x10FFFF, 0x110000, 0xFFFFFFFF))
    self_doubling = chars(b"abc") + bytes([3 << 1, 0, 255]) * 12 + bytes([14 << 1])
    moves = chars(b"first") + bytes([15 << 1]) + chars(b"second", 1) + bytes([15 << 1 | 1]) + bytes([14 << 1, 14 << 1 | 1])
    reserves = bytes([13 << 1]) + struct.pack("<H", 5000) + chars(b"x" * 100) + bytes([13 << 1 | 0x80]) + struct.pack("<H", 4096) \
        + bytes([12 << 1]) + chars(b"after clear") + bytes([14 << 1])
    return {"chars": chars(b"hello, builder") + bytes([14 << 1]),
            "pieces": piece(text(2 * KB, "sbp")) + bytes([14 << 1]),
            "numbers": numbers + bytes([14 << 1]),
            "code-points": code_points + bytes([14 << 1]),
            "self": self_doubling,
            "moves": moves,
            "reserves": reserves,
            "large-pieces": piece(text(160 * KB, "sbl") + noise(32 * KB, "sbn") + text(64 * KB, "sbl2")),
            "large-chars": chars(mixed(96 * KB, "sbc")) + bytes([3 << 1, 0, 255]) * 2 + bytes([14 << 1]),
            "large-mixed": noise(128 * KB, "sbm")}


@seeds("io", "os_release")
def _os_release():
    lines = "".join(f'{w.upper()}_{i}="{w} \\"{i}\\" \\\\ \\$x"\nNAME={w}{i}\n# {w}\n' for i, w in enumerate(WORDS * 400))
    return {"large-lines": lines.encode()[:192 * KB] + b"\nNAME=\"" + text(64 * KB, "osr") + b"\"\n"}


@seeds("io", "user_dirs")
def _user_dirs():
    lines = "".join(f'XDG_{w.upper()}_DIR="$HOME/{w}/{i}"\nXDG_DESKTOP_DIR="/abs/{w}"\n' for i, w in enumerate(WORDS * 400))
    return {"large-lines": lines.encode()[:192 * KB] + b'\nXDG_DOCUMENTS_DIR="$HOME/' + b"d/" * 30000 + b'"\n'}


@seeds("io", "fs_names")
def _fs_names():
    # '3' mkdir_all of a deep path, then '1' files in one wide directory,
    # '4' a rename of the deep tree's top, '2' removes, '0' many sibling
    # directories
    deep = b"3" + b"/".join([b"d"] * 40000) + b"\n"
    wide = b"".join(b"1d/f%d\n" % i for i in range(20000))
    dirs = b"".join(b"0e%d\n" % i for i in range(10000))
    return {"large-deep-wide": deep + wide + dirs + b"4d\n2moved\n5e1\n"}


@seeds("io", "shell")
def _shell():
    words = "".join(f"'{w} x' \"{w} \\\"q\\\" $y\" {w}\\ z " for w in WORDS * 300)
    return {"large-words": words.encode()[:160 * KB] + b"\0" + b"\0".join(text(64 * KB, "sh").split(b" ")[:4000]),
            "large-one-word": b"'" + b"a" * (256 * KB) + b"'"}


@seeds("io", "line_editor")
def _line_editor():
    # a long line typed, moved through, completed, a paste left open; a word
    # doubled by ^W ^Y ^Y to the longest line, Tabs and moves on it, and Tabs
    # after changes of it
    keys = b"a" * (96 * KB) + b"\x1b[D" * 4000 + b"\x1b[H" + b"\x1b[C" * 4000 + b"he\t\t" + b"\x7f" * 2000
    doubled = b"he" + b"\x17\x19\x19" * 20 + b"\t" * 2000 + (b"\x1b[D\t" + b"\x1b[H\t\x1b[F\t") * 2000
    # a Tab after each change of the longest line (DESIGN 594: a copy of
    # the line at each such Tab before, 256 KB for three bytes of keys)
    changed = b"he" + b"\x17\x19\x19" * 20 + b"\x7fx\t" * 100000
    return {"large-changed-tabs": bytes([40]) + changed + b"\r",
            "large-typing": bytes([78]) + keys + b"\r",
            "large-paste": bytes([30]) + b"\x1b[200~" + text(300 * KB, "le") + b"\x1b[201~" + b"\x1b[A" * 100 + b"\r",
            "large-doubled-tabs": bytes([40]) + doubled + b"\r"}


@seeds("io", "glob")
def _glob():
    stars = b"a/**/" * 20000 + b"x\0y\0" + b"a/" * 100000 + b"x"
    braces = b"{" + b",".join(w.encode() for w in WORDS[:40]) + b"}/" + b"*" * 2 + b"/[a-z]*.c/" + b"b/" * 60000 + b"\0q\0" + b"the/" * 30000 + b"x.c"
    # components of two bytes, all distinct (no '/', NUL or glob syntax):
    # a string each, the most strings a byte of the text makes
    ok = [c for c in range(1, 256) if c not in b"/*?[]{}\\,."]
    distinct = b"/".join(bytes([a, b]) for a in ok for b in ok)[:90000]
    return {"large-double-stars": stars, "large-braces-long-path": braces, "large-distinct-components": distinct}


@seeds("io", "watch_paths")
def _watch_paths():
    root = b"/r" * 60000
    return {"large-deep": bytes([1]) + root + b"\0" + root + b"/x" * 60000 + b"\0" + b"/g" * 60000,
            "large-sibling": bytes([0x1D]) + root + b"\0" + root + b"c/x\0" + b"/g"}


@seeds("io", "path")
def _path():
    p = b"a/../b/./c//" * 20000
    return {"large-parts": p + b"\0" + b"x/y/../z/" * 20000 + b"\0" + b"*/?/[a-c]" * 5000 + b"\0" + b"q:r::s" * 10000,
            "large-dots": b"../" * 100000 + b"\0" + b"a/" * 100000}


@seeds("math", "math_graph")
def _math_graph():
    return {"large-edges": noise(256 * KB, "mg"), "large-chain": bytes(b for i in range(47) for b in (i, i + 1)) * 2000}


@seeds("math", "decimal")
def _decimal():
    return {"large-digits": bytes([0x55]) + b"1" * (64 * KB) + b"." + b"2" * (64 * KB) + b"\0" + b"3.14159e5000",
            "large-exponent": bytes([0x12]) + b"9" * (128 * KB) + b"e-999999\0" + b"7" * (64 * KB)}


@seeds("math", "big_float")
def _big_float():
    return {"large-digits": bytes([200, 0]) + b"9" * (128 * KB) + b"." + b"1" * (64 * KB) + b"\0" + b"2.5e-1000",
            "large-exponent": bytes([60, 3]) + b"1" + b"0" * (64 * KB) + b"e999999\0" + b"3" * (128 * KB)}


@seeds("math", "numbers")
def _numbers():
    return {"large-integers": bytes([210]) + b"7" * (192 * KB) + b"\0" + b"3" * (128 * KB),
            "large-hex": bytes([28]) + b"f" * (128 * KB) + b"\0" + b"1" + b"0" * (64 * KB),
            "large-rationals": bytes([1]) + b"1234567890" * 12000 + b"/" + b"987654321" * 10000 + b"\0" + b"1e999999"}


@seeds("net", "sasl_scram")
def _sasl_scram():
    import base64
    salt = base64.b64encode(noise(96 * KB, "scs"))
    first = b"r=" + b"n" * (64 * KB) + b",s=" + salt + b",i=4096"
    return {"large-server-first": bytes([1]) + first + b"\0" + b"c=biws,r=" + b"n" * (64 * KB) + b",p=" + salt[:4 * KB],
            "large-names": bytes([2]) + "user=2C=3D\u00a0\u1806".encode() * 20000 + b"\0" + text(128 * KB, "scp")}


@seeds("net", "resolv_conf")
def _resolv_conf():
    lines = "".join(f"nameserver 10.0.{i % 256}.{i // 256 % 256}\nsearch {w}.example a{i}.test\noptions ndots:{i % 20} timeout:{i} attempts:{i} rotate\n# {w}\n"
                    for i, w in enumerate(WORDS * 300))
    return {"large-lines": b"host.example.com\n" + lines.encode()[:192 * KB] + b"domain " + b"d." * 30000 + b"\n"}


@seeds("net", "dns_svcb")
def _dns_svcb():
    # SvcParams up to the rdata's room: alpn of many ids, a port, then keys
    # in ascending order with values of a few bytes, near 64 KB in all
    alpn = b"".join(bytes([len(w)]) + w.encode() for w in WORDS) * 4
    params = struct.pack(">HH", 1, len(alpn)) + alpn + struct.pack(">HHH", 3, 2, 443)
    k = 8
    while len(params) < 60000:
        params += struct.pack(">HH", k, 6) + noise(6, f"sv{k}")
        k += 1
    return {"large-params": bytes([0x81]) + params}


@seeds("net", "url")
def _url():
    path = b"/".join(b"%41b" + w.encode() for w in WORDS) * 60
    return {"large-url": bytes([0]) + b"http://user:pw@" + b"a" * 60 + b".example.com:8080/" + path + b"?q=" + b"x%20y&" * 10000 + b"#f\0http://h/a/b/c",
            "large-dots": bytes([1]) + b"http://h/" + b"../a/./" * 30000 + b"\0" + b"https://b/" + b"x/" * 30000,
            "large-idna": bytes([2]) + b"http://" + ".".join(["xn--caf-dma", "zażółć", "東京"] * 4000).encode() + b"/\0"}


# --- net/oauth2 ----------------------------------------------------------------

@seeds("net/oauth2", "oauth2_token_json")
def _oauth2_token_json():
    # a token answer with long tokens full of escapes, a large kept member,
    # members cut at the start, the middle and the end, and deep nesting
    # (past json::parse's 512 levels in one seed, within them in the other)
    esc = "\\u00e9\\n\\\"\\ud83d\\ude00"
    token = ("t" + esc) * 6000
    kept = text(128 * KB, "otj").replace(b"\\", b"/").replace(b'"', b"'")
    answer = (b'{"refresh_token":"' + token.encode() + b'","pad":"' + kept + b'","x":' + b"[" * 400 + b"1" + b"]" * 400 +
              b',"access_token":"' + token[:4000].encode() + b'","device_code":null}')
    deep = b'{"access_token":"a","x":' + b'[{"y":' * 30000 + b"0" + b"}]" * 30000 + b"}"
    return {"large-answer": answer, "large-deep": deep}


# --- net/dns_server (c1-g9) --------------------------------------------------

def _dns_wire_name(text):
    return b"".join(bytes([len(l)]) + l for l in (x.encode() for x in text.rstrip(".").split(".")) if l) + b"\0"


def _dns_message(qname, qtype, records, opcode=0, flags=0x0100, authority=()):
    # a message: one question, the answer records, the authority records (each (name, type, ttl, rdata))
    def rr(r):
        name, t, ttl, data = r
        return _dns_wire_name(name) + struct.pack(">HHIH", t, 1, ttl, len(data)) + data
    head = struct.pack(">HHHHHH", 0x1234, (opcode << 11) | flags, 1, len(records), len(authority), 0)
    return head + _dns_wire_name(qname) + struct.pack(">HH", qtype, 1) + b"".join(rr(r) for r in records) + b"".join(rr(r) for r in authority)


@seeds("net/dns_server", "dns_zone")
def _dns_zone():
    lines = ["$ORIGIN fuzz.test.", "$TTL 300", "@ SOA ns h 1 2 3 4 60", "@ NS ns", "ns A 192.0.2.1"]
    i = 0
    while sum(len(x) + 1 for x in lines) < 256 * KB:
        w = "".join(c for c in WORDS[i % len(WORDS)] if c.isascii())
        kind = i % 6
        if kind == 0:
            lines.append(f"h{i} A 10.{i >> 16 & 255}.{i >> 8 & 255}.{i & 255}")
        elif kind == 1:
            lines.append(f"h{i} AAAA 2001:db8::{i & 0xffff:x}")
        elif kind == 2:
            lines.append(f"m{i} MX {i % 50} h{i - 2}")
        elif kind == 3:
            lines.append(f't{i} TXT "{w} {w}" "{i}"')
        elif kind == 4:
            lines.append(f"_s{i}._tcp SRV 1 2 {i % 65536} h{i}")
        else:
            lines.append(f"c{i} CNAME h{i - 5}")
        i += 1
    lines.append("$GENERATE 1-16000 g$ TXT \"g$\"")   # near the dns_zone harness's $GENERATE cap of 16384 records in all
    return {"large-zone": ("\n".join(lines) + "\n").encode()}


@seeds("net/dns_server", "dns_blocklist")
def _dns_blocklist():
    out = []
    i = 0
    while sum(len(x) + 1 for x in out) < 256 * KB:
        w = "".join(c for c in WORDS[i % len(WORDS)] if c.isascii()) or "x"
        out.append(["0.0.0.0 ads{0}.{1}.example", "||track{0}.{1}.test^", "@@||ok{0}.{1}.test^", "*.w{0}.{1}.test", "{1}{0}.example", "# {1}"][i % 6].format(i, w))
        i += 1
    return {"large-list": ("\n".join(out) + "\n").encode() + text(64 * KB, "dbl")}


@seeds("net/dns_server", "dns_rdata")
def _dns_rdata():
    txt = b"".join(bytes([255]) + (text(512, f"dr{k}") * 2)[:255] for k in range(255))   # 65280 bytes: whole strings below 65535
    return {"large-txt": bytes([0, 7]) + txt,    # TXT (the harness's known types, index 7)
            "large-noise": bytes([0x80, 0x10]) + noise(65535, "drn")}


@seeds("net/dns_server", "dns_server_query")
def _dns_server_query():
    # a query with many records in its answer and authority sections (read and skipped), an OPT of many options
    filler = [(f"r{k}.example.test.", 16, 60, bytes([20]) + text(20, f"q{k}")[:20]) for k in range(1200)]
    q = _dns_message("www.example.test.", 1, filler[:800], authority=filler[800:])
    assert len(q) <= 65535
    return {"large-records": bytes([0x01]) + q}


@seeds("net/dns_server", "dns_transfer")
def _dns_transfer():
    # an AXFR of many messages: the SOA, records, the SOA again
    soa = _dns_wire_name("ns.z.test.") + _dns_wire_name("h.z.test.") + struct.pack(">IIIII", 7, 1, 1, 600, 60)
    out = bytes([0, 0x12, 0x34])
    k = 0
    while len(out) < 512 * KB:
        recs = [(f"h{k + j}.z.test.", 1, 60, bytes([10, 0, (k + j) >> 8 & 255, (k + j) & 255])) for j in range(200)]
        if k == 0:
            recs.insert(0, ("z.test.", 6, 60, soa))
        k += 200
        m = _dns_message("z.test.", 252, recs, flags=0x8400)
        out += struct.pack(">H", len(m)) + m
    m = _dns_message("z.test.", 252, [("z.test.", 6, 60, soa)], flags=0x8400)
    return {"large-axfr": out + struct.pack(">H", len(m)) + m}


@seeds("net/dns_server", "dns_update")
def _dns_update():
    # an UPDATE of thousands of records added to dyn.test., below 64 KB
    recs = [(f"u{k}.dyn.test.", 1, 60, bytes([10, 1, k >> 8 & 255, k & 255])) for k in range(2200)]
    m = _dns_message("dyn.test.", 6, [], opcode=5, flags=0, authority=recs)
    return {"large-update": m[:65535]}


@seeds("slog", "slog_values")
def _slog_values():
    v = text(128 * KB, "sv") + b"\n\t\"\\=\x01\xff" * 2000
    return {"large-text": bytes([0]) + b"k" * (32 * KB) + b"\0" + v,
            "large-group": bytes([1]) + b"g.sub key=" * 4000 + b"\0" + v,
            "large-json": bytes([2]) + b"\"key\"" * 4000 + b"\0" + v}


def _tzif(times):
    # TZif version 2 (RFC 8536): a version-1 block of 32-bit times, the
    # version-2 block of 64-bit ones, two types (UTC and +1), the footer
    def block(width):
        fmt = ">i" if width == 4 else ">q"
        n = len(times)
        head = b"TZif2" + bytes(15) + struct.pack(">6I", 0, 0, 0, n, 2, 8)
        body = b"".join(struct.pack(fmt, t) for t in times) + bytes(i & 1 for i in range(n))
        body += struct.pack(">iBB", 0, 0, 0) + struct.pack(">iBB", 3600, 1, 4) + b"UTC\0ONE\0"
        return head + body
    return block(4) + block(8) + b"\nUTC0\n"


@seeds("time", "time")
def _time():
    return {"large-layout": bytes([0]) + b"2024-01-02T03:04:05." + b"1" * (128 * KB) + b"Z",
            "large-pattern": bytes([1]) + b"%Y-%m-%d %H:%M:%S " * 8000 + b"\0" + b"2024-01-02 03:04:05 " * 8000,
            "large-tzif": bytes([2]) + _tzif(list(range(-2000000000, 2000000000, 80000))),
            "large-posix": bytes([3]) + b"EST5EDT,M3.2.0/2,M11.1.0/2\0" + noise(64 * KB, "tp")}


# --- crypto ------------------------------------------------------------------

def _aead_input(which, aad_size, data, tag):
    # tests/crypto/fuzz/aead_fuzz.cpp: the first byte the cipher (% 5) and the
    # additional data's length (/ 5 % 40), two bytes of the flipped bit, the
    # key's 32 bytes, the nonce's 24, the additional data, the data
    assert which < 5 and aad_size < 40
    head = rng(tag).randbytes(2 + 32 + 24 + aad_size)
    return bytes([which + 5 * aad_size]) + head + data


@seeds("crypto", "aead")
def _aead():
    # ChaCha20-Poly1305 (3) with data of 16 blocks and more (the vector
    # Poly1305) and of 1 KiB and more (the seal in one pass): the ordinary
    # ones within the default -max_len, the large ones whole under
    # SGCL_FUZZ_MAX_LEN=1048576 (the 1 MiB one exactly that long)
    return {"chachapoly-256": _aead_input(3, 0, noise(256, "ap256"), "a256"),
            "chachapoly-1024-aad39": _aead_input(3, 39, noise(1024, "ap1024"), "a1024"),
            "chachapoly-1350": _aead_input(3, 13, noise(1350, "ap1350"), "a1350"),
            "chachapoly-4000": _aead_input(3, 13, noise(4000, "ap4000"), "a4000"),
            "large-chachapoly-64k": _aead_input(3, 13, mixed(64 * KB, "ap64k"), "a64k"),
            "large-chachapoly-1m": _aead_input(3, 13, mixed(1024 * KB - (1 + 2 + 32 + 24 + 13), "ap1m"), "a1m")}


def main(modules):
    for module, harnesses in SEEDS.items():
        if modules and module not in modules:
            continue
        for harness, make in harnesses:
            d = os.path.join(ROOT, "tests", module, "fuzz", "seeds", harness)
            os.makedirs(d, exist_ok=True)
            for name, data in make().items():
                pass   # large-* are the large seeds; other names are ordinary ones
                with open(os.path.join(d, name), "wb") as f:
                    f.write(data)
                print(f"{module}/{harness}/{name}: {len(data)} bytes")


if __name__ == "__main__":
    main(sys.argv[1:])
