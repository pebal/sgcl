[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::sniff

```cpp
static string sniff(span<const byte> data) noexcept;    // (1)
static string sniff(string_view data) noexcept;         // (2)
```

The type of bytes by their first 512, as [WHATWG MIME Sniffing](https://mimesniff.spec.whatwg.org/) §7.1 identifies
a resource of no known type, with the scriptable types: HTML (one of its tags after white space, in any case,
followed by a space or `>`), XML (`<?xml`), PDF, PostScript, the byte order marks of UTF-16 and UTF-8, the images
(ICO, BMP, GIF, WebP, PNG, JPEG), audio and video (AU, AIFF, MP3 with an ID3 tag, Ogg, MIDI, AVI, WAVE, MP4, WebM),
the fonts (EOT, TrueType, OpenType, collections, WOFF, WOFF2), the archives (gzip, zip, RAR) and WebAssembly; then
`text/plain; charset=utf-8` when no byte is a binary one (a control but TAB, LF, FF, CR and ESC), and
`application/octet-stream` when one is. The text is the one Go's `http.DetectContentType` writes.

Where WHATWG's table and Go's differ, this is WHATWG's: the UTF-16 byte order marks are
`text/plain; charset=utf-16be` and `utf-16le` (Go: plain text or binary by the bytes), `.snd` is `audio/basic`
(Go: not sniffed), and WebM is told from another Matroska file by its DocType (Go: every EBML header is
`video/webm`). An MP3 without an ID3 tag is not sniffed, as Go does not.

1. Bytes as they are.
2. The bytes of a text, the same, read where they lie. The text is given as a [string_view](../../core/aliases.md),
   which every text converts to: a string or a piece of one, a `std::string`, a literal or another array of `char`, a
   `char*` or a `const char*`, each up to its NUL. A text never reaches (1), nor bytes (2).

## Parameters

| Parameter | Description |
|---|---|
| `data` | the first bytes of a file or a body; past 512 nothing is read |

## Return value

The type with its parameters, never empty.

## Complexity

Linear in the first 512 bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::mime::sniff(string("  <!DOCTYPE html><html>")));
    println(encoding::mime::sniff(string("%PDF-1.7")));
    println(encoding::mime::sniff(string("GIF89a")));
    println(encoding::mime::sniff(string("plain words")));
    println(encoding::mime::sniff(string("\x01\x02\x03")));
}
```

Output:

```text
text/html; charset=utf-8
application/pdf
image/gif
text/plain; charset=utf-8
application/octet-stream
```

## See also

- [type_by_extension, extensions_by_type](type_by_extension.md)
- [sgcl::encoding::mime](README.md)
