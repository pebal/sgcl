[sgcl](../../README.md) › [compress](../README.md) › [lzma](README.md)

# sgcl::compress::lzma::decompress

```cpp
static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;                     // (1)
static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;    // (2)
```

Decompresses the whole of an `.lzma` stream at once, the size in the header or the end marker after the data, or
both. The header is checked against the limits first: the dictionary it asks for (as large as the data when the
header gives its size) against `max_memory`, the size it gives against `max_size`, so data past them fails before any
work; an output that grows past `max_size` stops there. Nothing after the LZMA data is read.

1. With the default [limits](../limits.md): 1 GiB of output, a dictionary of up to 1 GiB.
2. With the limits given.

## How it works

The output is decoded into one vector, sized at first by a guess from the input and doubled as the data needs. The
vector returned keeps a capacity of at most the largest of twice its size, 8 times the input and 4 KiB, and up to a
sixteenth more for the allocator's size classes: a room past that is given back at the return, by one copy of the result
into a block of its size, and within it nothing is copied. Ordinary data stays within it: a megabyte decompressed from
text or from noise is returned with no copy.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the compressed bytes |
| `l` | the bounds on the dictionary and the output ([limits](../limits.md)) |

## Return value

The decompressed bytes, or the [error](../error/README.md): a properties byte past 224 (`errc::invalid_header`), data cut
short (`errc::unexpected_end`), data the format does not allow (`errc::corrupt`), a dictionary or an output past the
limits (`errc::too_large`).

## Complexity

Linear in the size of the output.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto packed = compress::lzma::compress(string("x").repeat(1 << 20));
    println("{}", compress::lzma::decompress(packed)->size());
    println("{}", compress::lzma::decompress(packed, {.max_size = 1000}).error().message());
    auto cut = slice<const byte>(packed).first(10);
    println("{}", compress::lzma::decompress(cut).error().message());
}
```

Output:

```text
1048576
offset 0: lzma: decompressed data past the limit
offset 10: lzma: unexpected end in the header
```

## See also

- [compress](compress.md): the other way
- [lzma::reader](../lzma-reader/README.md): a stream
- [limits](../limits.md)
- [sgcl::compress::lzma](README.md)
