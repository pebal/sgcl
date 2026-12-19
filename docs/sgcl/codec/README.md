[sgcl](../README.md) › codec

# sgcl::codec

```cpp
#include <sgcl/codec.h>   // namespace sgcl::codec
```

Images: what Go has in `image/png`, `image/jpeg`, `image/gif` and `x/image`'s BMP and TIFF, and what libpng,
libjpeg-turbo, giflib, libwebp and libtiff decode and encode in C. An [image](image/README.md) is a handle of one word to its size, its pixels in one of thirteen
[pixel formats](pixel_format.md) (four of them floats of linear light) and the metadata of its file (EXIF and the ICC profile, as bytes);
[load](load.md) reads a file of any of the module's formats and [save](save.md) writes one in the format its
extension names, [decode](decode.md) does what `load` does for a file already in memory, and each format has a type
of its own: [png](png/README.md), [jpeg](jpeg/README.md), [gif](gif/README.md), [webp](webp/README.md), [heif](heif/README.md),
[tiff](tiff/README.md), [bmp](bmp/README.md), [ico](ico/README.md), [qoi](qoi/README.md), [pnm](pnm/README.md),
[hdr](hdr/README.md) and [exr](exr/README.md);
[jxl](jxl/README.md) reads JPEG XL through the system's codec, [qr](qr/README.md) makes and reads QR codes,
[barcode](barcode/README.md) the linear barcodes, Data Matrix, Aztec and PDF417, and
[metadata](metadata/README.md) reads a file's EXIF and XMP, typed, without decoding it. The module depends
on [core](../core/README.md), [io](../io/README.md) (the files and the streams read and written),
[async](../async/README.md) (`async_load` and `async_save` on the blocking pool), [compress](../compress/README.md)
(zlib's DEFLATE for PNG and TIFF, LZW for GIF), [hash](../hash/README.md) (CRC-32 and Adler-32 for PNG),
[time](../time/README.md) (the times of the metadata) and [encoding](../encoding/README.md) (XMP's RDF/XML). The index of the
whole interface is [the modules](../README.md).

Every format is written from its specification: PNG 3rd ed. (W3C), T.81 with JFIF 1.02 and Adobe's APP14, GIF89a,
RFC 9649 and RFC 6386 for WebP, TIFF 6.0 with its technical notes, Microsoft's documentation of BMP, ICO and CUR,
the QOI specification 1.0, Netpbm's pages of PBM, PGM, PPM, PAM and PFM, Radiance's description of RGBE, the file layout of OpenEXR, IEC
61966-2-1 for the sRGB curve, CIPA DC-008 for the orientation of EXIF. The reference libraries (libpng,
libjpeg-turbo, giflib, libwebp) and Go's image packages are the oracles of the tests and nothing more: PNG decodes
pixel for pixel as libpng and Go do and its encoder's filters are libpng's row for row; JPEG decodes bit for bit as
`djpeg -dct int`, and its encoder writes what `cjpeg -dct int -baseline` writes, byte for byte; GIF's frames are
giflib's and Go's pixel for pixel; WebP decodes to libwebp's pixels byte for byte, its container taken and refused as
libwebp's demuxer takes and refuses it; TIFF, BMP, ICO, QOI and the Netpbm formats decode as ffmpeg and ImageIO
decode them, pixel for pixel, but for QOI's end marker, which the module requires and ffmpeg does not ask
([qoi::decode](qoi/decode.md)). HEIF and AVIF are not decoded by the module: HEVC and AV1 come from the
system (ImageIO on macOS), and the module's wrapping is held against ImageIO's own reading of each file.

A file is data from outside, and what is wrong in it is a value, never an exception: every decoder returns an
[expected](../core/expected/README.md) of the image and a [codec::error](error/README.md), the code and the byte of the file where
it was found. A small file can claim a huge image, so every decoder checks the size it declares against the
[limits](limits.md) before it allocates anything. The decoders are fuzzed (libFuzzer with ASan and UBSan, a harness
for each); their code has not been audited on its own, so a program takes files from outside with the limits set
to what it expects.

## The rules

1. An [image](image/README.md) and [frames](frames/README.md) are handles of one tracked word: they live where a
   `tracked_ptr` may ([the rules of core](../core/README.md#the-rules), 1), copies share the pixels or the reading,
   and `clone()` makes new pixels. A slice of an image's pixels, from `pixels()` or `row()`, keeps them alive after
   the image is gone. The frames hold what they read from: the bytes of an object of
   [family::bytes](../core/family/bytes.md) with its owner (a piece of a string or a vector keeps all of it), their
   own copy of bytes given as a span, or the stream. An [error](error/README.md) holds a `string` and lives where a
   string may; it declares [family::error](../core/family/error.md), the family of the library's errors.
2. The data of a file never throws: a decoder, `load`, `decode` and `decode_frames` return
   `expected<T, codec::error>`, an encoder of bytes `expected<vector<byte>, codec::error>`, an encoder into a stream
   and `save` `expected<void, codec::error>`.
   `codec::image photo = codec::load(path);` takes the image and throws `bad_expected_access<codec::error>` when
   the file does not load; a result that is not looked at fails quietly. What throws is a contract of the
   program: a side of zero or a pixel format outside the list (`invalid_argument`), a row past the last
   (`out_of_range`), a JPEG quality outside 1..100 or subsampling outside the list (`invalid_argument`), an image
   larger than an address holds
   (`length_error`; a file that claims one is `errc::too_large`, whatever `limits.max_pixels` says).
3. Without [decode_options](decode_options.md)`::want` an image comes in its file's own pixel format: a gray PNG
   stays `gray8` or `gray16`, a JPEG is `rgb8`, `gray8` or `cmyk8`, a GIF frame is `rgba8`, a WebP `rgba8` or
   `rgb8` as it says it has alpha or not, a Radiance or PFM file `rgb_f32`, an OpenEXR one a float format of
   its channels' kind. `want` asks for one format whatever the file holds, each row converted
   as it is decoded. Alpha is always straight, and no decoder turns an image by its EXIF orientation:
   [oriented](image/oriented.md) does. The integer formats hold sRGB-encoded values, the float formats linear light;
   a conversion between the two goes through the sRGB curve ([transfer](transfer.md)), and an encoder of a format of
   integers writes a float image at 16 bits where the format holds them (PNG, TIFF, PNM, HEIC) and at 8 elsewhere.
4. Every `decode` also takes an [io::reader](../io/reader/README.md) and reads the file as it comes, so that memory is
   the image and a constant, not the file; the exceptions are a progressive JPEG, whose coefficients are kept
   whole until its last scan, a lossy WebP's VP8 chunk, read whole, HEIF and JPEG XL, read to the end of the stream
   before the system's codec sees it (at most 8 bytes a pixel of `limits.max_pixels` and 64 MB more), OpenEXR, read
   to its end first (at most 16 bytes a pixel and 64 MB more), and TIFF and ICO, whose directories point anywhere in
   the file, read to its end; a stream longer than its bound is `errc::too_large`. A
   stream with only `async_read` is asked at most 32 KB a read, since each read of it takes a managed block of the
   request's size ([bounce](../io/reader/read.md#how-it-works)), so the blocks grow with the file, not with the file
   times what a decoder reads ahead. Every `encode` also writes into an [io::writer](../io/writer/README.md) and returns
   `expected<void, codec::error>`, `errc::io` when the stream fails.
5. Decoding and encoding run on the calling thread, as long as the image takes. A task that loads or saves a file
   calls [async_load](load.md) and [async_save](save.md), which run on the blocking pool; other work of the module
   in a task goes there through [spawn_blocking](../async/spawn_blocking.md), so that it does not hold a worker.
6. HEIC, HEIF, AVIF and JPEG XL are read, and HEIC written, through the system's codec: ImageIO on macOS. Elsewhere
   every call of [heif](heif/README.md) and [jxl](jxl/README.md) is `errc::unsupported`, and so is `load` or `decode` of
   such a file.
7. **Families by declaration.** The formats (the thirteen classes from [png](png/README.md) to
   [jxl](jxl/README.md)) and the symbols ([qr](qr/README.md) and [barcode](barcode/README.md)) say so in one line in
   their body, `using families = sgcl::families<codec::family::image_format>;`, naming a tag of `codec::family` with
   its contract ([the families of codec](family/README.md)), and a function that takes any of them asks for the
   family by [req::declares](../core/req/declares.md): a template parameter,
   `template<class F> requires req::declares<F, codec::family::image_format>`, for a format, and
   `const req::declares<codec::family::symbol> auto&` for a symbol. Membership is nominal: a type with the same
   members and no line is refused in one line at the call, and a class of the program with the line and the
   contract passes as the library's do. Neither family has a provider, and both are static: a call through one is
   the class's own, and nothing is made at the call. `sgcl/codec.h` brings the tags (`sgcl/codec/family.h`).

### The formats

| Format | Read | Write | Description |
|---|---|---|---|
| [AVIF](heif/README.md) | macOS | no | through the platform's ImageIO |
| [BMP](bmp/README.md) | yes | yes | every header and depth, bit fields, RLE4 and RLE8 read; 8, 24 or 32 bits written |
| [EXR](exr/README.md) | yes | yes | OpenEXR: scanlines and tiles, NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A, DWAA, DWAB; half and float |
| [GIF](gif/README.md) | yes | yes | GIF87a and GIF89a; animations through `frames`; written as GIF89a, a palette made for each frame |
| [HDR](hdr/README.md) | yes | yes | Radiance RGBE, every orientation, run-length and flat; floats of linear light |
| [HEIC](heif/README.md) | macOS | macOS | through the platform's ImageIO |
| [ICO, CUR](ico/README.md) | yes | yes | icons and cursors, BMP and PNG entries |
| [JPEG](jpeg/README.md) | yes | yes | baseline, extended and progressive read; baseline and progressive written |
| [JPEG XL](jxl/README.md) | macOS | no | through the platform's ImageIO |
| [PBM, PGM, PPM, PAM, PFM](pnm/README.md) | yes | yes | Netpbm's formats, plain and raw, and the float map |
| [PNG](png/README.md) | yes | yes | every type and depth, Adam7; APNG's frames both ways; a palette written when asked |
| [QOI](qoi/README.md) | yes | yes | RGB and RGBA, lossless |
| [TIFF](tiff/README.md) | yes | yes | strips and tiles, none, PackBits, LZW, Deflate and JPEG read, several pages; none, LZW or Deflate written |
| [WebP](webp/README.md) | yes | yes | lossless, lossy, alpha, animations |

`save` and `image::save` of a format without an encoder give `errc::unsupported`; `load` and `decode` read every
format of the table, and `decode_all` of [tiff](tiff/README.md) and [ico](ico/README.md) every page or entry.

## Functions

| Function | Header | Description |
|---|---|---|
| [codec_category](codec_category.md) | `error.h` | the `std::error_category` of an `errc` |
| [decode](decode.md) | `decode.h` | the image of a file in any of the module's formats, from bytes or a stream, told by its signature |
| [decode_frames](decode_frames.md) | `decode.h` | the frames of an animation, GIF, WebP or APNG, told by its signature |
| [load, async_load](load.md) | `files.h` | the image of the file at a path, in any of the module's formats |
| [make_error_code](make_error_code.md) | `error.h` | an `errc` as a `std::error_code` |
| [save, async_save](save.md) | `files.h` | an image written to a file in the format its extension names |
| [sniff](sniff.md) | `format.h` | the format a file's first bytes claim |

## Classes

| Class | Header | Description |
|---|---|---|
| [barcode](barcode/README.md) | `barcode.h` | barcodes made and read: Code 128 and GS1-128, EAN-13, EAN-8, UPC-A, UPC-E with add-ons, ITF, Code 39, Code 93, Codabar, GS1 DataBar, Data Matrix, Aztec, PDF417 |
| [bmp](bmp/README.md) | `bmp.h` | BMP: every header from BITMAPCOREHEADER to V5, every depth, bit fields, RLE; read and written |
| [decode_options](decode_options.md) | `options.h` | what a decoding asks for: the pixel format, the limits, the metadata or not |
| [error](error/README.md) | `error.h` | what went wrong in a file, and at which byte |
| [exr](exr/README.md) | `exr.h` | OpenEXR: scanlines and tiles, eight compressions, half floats and floats; read and written |
| [frame](frame.md) | `frames.h` | a frame of an animation: the whole canvas and how long it is shown |
| [frames](frames/README.md) | `frames.h` | the frames of an animation, each the whole canvas, read one by one |
| [gif](gif/README.md) | `gif.h` | GIF87a and GIF89a: the first frame, or all of them; an image or an animation written |
| [hdr](hdr/README.md) | `hdr.h` | Radiance HDR (RGBE): read and written, floats of linear light |
| [heif](heif/README.md) | `heif.h` | HEIC, HEIF and AVIF through the system's codec: the first image read, HEIC written |
| [ico](ico/README.md) | `ico.h` | ICO and CUR: the largest entry or all of them, BMP and PNG inside; one image or several written |
| [image](image/README.md) | `image.h` | an image in memory: its size, its pixel format, its rows, EXIF and ICC |
| [jpeg](jpeg/README.md) | `jpeg.h` | JPEG: baseline, extended and progressive read, every sampling, CMYK and YCCK; baseline and progressive written |
| [jxl](jxl/README.md) | `jxl.h` | JPEG XL through the system's codec: the first frame read |
| [limits](limits.md) | `options.h` | how many pixels a file may claim, how many the images of one call may hold together and how much metadata a file may carry |
| [location](location.md) | `metadata.h` | where a photo was taken: latitude, longitude, altitude |
| [metadata](metadata/README.md) | `metadata.h` | a file's EXIF and XMP, typed: camera, lens, times, exposure, place, orientation |
| [png](png/README.md) | `png.h` | PNG: every type and depth, Adam7, tRNS, eXIf, iCCP; written with adaptive filters |
| [pnm](pnm/README.md) | `pnm.h` | PBM, PGM, PPM, PAM and PFM, plain and raw; read and written |
| [qoi](qoi/README.md) | `qoi.h` | QOI: RGB and RGBA, lossless; read and written |
| [qr](qr/README.md) | `qr.h` | QR codes (ISO/IEC 18004) made and read: the four modes, versions 1 to 40, Micro QR, drawn into an image or SVG, found in photographs |
| [save_options](save_options.md) | `files.h` | what `save` writes: the PNG level, the JPEG, HEIC and WebP quality, the JPEG subsampling, lossless WebP |
| [structured_append](structured_append.md) | `structured_append.h` | a symbol's place in a structured append: its index, the count, the sequence's id |
| [tiff](tiff/README.md) | `tiff.h` | TIFF: strips and tiles, five compressions, gray, palette, RGB, CMYK, several pages; read and written |
| [webp](webp/README.md) | `webp.h` | WebP: the container, lossless and lossy images, alpha, animations; read and written |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [errc](errc.md) | `error.h` | the kinds of failure, one list for every format |
| [flip](flip.md) | `image.h` | which way `image::flipped` mirrors |
| [format](format.md) | `format.h` | the file formats the module reads, told by their signatures |
| [pixel_format](pixel_format.md) | `pixels.h` | how the pixels of an image lie in its rows: thirteen layouts, four of floats |
| [transfer](transfer.md) | `pixels.h` | how the integer formats' values meet the float formats' light: sRGB or linear |

## Families

What a class of the library declares in its `families` line and what a function asks of it
([the families of codec](family/README.md), `namespace sgcl::codec::family`); a test checks a member with
`req::declares<T, codec::family::x>`.

| Family | Header | Description |
|---|---|---|
| [image_format](family/image_format.md) | `family.h` | a file format of images: `decode` of bytes and of a stream — `png`, `jpeg`, `gif`, `webp`, `heif`, `tiff`, `bmp`, `ico`, `qoi`, `pnm`, `hdr`, `exr`, `jxl` |
| [symbol](family/symbol.md) | `family.h` | a symbol made from text or bytes and found in an image: `read`, `read_all`, `text`, `data`, `corners`, `to_svg` — `qr`, `barcode` |

## See also

- [Benchmarks](benchmarks.md): each format against libpng, libjpeg-turbo, libwebp, giflib and Go
- [compress](../compress/README.md): DEFLATE and LZW under PNG and GIF
- [io](../io/README.md): the files and the streams
- [spawn_blocking](../async/spawn_blocking.md): decoding and encoding from a task
- [The modules](../README.md)
