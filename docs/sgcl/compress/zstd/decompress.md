[sgcl](../../README.md) › [compress](../README.md) › [zstd](README.md)

# sgcl::compress::zstd::decompress

```cpp
static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;                      // (1)
static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;     // (2)
static expected<vector<byte>, error> decompress(span<const byte> data, const options& o) noexcept;    // (3)
static expected<vector<byte>, error> decompress(span<const byte> data, const options& o,              // (4)
                                                const limits& l) noexcept;
```

Decompresses the whole of zstd data at once: every frame there is, one after another, skippable frames passed over,
the content's checksum compared where a frame carries it and the content's size, where it gives one, held to the size
decoded. A frame's header is checked against the limits first: its content size, when it gives one, against
`max_size`, so data past it fails before any work; an output that grows past `max_size` stops there. No window is
made without a dictionary (the result is the history), so a frame's window is not held against `max_memory` here,
as libzstd's one-shot decoding takes it (a window descriptor past 2^31 bytes and its mantissa, which no encoder makes
and libzstd refuses too, is `errc::too_large`); a [reader](../zstd-reader/README.md), which holds the window,
refuses one past the limit, and so do (3) and (4), which decode through one. Without a dictionary every block is decoded straight into the result; the room set aside for
a content size the header gives is no more than 16 times the input's bytes from the frame on (the frame's and those
after it, plus 64 KB), and it doubles as the blocks come, so a header saying a gigabyte over a few bytes takes none of
it. A match reaches back to
the frame's start while the frame is shorter than its window, and no farther than the window before its block after
that (`errc::corrupt`), as a stream reads it.

1. With the default [limits](../limits.md) and no dictionary.
2. With the limits given.
3. With the dictionary of the options (the only part read), checked against the id a frame names.
4. Both.

## How it works

The output is decoded into one vector. A frame whose header gives its content size, believed whole (any size up to
64 KiB; past it, as far as 16 times the input's bytes from the frame on and 64 KiB make it), gets a room of exactly that size and 32
bytes of the decoder's slack: a frame of 64 bytes allocates one block of about a hundred bytes, whatever `l` says. A
frame without a size, or one whose header says more than the input from it on can make, gets 64 KiB at least, doubled as the data
needs; frames one after another grow the same vector, by doubling. The vector returned
keeps a capacity of at most the largest of twice its size, 8 times the input and 4 KiB, and up to a sixteenth more for
the allocator's size classes: a room past that (a first room of more than a hundred kilobytes past a short result) is
given back at the return, by one copy of the result into a block of its size, and within it nothing is copied. Ordinary
data stays within it: a megabyte decompressed from text or from noise is returned with no copy. A result of a few
kilobytes, decoded into the first room, is copied once: a few kilobytes.

The work of a decode without a dictionary — a block's literals and the decoding tables, 153 676 bytes — is the calling
thread's: the thread's first such call makes it, and the calls after it take it again, so a call allocates nothing but
its result, the same for a frame of tens of bytes as for a large one. The thread keeps it, a block of 160 KiB of plain memory
(the macOS allocator's for its 153 676 bytes; another allocator's size class may differ), for as long as it keeps
under 2 MiB of such scratch in all (it is let go otherwise, and made again by the next call); a call made while the
thread's own is in use makes one for itself. A pool of N worker threads that ever decompress keeps N such blocks,
N × 160 KiB. It is not zeroed between calls: the literals of the
thread's last block stay in it until the next decompress writes over them. (3) and (4) decode through a reader, which
makes its own window and tables.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the compressed bytes |
| `l` | the bounds on a frame's window and the output ([limits](../limits.md)) |
| `o` | the dictionary ([options](../zstd-options.md)) |

## Return value

The decompressed bytes, or the [error](../error/README.md): not zstd, reserved bits set, or something else after a
frame (`errc::invalid_header`), the checksum that does not match (`errc::checksum`), a table that is not valid, a block
larger than the frame allows, a match before the data, a content size that differs (`errc::corrupt`), a frame made
with a dictionary read without it or with another (`errc::dictionary_required`), data cut short
(`errc::unexpected_end`), a window or an output past the limits (`errc::too_large`).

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
    auto a = compress::zstd::compress("first frame, ");
    auto b = compress::zstd::compress("second frame");
    a.insert(a.end(), b.begin(), b.end());  // as `cat a.zst b.zst`
    println("{}", string(slice<const byte>(*compress::zstd::decompress(a))));

    a[a.size() - 2] ^= byte(1);  // a bit of the second frame's checksum flipped
    println("{}", compress::zstd::decompress(a).error().message());
}
```

Output:

```text
first frame, second frame
offset 47: zstd: the content checksum does not match
```

## See also

- [compress](compress.md): the other way
- [zstd::reader](../zstd-reader/README.md): a stream
- [limits](../limits.md)
- [sgcl::compress::zstd](README.md)
