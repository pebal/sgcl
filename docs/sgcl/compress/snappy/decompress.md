[sgcl](../../README.md) › [compress](../README.md) › [snappy](README.md)

# sgcl::compress::snappy::decompress

```cpp
static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;                     // (1)
static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;    // (2)
```

Decompresses the whole of framed Snappy data at once: every chunk of every stream, each chunk's masked CRC-32C
compared, padding and the skippable chunks passed over; an output that grows past the limits' `max_size` stops there.

1. With the default [limits](../limits.md): 1 GiB of output.
2. With the limits given.

## How it works

The output is decoded into one vector, sized at first by a guess and doubled as the data needs. The vector returned
keeps a capacity of at most the largest of twice its size, 8 times the input and 4 KiB, and up to a sixteenth more for
the allocator's size classes: a room past that (a first room of more than a hundred kilobytes past a short result) is
given back at the return, by one copy of the result into a block of its size, and within it nothing is copied. Ordinary
data stays within it: a megabyte decompressed from text or from noise is returned with no copy. A result of a few
kilobytes, decoded into the first room, is copied once: a few kilobytes.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the compressed bytes |
| `l` | the bound on the output ([limits](../limits.md)) |

## Return value

The decompressed bytes, or the [error](../error/README.md): a whole first chunk that is not the stream identifier, or
a wrong identifier (`errc::invalid_header`), a chunk's checksum that does not match (`errc::checksum`), a reserved
chunk that may not be skipped, a chunk of more than 64 KB of data, a copy before the data, a block whose data differs
from its length (`errc::corrupt`), data cut short, no data at all and a first chunk of another kind cut short included
(`errc::unexpected_end`: a chunk is taken whole before its kind is looked at, where the
[reader](../snappy-reader/README.md) answers `errc::invalid_header` at the chunk's header), an output past the limit
(`errc::too_large`).

## Complexity

Linear in the size of the output.

## Exceptions

None.

## Notes

No data is no stream: the format begins every stream with its identifier, which [compress](compress.md) writes
alone for no data. A writer of another library may write no bytes for
no data (the Go package `github.com/klauspost/compress/snappy` does), which this function answers with
`errc::unexpected_end`.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto a = compress::snappy::compress("first stream, ");
    auto b = compress::snappy::compress("second stream");
    a.insert(a.end(), b.begin(), b.end());  // two streams, read as one
    println("{}", string(slice<const byte>(*compress::snappy::decompress(a))));

    a[a.size() - 1] ^= byte(1);  // a bit of the second stream's data flipped
    println("{}", compress::snappy::decompress(a).error().message());
}
```

Output:

```text
first stream, second stream
offset 46: snappy: a chunk's checksum does not match
```

## See also

- [compress](compress.md): the other way
- [decompress_block](decompress_block.md): a block without framing
- [snappy::reader](../snappy-reader/README.md): a stream
- [sgcl::compress::snappy](README.md)
