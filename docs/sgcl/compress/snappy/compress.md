[sgcl](../../README.md) › [compress](../README.md) › [snappy](README.md)

# sgcl::compress::snappy::compress

```cpp
static vector<byte> compress(span<const byte> data) noexcept;    // (1)
static vector<byte> compress(string_view text) noexcept;         // (2), from compress::mixin::compressor
```

Compresses the whole of the data at once in Snappy's framing format: the stream identifier, then a chunk for every
64 KB of data, compressed, or stored as it is where compressing would not save an eighth, each with the masked CRC-32C
of its data. Empty data is the identifier alone. The compressor's table is the thread's, kept from one call to the
next, so a small compress allocates only its result.

1. The bytes of `data`.
2. The bytes of the text.

(2) comes from [mixin::compressor::compress](../mixin/compressor/compress.md), the forms of text of every compressor.
The text is only read, so it is taken as a [string_view](../../core/aliases.md) and read where it lies: a
[string](../../core/string/README.md) or a piece of one, a `std::string`, a literal or a pointer, each up to its
NUL, an array without a NUL being no text there, as for `std::string_view`; a text built on each call (a type
with only an `as_string()`) is passed as its `.as_string()`. A `vector<byte>`, a `slice<const byte>` or a span goes
to (1) and no text does, so the two never tie.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to compress |
| `text` | the text to compress, its bytes as they are (UTF-8) |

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
    println("{}", compress::snappy::compress(string()).size());
    println("{}", compress::snappy::compress("hello").size());
    println("{}", compress::snappy::compress(string("x").repeat(1000)).size());
}
```

Output:

```text
10
23
70
```

## See also

- [decompress](decompress.md): the other way
- [compress_block](compress_block.md): no framing
- [snappy::writer](../snappy-writer/README.md): a stream
- [mixin::compressor::compress](../mixin/compressor/compress.md): the forms for any text
- [sgcl::compress::snappy](README.md)
