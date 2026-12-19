[sgcl](../../README.md) › [compress](../README.md) › [gzip](README.md)

# sgcl::compress::gzip::decompress

```cpp
static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;                     // (1)
static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;    // (2)
```

Decompresses the whole of a gzip stream at once: every member, one after another, as gunzip and Go read them, each
its own DEFLATE stream (a match that reaches back into the member before is `errc::corrupt`, as the reader has it). Bytes
after the last member that are not another one are `errc::invalid_header` (fewer than a header's ten bytes,
`errc::unexpected_end`), as in Go. The length the last member's trailer states is taken as a hint for the first buffer,
no larger than 16 times the data and 64 KB (ordinary data's output gets its exact size at once), which grows by
doubling past that or when the hint is wrong (a member's length is kept modulo 2^32). The output stops at the limits'
`max_size` (1 GiB unless told otherwise) with `errc::too_large`: data from outside may decompress a thousand times
over. A member's header is bounded too, though the format sets no bound: a name or a comment that ends past the
header's first 1 MiB is `errc::too_large` ("gzip: header longer than 1 MiB"), the search for its end stopping there,
as a [reader](../gzip-reader/README.md) holds it.

- (1) With the default [limits](../limits.md): 1 GiB of output.
- (2) With the limits given.

## How it works

The output is decoded into one vector, sized at first by the hint above and doubled as the data needs. The vector
returned keeps a capacity of at most the largest of twice its size, 8 times the input and 4 KiB, and up to a sixteenth
more for the allocator's size classes: a room past that is given back at the return, by one copy of the result into a
block of its size, and within it nothing is copied. Ordinary data stays within it: a megabyte decompressed from text or
from noise is returned with no copy.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the compressed bytes |
| `l` | the bound on the output ([limits](../limits.md)) |

## Return value

The decompressed bytes, or the [error](../error/README.md): a header that is not gzip's (`errc::invalid_header`), a method
other than deflate (`errc::unsupported`), the data as for flate (`errc::corrupt`, `errc::unexpected_end`), a CRC-32 that
does not match (`errc::checksum`) or a length that does not (`errc::corrupt`), output past `max_size` or a header
past 1 MiB (`errc::too_large`).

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
    auto packed = compress::gzip::compress("hello, hello, hello");
    auto back = compress::gzip::decompress(packed);
    println("{}", string(slice<const byte>(*back)));

    auto small = compress::gzip::decompress(packed, {.max_size = 5});
    println("{}", small.error().message());

    packed.pop_back();  // cut short
    println("{}", compress::gzip::decompress(packed).error().message());
}
```

Output:

```text
hello, hello, hello
offset 20: decompressed data past the limit
offset 20: unexpected end of data
```

## See also

- [compress](compress.md): the other way
- [gzip::reader](../gzip-reader/README.md): a stream
- [limits](../limits.md)
- [sgcl::compress::gzip](README.md)
