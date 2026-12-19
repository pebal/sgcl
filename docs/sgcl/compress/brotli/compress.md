[sgcl](../../README.md) › [compress](../README.md) › [brotli](README.md)

# sgcl::compress::brotli::compress

```cpp
static vector<byte> compress(span<const byte> data) noexcept;             // (1)
static vector<byte> compress(span<const byte> data, const options& o);    // (2)
static vector<byte> compress(string_view text) noexcept;                  // (3), from compress::mixin::compressor
static vector<byte> compress(string_view text, const options& o);         // (4), from compress::mixin::compressor
```

Compresses the whole of the data at once into one brotli stream: the window's size, no larger than the data needs,
then meta-blocks of up to 1 MB of input (256 KB below quality 5), each with prefix codes of its own, or stored as it
is where that would not make it smaller, the last marked as the last. The meta-blocks are compressed straight from the
data, each one's history the data before it. Empty data is a stream of one byte.

- (1–2) The bytes of `data`.
- (3–4) The bytes of the text.
- (1), (3) The default options: quality 11, a window of 2^22 - 16 bytes.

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
| `o` | the quality and the window ([options](../brotli-options.md)) |

## Return value

The compressed bytes, a new vector.

## Complexity

Linear in the size of the data, by a factor the quality sets.

## Exceptions

- (1), (3) None.
- (2), (4) `std::invalid_argument` when `window_log` is outside 10 to 24.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    println("{}", compress::brotli::compress(string()).size());
    println("{}", compress::brotli::compress(string("x").repeat(1000)).size());
    println("{}", compress::brotli::compress(string("x").repeat(1000), {.level = 0}).size());
    try {
        compress::brotli::compress("x", {.window_log = 25});
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
2
11
11
compress::brotli: a window_log of 10..24
```

## See also

- [decompress](decompress.md): the other way
- [brotli::writer](../brotli-writer/README.md): a stream
- [mixin::compressor::compress](../mixin/compressor/compress.md): the forms for any text
- [sgcl::compress::brotli](README.md)
