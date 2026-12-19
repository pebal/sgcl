[sgcl](../README.md) › [codec](README.md)

# sgcl::codec::save, async_save

```cpp
#include <sgcl/codec/files.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    expected<void, error> save(const image& im, string_view path,                          // (1)
                               const save_options& o = {});
    async::task<expected<void, error>> async_save(const image& im, const string& path,     // (2)
                                                  const save_options& o = {}) noexcept;
}
```

Writes the image into the file at `path`, in the format the path's extension names, its letters in either case:

| Extension | What is written |
|---|---|
| `.png` | PNG, at the level `o.level` ([png::encode](png/encode.md)) |
| `.jpg`, `.jpeg` | JPEG, at the quality `o.quality` and with the subsampling `o.subsampling` ([jpeg::encode](jpeg/encode.md)) |
| `.gif` | GIF, with gif's default [options](gif-options.md): 256 colors, dithered where the image has more ([gif::encode](gif/encode.md)) |
| `.webp` | WebP, lossy at the quality `o.quality`, or lossless when `o.lossless` ([webp::encode](webp/encode.md)) |
| `.heic`, `.heif` | HEIC, at the quality `o.quality`, where the system writes it (macOS); `errc::unsupported` elsewhere ([heif::encode](heif/encode.md)) |
| `.tif`, `.tiff` | TIFF with LZW ([tiff::encode](tiff/encode.md)) |
| `.bmp` | BMP ([bmp::encode](bmp/encode.md)) |
| `.ico`, `.cur` | an icon or a cursor of one entry, the image's sides at most 256 ([ico::encode](ico/encode.md)) |
| `.qoi` | QOI ([qoi::encode](qoi/encode.md)) |
| `.pbm`, `.pgm`, `.ppm`, `.pam` | that Netpbm format, raw ([pnm::encode](pnm/encode.md)) |
| `.pnm` | PGM, PPM, PAM or PFM by the image's format ([pnm::encode](pnm/encode.md)) |
| `.pfm` | PFM, floats of linear light ([pnm::encode](pnm/encode.md)) |
| `.hdr`, `.pic` | Radiance HDR, RGBE in the run-length form ([hdr::encode](hdr/encode.md)) |
| `.exr` | OpenEXR, ZIP in scanlines ([exr::encode](exr/encode.md)) |
| `.avif`, `.jxl` | nothing: a format the module reads and does not write, `errc::unsupported` |
| any other, or none | nothing: `errc::unsupported` |

When the extension is refused nothing is written. Otherwise the file is written as a temporary beside `path`
(`.<name>.tmp-<random>`, made with `O_EXCL` under a name of its own, so never a file, a symbolic link or a FIFO
somebody put there, and never the temporary of another save of the same path) and renamed over `path` when whole: a
failure, of the file or of the encoder, an exception included, leaves no temporary and `path` as it was, and a link at
`path` is replaced, never written through. [image::save](image/save.md) is the same as a method of the image, and
[load](load.md) the other way.

1. On the calling thread. The path is only read, so it is taken as a [string_view](../core/aliases.md): a string or a
   piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. The save copies it once,
   into the string the temporary file and its errors keep: one allocation of the path's length, beside the file's
   creation, write and rename.
2. For a task: `save` run on the [blocking pool](../async/spawn_blocking.md), so that the task holds no worker while
   the image is encoded and written. The path and the options are copied into the task, and the image is held by a
   copy of its handle, which shares the pixels: what is written is the pixels as they are when the task runs.

## Parameters

| Parameter | Description |
|---|---|
| `im` | the image |
| `path` | the file, its format told by its extension |
| `o` | the PNG level, the JPEG, HEIC and WebP quality, the JPEG subsampling, lossless WebP; each field is for the formats it names ([save_options](save_options.md)) |

## Return value

Nothing; or the [error](error/README.md): `errc::unsupported` for an extension of no format the module writes (and for HEIC
where the system has no HEVC encoder), `errc::invalid_argument` for a HEIC or WebP quality outside 1 to 100, and for an
image the format cannot hold (a JPEG or GIF side past 65 535 pixels, a WebP side past 16 384 lossless or 16 383
lossy, a PNG side past 2^31 − 1, an icon side past 256, a BMP past 4 GB of pixels, a TIFF or ICO file past 4 GB, an
OpenEXR block past 2^31 − 1 bytes), and `errc::io` when the file
cannot be created, written, closed or renamed, with io's error inside ([io_error](error/io_error.md)). (2) gives it
through the task. The message of an extension refused names it as the path gives it, its letters lowered: valid UTF-8
is kept, and what a terminal or a log would act on (control characters, the controls of bidirectional text, line and
paragraph separators) and bytes that are not UTF-8 are written as `\xHH`.

## Complexity

Linear in the size of the image.

## Exceptions

- (1) `invalid_argument` when `path` names JPEG and `o.quality` is outside 1 to 100 or `o.subsampling` outside the
  list, the contract of [jpeg::encode](jpeg/encode.md); no temporary is left and `path` is as it was.
- (2) None from the call. `co_await` and `wait()` of the task rethrow what (1) threw, and `std::system_error` when
  the blocking pool has to start a thread and cannot.

## Notes

A save whose result is not looked at fails quietly: `codec::save(picture, "out.png");` as a statement throws nothing
when the file cannot be written.

The encoder writes into the open temporary file as into any [io::writer](../io/writer/README.md), as the image is encoded:
every format's `encode` into a stream returns `expected<void, codec::error>`, with `errc::io` when the stream fails.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image picture(320, 200, codec::pixel_format::rgb8);
    codec::save(picture, "picture.png");
    codec::save(picture, "picture.JPG", {.quality = 90});
    codec::async_save(picture, "copy.png").wait();
    println("{} {} {}", io::exists("picture.png"), io::exists("picture.JPG"),
            io::exists("copy.png"));

    expected<void, codec::error> avif = codec::save(picture, "picture.avif");
    println("{}, {}", avif.error().message(), io::exists("picture.avif"));
    println("{}", codec::save(picture, "picture.\x1b[31mpng").error().message());

    try {
        codec::save(picture, "bad.jpg", {.quality = 0});
    } catch (const invalid_argument& e) {
        println("{}, {}", e.what(), io::exists("bad.jpg"));
    }

    for (const char* path : {"picture.png", "picture.JPG", "copy.png"}) {
        io::remove(path);
    }
}
```

Output:

```text
true true true
offset 0: codec: .avif is read, not written (no encoder), false
offset 0: codec: .\x1B[31mpng is no format the module writes
sgcl::codec::jpeg::encode: quality outside 1..100, false
```

## See also

- [save_options](save_options.md): the level, the quality, the subsampling
- [image::save](image/save.md): the same as a method
- [load](load.md): the image of a file
- [codec](README.md)
