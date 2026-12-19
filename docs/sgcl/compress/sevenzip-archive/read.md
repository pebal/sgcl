[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [archive](README.md)

# sgcl::compress::sevenzip::archive::read, async_read

```cpp
expected<vector<byte>, error> read(const entry& e) const;                                   // (1)
expected<vector<byte>, error> read(const entry& e, const limits& l) const;                  // (2)
expected<vector<byte>, error> read(string_view name) const;                                 // (3)
expected<vector<byte>, error> read(string_view name, const limits& l) const;                // (4)
async::task<expected<vector<byte>, error>> async_read(const entry& e) const noexcept;       // (5)
async::task<expected<vector<byte>, error>> async_read(entry e, limits l) const noexcept;    // (6)
```

Reads an entry's data whole, decompressed and checked as its [reader](reader.md) checks it. The entry's end in its
folder (its offset and its size) is held against the limits' `max_size` before a byte is read: the read decodes the
folder from its start, the entries before this one too, and that is what the limit bounds. Where an earlier read of
the folder, with the same limits, ended before this entry, its decoder goes on from there instead (the archive keeps
the last read's decoder while its folder goes on, its memory with it: the folder's dictionary or model): the entries
of a solid folder read in their order decode it once. The vector is made at 64 KB
and grows by doubling as the data comes, to the entry's size: a header of a few bytes that says 1 GiB costs no
gigabyte, and fails at the end of the data it has.

- (1), (3), (5) With the archive's [limits](../limits.md): those it was [opened](open.md) with, the defaults (1 GiB)
  where the open took none.
- (2), (4), (6) With the limits given.
- (3–4) The first entry of the name.
- (5–6) Return a task: an archive over a source (a file, an SFTP file, the program's) is decoded on the
  [blocking pool](../../async/spawn_blocking.md), the job holding the archive and the result; one in memory on the
  worker, which it lets go every 64 KB.

## How it works

The vector returned keeps a capacity of at most the largest of twice its size and 4 KiB, and up to a sixteenth more for
the allocator's size classes: its room, made and doubled as above, is no larger than the entry's size the header states,
and a room past that bound is given back at the return by one copy of the result into a block of its size; within it
nothing is copied.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the entry |
| `name` | the entry's name |
| `l` | the bounds on the entry's end in its folder and the folder's decoders ([limits](../limits.md)) |

## Return value

The data, or the [error](../error/README.md): the entry's end past `max_size` (`errc::too_large`), no entry of the name
(`errc::invalid_argument`), the data's errors (`errc::password_required`, `errc::wrong_password`, `errc::checksum`,
`errc::corrupt`, `errc::unsupported`), a failure of the source (`errc::io`).

## Complexity

Linear in the size of the entry's folder up to the end of the entry; from the end of the entry read before it in the
folder when that one was the last read.

## Exceptions

- (1–4) What the class of a source of the program's throws from `read_at`, the same exception, caught at the read
  of the source and thrown again here; the archive stays usable, its other entries and this one again once the
  source reads. An archive in memory, of a path, an [io::file](../../io/file/README.md) or an SFTP file throws none.
- (2), (4) `length_error` when the limits allow it and the data itself grows past what a vector holds (`PTRDIFF_MAX`);
  none with a bound under it. A size the archive only claims is no exception: the vector grows as the data comes.
- (5–6) None at the call; what the source throws reaches the task's `co_await`.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::sevenzip::writer w(archive);
    w.add("big.txt", string("x").repeat(1 << 20).as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::sevenzip::archive::from(archive.data());
    println("{}", a->read("big.txt")->size());
    println("{}", a->read("big.txt", {.max_size = 1000}).error().message());
}
```

Output:

```text
1048576
7z: entry big.txt: larger than the limit
```

## See also

- [reader](reader.md), [walk](walk.md)
- [sgcl::compress::sevenzip::archive](README.md)
