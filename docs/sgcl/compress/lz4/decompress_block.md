[sgcl](../../README.md) › [compress](../README.md) › [lz4](README.md)

# sgcl::compress::lz4::decompress_block

```cpp
static expected<vector<byte>, error> decompress_block(span<const byte> data,                     // (1)
                                                      size_t max_size) noexcept;
static expected<vector<byte>, error> decompress_block(span<const byte> data, size_t max_size,    // (2)
                                                      const options& o) noexcept;
```

Decompresses one block of the LZ4 block format, with no frame: the block carries no size, so the caller gives the
most it may make, `max_size` (the size the caller kept beside the block, as `LZ4_decompress_safe`'s capacity), and a
block that makes more is `errc::too_large`. The result is the bytes the block made, at most `max_size` of them. The
room taken while it decodes is the smaller of `max_size` and 256 times the block's bytes plus 64 (no block makes
more than 255 bytes a byte of it): a `max_size` above that is not taken.

1. No dictionary.
2. With the dictionary of the options (the only part read): its last 64 KB come before the data, as when the block
   was compressed.

## How it works

The block is decoded straight into that room. The vector returned keeps a capacity of at most the largest of twice its
size, 8 times the input and 4 KiB, and up to a sixteenth more for the allocator's size classes: a room past that is
given back at the return, by one copy of the result into a block of its size, and within it nothing is copied. So a
`max_size` equal to the size the block makes costs no copy, and one far past it costs one copy of the result: a block of
1 MiB of noise decoded with a `max_size` of 1 GiB, into a room of 257 MiB, keeps 1 MiB: one copy of the result in
place of the 257 MiB room kept.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the block |
| `max_size` | the most the block may decompress to |
| `o` | the dictionary ([options](../lz4-options.md)) |

## Return value

The decompressed bytes, or the [error](../error/README.md): more than `max_size` (`errc::too_large`), a match before the
data or of offset 0 (`errc::corrupt`), a block that ends inside a sequence or after a match, or no block at all
(`errc::unexpected_end`).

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
    string text = string("a block without a frame, ").repeat(40);
    vector<byte> block = compress::lz4::compress_block(text.as_span());
    println("{}", compress::lz4::decompress_block(block, 1000)->size());
    println("{}", compress::lz4::decompress_block(block, 999).error().message());
}
```

Output:

```text
1000
offset 34: lz4: the block decodes to more than the size given
```

## See also

- [compress_block](compress_block.md): the other way
- [decompress](decompress.md): frames
- [sgcl::compress::lz4](README.md)
