[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [archive](README.md)

# sgcl::compress::zip::archive::read, async_read

```cpp
expected<vector<byte>, error> read(const entry& e) const;                                   // (1)
expected<vector<byte>, error> read(const entry& e, const limits& l) const;                  // (2)
expected<vector<byte>, error> read(string_view name) const;                                 // (3)
expected<vector<byte>, error> read(string_view name, const limits& l) const;                // (4)
async::task<expected<vector<byte>, error>> async_read(const entry& e) const noexcept;       // (5)
async::task<expected<vector<byte>, error>> async_read(entry e, limits l) const noexcept;    // (6)
```

Reads an entry's data whole, decompressed and checked as its [reader](reader.md) checks it. The entry's size, as
the central directory gives it, is held against the limits' `max_size` before a byte is read, so that neither a zip
bomb nor entries overlapping the same data take more than the limit. For an archive in memory the vector is made at
that size only as far as the entry's compressed bytes can make it (no more of them than the archive holds from the
entry on) — a stored entry its own bytes, a deflated one 1032 times them, the other methods 64 KB; for an archive
read from a source (a file, any random source), whose size is the source's own figure, at 64 KB. It grows by
doubling as the data comes: a directory that says 1 GiB over ten bytes of data costs no gigabyte, and fails
`errc::corrupt` at the end of those bytes, and neither does a source that claims a size it does not hold.

- (1), (3), (5) With the archive's [limits](../limits.md): those it was [opened](open.md) with, the defaults (1 GiB)
  where the open took none.
- (2), (4), (6) With the limits given: `max_size` bounds the entry's size, before a byte is read, and `max_memory`
  the decoders' memory, an LZMA or xz entry's dictionary and a zstd entry's window, refused before it is taken: the
  failure is `errc::io`, its [io_error](../error/io_error.md)'s code `errc::too_large`, as every failure of those
  decoders under zip is reported.
- (3–4) The first entry of the name.
- (5–6) Return a task that reads in the same way; a read of the archive's source goes through its `async_read_at`,
  the class's own where it has one, `read_at` on the [blocking pool](../../async/spawn_blocking.md) otherwise, into
  managed memory, and the task lets the worker go every 64 KB decompressed.

## How it works

The vector returned keeps a capacity of at most the largest of twice its size and 4 KiB, and up to a sixteenth more for
the allocator's size classes: its room, made and doubled as above, is no larger than the size the central directory
states, and a room past that bound is given back at the return by one copy of the result into a block of its size;
within it nothing is copied.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the entry |
| `name` | the entry's name |
| `l` | the bounds on the entry's size and its decoders' memory ([limits](../limits.md)) |

## Return value

The data, or the [error](../error/README.md): the entry past `max_size` (`errc::too_large`), a decoder's memory past
`max_memory` (`errc::io` with `errc::too_large`), no entry of the name (`errc::invalid_argument`), the entry's own
errors (`errc::corrupt`, among them a local header that differs from the central record, `errc::checksum`,
`errc::unsupported`), a failure of the source (`errc::io`).

## Complexity

Linear in the size of the entry.

## Exceptions

- (1–4) What the class of a source of the program's throws from `read_at`, the same exception, caught at the read
  of the source and thrown again here; the archive stays usable, its other entries and this one again once the
  source reads. An archive in memory, of a path, an [io::file](../../io/file/README.md) or an SFTP file throws none.
- (1–4) `length_error` when the limits allow it (those given, or the archive's: an archive opened with
  `limits{UINT64_MAX}`) and the data itself grows past what a vector holds (`PTRDIFF_MAX`); none with a bound under
  it. A size the archive only claims is no exception: the vector grows as the data comes.
- (5–6) None at the call; what the source throws reaches the task's `co_await`.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::zip::writer w(archive);
    w.add("big.txt", string("x").repeat(1 << 20).as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::zip::archive::from(archive.data());
    println("{}", a->read("big.txt")->size());
    println("{}", a->read("big.txt", {.max_size = 1000}).error().message());
}
```

Output:

```text
1048576
offset 0: zip: entry big.txt: larger than the limit
```

## See also

- [reader](reader.md): the data as a stream
- [limits](../limits.md)
- [sgcl::compress::zip::archive](README.md)
