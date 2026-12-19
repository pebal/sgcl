[sgcl](../../README.md) › [compress](../README.md) › [zlib](README.md)

# sgcl::compress::zlib::compress

```cpp
static vector<byte> compress(span<const byte> data) noexcept;                      // (1)
static vector<byte> compress(span<const byte> data, const options& o) noexcept;    // (2)
static vector<byte> compress(string_view text) noexcept;                           // (3), from compress::mixin::compressor
static vector<byte> compress(string_view text, const options& o) noexcept;         // (4), from compress::mixin::compressor
```

Compresses the whole of the data at once into a zlib stream: the two-byte header, the DEFLATE data and the Adler-32 of
the data, at the [level](../level/README.md) of the options (6 unless told otherwise). With a dictionary in the options, the
header names it by its Adler-32 (FDICT), and the reader must be given the same bytes. It never fails: any bytes
compress.

- (1–2) The bytes of `data`.
- (3–4) The bytes of the text.

(3–4) come from [mixin::compressor::compress](../mixin/compressor/compress.md), the forms of text of every compressor.
The text is only read, so it is taken as a [string_view](../../core/aliases.md) and read where it lies: a
[string](../../core/string/README.md) or a piece of one, a `std::string`, a literal or a pointer, each up to its
NUL, an array without a NUL being no text there, as for `std::string_view`; a text built on each call (a type
with only an `as_string()`) is passed as its `.as_string()`. A `vector<byte>`, a `slice<const byte>` or a span goes
to (1–2) and no text does, so the two never tie.

The encoder's tables and the room the output is gathered in are lent by the thread, kept from one call to the next,
so a small compress allocates its result and not, again, its tables. The tables, about 0.9 MB at level 6, are managed
memory, which the collector's trigger counts with the live heap, so it lets a little more garbage gather between
cycles: a loop of compresses of 8 MB peaks at 33.3 MB, against 30.7 MB with the tables in plain memory.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to compress |
| `text` | the text to compress, its bytes as they are (UTF-8) |
| `o` | the level and a preset dictionary ([options](../zlib-options.md)) |

## Return value

The compressed bytes, a new vector.

## Complexity

Linear in the size of the data, by a factor the level sets.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = string("the same words, the same words again and again. ").repeat(100);
    println("{}", compress::zlib::compress(text).size());
    println("{}", compress::zlib::compress(text, {.level = compress::level::fastest}).size());
    println("{}", compress::zlib::compress("").size());
}
```

Output:

```text
71
111
8
```

## See also

- [decompress](decompress.md): the other way
- [zlib::writer](../zlib-writer/README.md): a stream
- [mixin::compressor::compress](../mixin/compressor/compress.md): the forms for any text
- [sgcl::compress::zlib](README.md)
