[sgcl](../../README.md) › [compress](../README.md) › [brotli](README.md)

# sgcl::compress::brotli::decompress

```cpp
static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;                     // (1)
static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;    // (2)
```

Decompresses a whole brotli stream at once, to its last meta-block: metadata meta-blocks passed over, stored ones
copied, the commands of the compressed ones carried out, copies from the static dictionary transformed. The window the
stream's header asks for is checked against `max_memory` first; an output that grows past `max_size` stops there. The
stream must end where the data does: bytes after its last meta-block are not another stream (the format has no frame
for one).

1. With the default [limits](../limits.md).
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
| `l` | the bounds on the stream's window and the output ([limits](../limits.md)) |

## Return value

The decompressed bytes, or the [error](../error/README.md): a prefix code that is not complete, a context map past its
trees, a distance before the data or past the dictionary, a meta-block that does not hold what its length says,
padding bits that are not zero, bytes after the end (`errc::corrupt`), the large-window extension
(`errc::invalid_header`), data cut short (`errc::unexpected_end`), a window or an output past the limits
(`errc::too_large`).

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
    auto packed = compress::brotli::compress("a message", {.level = 5});
    println("{}", string(slice<const byte>(*compress::brotli::decompress(packed))));

    packed.push_back(byte(0));  // a byte after the stream's end
    println("{}", compress::brotli::decompress(packed).error().message());
}
```

Output:

```text
a message
offset 11: brotli: bytes after the end of the stream
```

## See also

- [compress](compress.md): the other way
- [brotli::reader](../brotli-reader/README.md): a stream
- [limits](../limits.md)
- [sgcl::compress::brotli](README.md)
