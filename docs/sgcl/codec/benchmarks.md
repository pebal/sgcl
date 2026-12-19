[sgcl](../README.md) › [codec](README.md)

# Benchmarks: codec

The setup, the machine and how the timers are read are described with [the benchmarks of the engine](../../garbage_collector/benchmarks.md). The module's cases are in `benchmarks/codec/`. `bench_codec <case> <sgcl|c>` has the module's side and the C libraries' side: libpng 1.6.58, libjpeg-turbo 3.2.0, libwebp 1.6.0, giflib 6.1.3, and libtiff and libjxl (when found), Homebrew's, linked by the benchmark only. Go's side is `benchmarks/go/codec` (Go 1.27.1: `image/png`, `image/jpeg`, `image/gif`, `golang.org/x/image/webp`). `benchmarks/codec/run.sh` makes the inputs, runs every case and prints the table below.

**The inputs**, two images of 2400 × 2400 pixels:

- *sonoma*: the system's wallpaper `Sonoma.heic` (macOS), scaled down. Smooth gradients: little detail, long runs, blocks of few coefficients.
- *detail*: the tests' photo (`tests/codec/fuzz/seeds/jpeg_decode/photo.jpg`, a landscape `tools/test_photo.py` makes from a fixed seed) tiled with mirroring. A photo's detail everywhere.

Each image is saved as:

- PNG in `rgb8`, `rgba8`, `rgb16` and `rgba16`, written by the module's encoder (adaptive filters, level 7);
- PNG in `rgb8` and `rgba8` with every row filtered by Paeth, and one Adam7-interlaced;
- JPEG at quality 90 with 4:2:0 chroma, baseline (the module's encoder, which writes cjpeg's bytes) and progressive (`jpegtran -progressive`);
- WebP by `cwebp -q 90` and `cwebp -lossless`;
- GIF of 256 colors (Go's encoder);
- TIFF in `rgb8` with LZW and the horizontal predictor, BMP of 24 bits and QOI, written by the module's encoders;
- JPEG XL by `cjxl -d 1`.

**The cases.** Decoding each file to its pixels: libpng through `png_read_row`, with 16-bit samples swapped to the machine's order as the module gives them; libjpeg-turbo's `tj3` API with the accurate integer DCT and fancy upsampling, the module's own settings; libwebp's `WebPDecodeRGBInto`; giflib's `DGifSlurp`, the first frame expanded to RGBA through its color map. Encoding the `rgb8` image: PNG at each side's default level, and JPEG at quality 90, 4:2:0, with the typical Huffman tables (`jpeg-enc`) and with tables made for the image (`jpeg-enc-opt`, which Go does not have). GIF of 256 colors: `gif-enc` with Floyd–Steinberg (the module's median cut; Go's `gif.Encode` with its default Plan 9 palette; giflib has no dithering and no side), `gif-enc-nodither` without (giflib's `GifQuantizeBuffer`, median cut that maps a pixel by its cell; Go's Plan 9 palette drawn with `draw.Src`), and `gif-enc-exact`, the 256 colors of the GIF input written again (the module from its `rgba8` decoding, giflib's `EGifPutLine` and Go's `image.Paletted` from the indices). WebP: `webp-enc`, lossy at quality 75, and `webp-enc-lossless`, lossless at effort 75, against libwebp's `WebPEncode` at method 4 (cwebp's defaults; Go has no WebP encoder). TIFF: `tiff-dec` decodes the LZW file (libtiff's `TIFFReadEncodedStrip` over the file in memory, Go's `x/image/tiff`), `tiff-enc` writes the `rgb8` image with LZW and the predictor (libtiff; Go's encoder has no LZW) and `tiff-enc-deflate` with Deflate and the predictor (libtiff at zlib's level 6, Go's `x/image/tiff` with its Deflate). `bmp-dec` and `bmp-enc`: the 24-bit file and the `rgb8` image against Go's `x/image/bmp` (no C side). `qoi-dec` and `qoi-enc`: the module alone, no reference library being on the machine. `jxl-dec`: a JPEG XL of `cjxl -d 1` decoded, the module through the system's ImageIO against libjxl's `JxlDecoder` with its resizable thread runner over all the cores, as `djxl` runs it (Go has no JPEG XL). `qr-enc`: a QR code of a URL of 300 characters at level M made and drawn a pixel a module with a border of one, against CoreImage's `CIQRCodeGenerator` rendered into a CGImage by a context made once (macOS; Go's standard library has none). `meta-read`: the EXIF and XMP of a camera's JPEG (an EXIF block of IFD0, the Exif IFD and the GPS IFD, and an XMP packet of Lightroom's kind) read and typed by `metadata::read`, against ImageIO's `CGImageSourceCopyPropertiesAtIndex` on the same bytes (macOS; Go's standard library has no EXIF reader). These fifteen cases are measured but not yet in the table below. **Reading symbols** (`read-*`): a scene of 1920 × 1080 made by the tests' scene generator (a seeded background, the symbol placed turned and tilted, uneven light and noise) read by `qr::read` or `barcode::read` with the case's kind, against macOS Vision's `VNDetectBarcodesRequest` with its symbology set to the same (and CoreImage's `CIDetector` for QR); Go's standard library reads none, and ZXing is not on the machine. `read-qr` (version 10-M, 6 pixels a module, tilted 20°), `read-qr-4` (four symbols, `read_all`), `read-qr-12mp` (one symbol in 4000 × 3000), `read-qr-none` and `read-qr-none-fast` (no symbol: the whole cascade, and the first pass alone), `read-qr-clean` (`to_image()` of a symbol as it is), `read-datamatrix`, `read-aztec`, `read-pdf417`, `read-ean13`, `read-code128`, `read-itf`, `read-code39`, `read-databar-expanded`, `read-microqr`. Vision's first request, which loads its model, is left out; Vision may use the GPU and other threads, the module one thread. Measured but not yet in the table below.

