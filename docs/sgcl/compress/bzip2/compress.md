[sgcl](../../README.md) › [compress](../README.md) › [bzip2](README.md)

# sgcl::compress::bzip2::compress

```cpp
static vector<byte> compress(span<const byte> data) noexcept;                      // (1)
static vector<byte> compress(span<const byte> data, const options& o) noexcept;    // (2)
static vector<byte> compress(string_view text) noexcept;                           // (3), from compress::mixin::compressor
static vector<byte> compress(string_view text, const options& o) noexcept;         // (4), from compress::mixin::compressor
```

Compresses the whole of the data at once into one bzip2 stream, as `bzip2 -N` writes it: `BZh` and the level, the
blocks — each the data after the first run-length pass, up to 100 KB × level less 19 bytes, sorted by the
Burrows-Wheeler transform, moved to front, its runs of zeros in base 2, coded by two to six Huffman tables — with the
CRC of each block's bytes, and the end of the stream with the CRC of the blocks' CRCs. Empty data is a stream of no
block, 14 bytes.

- (1–2) The bytes of `data`.
- (3–4) The bytes of the text.
- (1), (3) The default level, 9: blocks of 900 KB.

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
| `o` | the level ([options](../bzip2-options.md)) |

## Return value

The compressed bytes, a new vector.

## Complexity

Linear in the size of the data.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = string("the same words, the same words, the same words again. ").repeat(100);
    println("{}", compress::bzip2::compress(string()).size());
    println("{}", compress::bzip2::compress(text).size());
    println("{}", compress::bzip2::compress(text, {.level = 1}).size());
}
```

Output:

```text
14
91
91
```

## See also

- [decompress](decompress.md): the other way
- [bzip2::writer](../bzip2-writer/README.md): a stream
- [mixin::compressor::compress](../mixin/compressor/compress.md): the forms for any text
- [sgcl::compress::bzip2](README.md)
