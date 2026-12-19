[sgcl](../../README.md) › [compress](../README.md) › [zstd](README.md)

# sgcl::compress::zstd::compress

```cpp
static vector<byte> compress(span<const byte> data) noexcept;             // (1)
static vector<byte> compress(span<const byte> data, const options& o);    // (2)
static vector<byte> compress(string_view text) noexcept;                  // (3), from compress::mixin::compressor
static vector<byte> compress(string_view text, const options& o);         // (4), from compress::mixin::compressor
```

Compresses the whole of the data at once into one zstd frame: the header with the content's size and a window no
larger than the data needs, blocks of up to 128 KB — each compressed, or, where that would not make it smaller,
stored as it is, or a single byte repeated given as that byte — and the XXH64 of the content. Without a dictionary
the blocks are compressed straight from the data, each block's history the data before it. Empty data is a frame of
one empty block.

- (1–2) The bytes of `data`.
- (3–4) The bytes of the text.
- (1), (3) The default options: level 3, the content's checksum and size, no dictionary.

(3–4) come from [mixin::compressor::compress](../mixin/compressor/compress.md), the forms of text of every compressor.
The text is only read, so it is taken as a [string_view](../../core/aliases.md) and read where it lies: a
[string](../../core/string/README.md) or a piece of one, a `std::string`, a literal or a pointer, each up to its
NUL, an array without a NUL being no text there, as for `std::string_view`; a text built on each call (a type
with only an `as_string()`) is passed as its `.as_string()`. A `vector<byte>`, a `slice<const byte>` or a span goes
to (1–2) and no text does, so the two never tie.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to compress |
| `text` | the text to compress, its bytes as they are (UTF-8) |
| `o` | the level, the checksum, the content's size, the window, a dictionary ([options](../zstd-options.md)) |

## Return value

The compressed bytes, a new vector.

## Complexity

Linear in the size of the data, by a factor the level sets.

## Exceptions

- (1), (3) None.
- (2), (4) `std::invalid_argument` when `window_log` is not 0 and outside 10 to 31, or 31 with a dictionary.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    println("{}", compress::zstd::compress(string()).size());
    println("{}", compress::zstd::compress(string("x").repeat(1000)).size());
    println("{}", compress::zstd::compress(string("x").repeat(1000), {.checksum = false}).size());
    try {
        compress::zstd::compress("x", {.window_log = 9});
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
13
15
11
compress::zstd: a window_log of 10..31
```

## See also

- [decompress](decompress.md): the other way
- [zstd::writer](../zstd-writer/README.md): a stream
- [mixin::compressor::compress](../mixin/compressor/compress.md): the forms for any text
- [sgcl::compress::zstd](README.md)