**The method.** One case and one side a process, timed for 0.4 s after 0.1 s thrown away. Five rounds, the order of the sides rotated each round. The table gives milliseconds per image: the median, then the smallest and largest of the five.

Apple silicon, 2026-09-29: five rounds, images of 2400 × 2400, the machine quiet (a load of 2 to 4 from the user's own programs, no build or test running); the photo tiled from libjpeg-turbo's `testorig.jpg`, the tests' seed then. The *detail* image has been the tests' own photo since 18 October 2026; the *detail* rows below are from the earlier image and stay until the next measurement. The SGCL column is from a run on 4 October 2026 at `-O3` in a clean environment (`env -i`; the shell of the earlier runs set `MallocNanoZone=0`, which turns macOS's nano allocator off), five rounds of the module's side alone over inputs made again by the script's steps; the C and Go columns are from the run of 2026-09-29, not run again, and the ratios set the new medians against theirs:

| Image | Case | SGCL | C | Go | SGCL / C | SGCL / Go |
|---|---|---|---|---|---|---|
| sonoma | png-rgb8 | 28.53 (28.21–28.86) | 29.36 (29.12–30.32) | 97.06 (94.03–97.57) | 0.97 | 0.29 |
| sonoma | png-rgba8 | 33.00 (32.47–33.14) | 33.46 (33.02–34.12) | 108.36 (104.50–108.83) | 0.99 | 0.30 |
| sonoma | png-rgb16 | 36.73 (36.52–36.97) | 53.32 (52.43–54.49) | 136.31 (133.64–137.41) | 0.69 | 0.27 |
| sonoma | png-rgba16 | 44.08 (43.58–44.18) | 61.63 (60.59–62.51) | 173.44 (167.57–175.34) | 0.72 | 0.25 |
| sonoma | png-paeth-rgb8 | 54.04 (53.81–54.34) | 49.06 (48.62–49.58) | 144.62 (141.40–146.44) | 1.10 | 0.37 |
| sonoma | png-paeth-rgba8 | 58.43 (58.02–58.77) | 53.44 (53.04–53.88) | 158.62 (156.72–159.01) | 1.09 | 0.37 |
| sonoma | png-adam7-rgb8 | 62.73 (62.60–63.09) | 92.23 (91.72–93.27) | 165.48 (163.06–168.90) | 0.68 | 0.38 |
| sonoma | png-enc | 2200.39 (2190.14–2229.65) | 2380.39 (2371.05–2386.34) | 370.47 (366.45–372.75) | 0.92 | 5.94 |
| sonoma | jpeg-base | 10.04 (9.80–10.38) | 6.60 (6.55–6.79) | 28.39 (27.73–28.69) | 1.52 | 0.35 |
| sonoma | jpeg-prog | 18.26 (17.79–18.59) | 19.35 (19.07–19.64) | 48.58 (47.34–49.04) | 0.94 | 0.38 |
| sonoma | jpeg-enc | 9.73 (9.71–9.79) | 8.52 (8.46–8.80) | 71.43 (71.34–71.83) | 1.14 | 0.14 |
| sonoma | jpeg-enc-opt | 18.41 (18.27–18.60) | 16.62 (16.41–16.97) | — | 1.11 | — |
| sonoma | webp-lossy | 16.78 (16.64–16.93) | 14.63 (14.56–15.07) | 58.57 (58.06–58.81) | 1.15 | 0.29 |
| sonoma | webp-lossless | 92.32 (92.07–93.26) | 90.44 (90.14–91.68) | 168.83 (166.97–170.39) | 1.02 | 0.55 |
| sonoma | gif | 20.29 (19.92–20.50) | 36.20 (35.33–36.82) | 30.65 (29.95–31.07) | 0.56 | 0.66 |
| detail | png-rgb8 | 41.56 (40.76–43.96) | 33.15 (32.77–33.51) | 80.46 (79.88–82.25) | 1.25 | 0.52 |
| detail | png-rgba8 | 43.59 (43.44–45.32) | 35.80 (35.59–36.25) | 88.02 (87.69–89.72) | 1.22 | 0.50 |
| detail | png-rgb16 | 52.01 (51.50–52.74) | 71.61 (70.60–72.74) | 146.19 (145.50–148.65) | 0.73 | 0.36 |
| detail | png-rgba16 | 51.90 (50.82–52.94) | 79.52 (79.37–81.08) | 171.88 (171.45–173.03) | 0.65 | 0.30 |
| detail | png-paeth-rgb8 | 42.89 (42.71–43.29) | 34.79 (34.53–35.06) | 83.63 (83.04–85.02) | 1.23 | 0.51 |
| detail | png-paeth-rgba8 | 45.06 (44.69–45.52) | 37.65 (37.53–38.16) | 92.08 (91.49–92.44) | 1.20 | 0.49 |
| detail | png-adam7-rgb8 | 54.14 (53.78–54.76) | 77.28 (76.89–77.80) | 107.77 (106.32–109.34) | 0.70 | 0.50 |
| detail | png-enc | 364.18 (361.46–365.12) | 344.70 (344.43–348.35) | 202.66 (201.95–209.10) | 1.06 | 1.80 |
| detail | jpeg-base | 22.41 (22.34–22.93) | 14.59 (14.49–14.69) | 50.26 (49.07–50.66) | 1.54 | 0.45 |
| detail | jpeg-prog | 44.02 (43.78–44.57) | 38.97 (38.59–39.27) | 88.50 (85.37–89.48) | 1.13 | 0.50 |
| detail | jpeg-enc | 13.64 (13.50–13.91) | 12.23 (12.18–12.41) | 96.63 (94.94–98.02) | 1.12 | 0.14 |
| detail | jpeg-enc-opt | 24.53 (24.51–24.71) | 31.50 (31.47–32.39) | — | 0.78 | — |
| detail | webp-lossy | 70.72 (69.97–70.80) | 59.25 (58.68–59.73) | 154.63 (153.37–160.52) | 1.19 | 0.46 |
| detail | webp-lossless | 62.54 (61.87–62.86) | 42.87 (42.83–43.62) | 90.42 (87.57–92.30) | 1.46 | 0.69 |
| detail | gif | 24.94 (24.89–25.10) | 40.88 (40.62–41.67) | 36.67 (36.36–37.47) | 0.61 | 0.68 |

**Where the module is.** The aim was each case within 1.2 times the C library's time. Within it:

- PNG decoding of the smooth image in every format, and of the photo in 16 bits and Adam7. Interlaced files and 16 bits decode in two thirds of libpng's time.
- Progressive JPEG decoding.
- JPEG encoding (1.14 and 1.12), with optimized tables faster than libjpeg-turbo on the photo (0.78).
- Lossy WebP decoding (1.15 and 1.19), lossless WebP decoding of the smooth image, GIF decoding (0.56 and 0.61 of giflib's time) and PNG encoding (0.92 and 1.06 of libpng's, at the module's default level 7 against libpng's 6).

Outside it, each with the step that would close it. Each step is for the user to decide and has not been started:

- **Baseline JPEG decoding, 1.52 and 1.54.** The Huffman decoding and the placing of the coefficients are most of its time. The step: an IDCT for blocks whose coefficients lie in their first four rows and columns, and a coefficient buffer cleared only where it was written (K2b).
- **Lossless WebP decoding of the photo, 1.46.** Most of it is the Select predictor, the one cwebp picks most for photos, and the rest the prefix codes. The step: Select with its sum over the row above computed for the whole row by vectors, only the sum over the left pixel left pixel by pixel (K4a-b). An earlier measurement said 1.62: its photo was tiled from libjpeg-turbo's `testorig.png` rather than the tests' `testorig.jpg`, so cwebp made another file, and the machine was under a load of 10.
- **PNG decoding of the photo in `rgb8`, 1.25, in `rgba8`, 1.22, and with every row Paeth, 1.23.** Its three-byte rows are where the unfilter gains least (Paeth on three-byte pixels runs at 0.82 of its plain twin, against 0.54 on eight-byte ones), and the photo's rows inflate from a less compressible stream. The step: a profile of these two files, then Paeth and Average on three-byte pixels two at a time in one register, and the inflate's copies if the profile points there (K4b).

Go is slower than the module in every case but PNG encoding, where it is 6 times faster on the smooth image and 1.8 times on the photo. Go writes at its default level 6, its fast encoder without hash chains. The module's PNG default is 7, the first of its chain levels, chosen for libpng's file sizes ([compress](../compress/README.md): levels 1 to 6 are its fast encoder too). Faster chain levels are on the list for 1.1.0.

**The size of a PNG.** The files the module's PNG encoder writes come within ±0.3 % of libpng's size at the same level, and at 7, the module's default, a little smaller than at libpng's default.

**What the vector instructions do.** Every step below runs on NEON (Apple silicon, ARMv8.0) and SSE2 (x86-64), the minimum of both, with no flag and no run-time check. Each has a plain twin, with the same output bit for bit, which the tests hold the vector road against and which `SGCL_CODEC_PORTABLE` builds alone:

- JPEG: the islow IDCT and FDCT, the color conversion both ways, the chroma subsampling and upsampling, the quantization by reciprocals, the coefficients' order and masks for the Huffman coder;
- PNG: the unfiltering of Sub, Average and Paeth rows, and the encoder's five filters with the score it chooses by, in one pass;
- WebP: the loop filters and the 4×4 inverse transform of VP8, TM prediction, YUV to RGB and the chroma upsampling, the predictors of VP8L and its encoder's residuals of all 14, the lossy encoder's quantization and squared errors (its 4×4 forward DCT on NEON; on x86-64 an SSE2 form measured no faster than the plain loop);
- OpenEXR: the ZIP and RLE predictor both ways, the finest level of PIZ's wavelet both ways, DWA's 8×8 DCT both ways, and the encoder's split of a line into channels (on x86-64 for four channels);
- Radiance HDR: RGBE to floats (and floats to RGBE on NEON);
- the image's conversions: gray to RGB and RGBA, 16-bit channels to 8-bit ones, half floats to floats and back, and on NEON RGBA to gray and to gray with alpha; on SSE2 RGB to RGBA.

On x86-64 the BMP decoder's and encoder's swap of the blue and red bytes uses SSSE3's byte shuffle, chosen at run time on a processor with AVX2, the only step that asks. AVX2 waits for an x86 machine to measure it on.
