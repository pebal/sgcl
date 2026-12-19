[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [archive](README.md)

# sgcl::compress::zip::archive::open, async_open

```cpp
static expected<archive, error> open(const string& path) noexcept;                               // (1)
[[nodiscard]]
static expected<archive, error> open(const string& path, const limits& l) noexcept;              // (2)
static expected<archive, error> open(const string& path, const options& o) noexcept;             // (3)
static async::task<expected<archive, error>> async_open(string path) noexcept;                   // (4)
static async::task<expected<archive, error>> async_open(string path, limits l) noexcept;         // (5)
static async::task<expected<archive, error>> async_open(string path, options o) noexcept;        // (6)
static expected<archive, error> open(const io::random_source& source);                           // (7)
[[nodiscard]]
static expected<archive, error> open(const io::random_source& source, const limits& l);          // (8)
static expected<archive, error> open(const io::random_source& source, const options& o);         // (9)
static async::task<expected<archive, error>> async_open(io::random_source source);               // (10)
static async::task<expected<archive, error>> async_open(io::random_source source, limits l);     // (11)
static async::task<expected<archive, error>> async_open(io::random_source source, options o);    // (12)
```

Opens an archive: finds the end record at the end of its source, and reads the central directory, where the archive
lists its entries, in pieces of 256 KB, and nothing else. The entries' data is read when it is asked for, at offsets
of the source.

- (1–6) The file at `path`, opened by the archive and closed by its [close](close.md); a failure closes it.
- (7–12) Any source read at positions that knows its size, an [io::random_source](../../io/random_source/README.md):
  an [io::file](../../io/file/README.md) the program opened (its state bound, so `open(file)` is written as it
  always was), a [net::sftp::file](../../net/sftp/file/README.md), or a class of the program's that declares
  [io::family::reader_at](../../io/family/reader_at.md) and [io::family::seeker](../../io/family/seeker.md), made
  with `make_tracked` and passed as a `tracked_ptr`. The archive holds the source as long as it lives, past the
  caller's handle too; a source the caller gave stays the caller's to close.
- (1), (4), (7), (10) With the default [limits](../limits.md) and no password.
- (2), (5), (8), (11) With the limits given: `max_size` and `max_memory` bound the reads (`max_entries` is
  extract's; the central directory's records are bounded by its bytes).
- (3), (6), (9), (12) With the [options](../zip-options.md)' password, which the encrypted entries are read with,
  and their limits of the reads, `max_size` (0: no bound) and `max_memory`. The password is copied at the call into
  plain memory of the archive's own, zeroed by [close](close.md) (after which no encrypted entry is read) or, for an
  archive never closed, when the collector frees the archive's state; the options keep their own copy, and the task
  of (6) or (12) needs nothing of them. The rest of the options is the writer's and extract's.
- (1–12) The limits the archive is opened with are its reads' limits wherever a read gives none:
  [read](read.md), `async_read` and [reader](reader.md) without limits read with them, an entry's size held against
  `max_size` and its decoders (an LZMA or xz dictionary, a zstd window) against `max_memory`; a form given limits
  reads with those.
- (4–6) Return a task whose reads of the file run on the [blocking pool](../../async/spawn_blocking.md), into one
  managed buffer for the open; the file's size is taken in place.
- (10–12) Return a task that asks the source's size on the [blocking pool](../../async/spawn_blocking.md) before its
  first read, and whose reads go through the source's `async_read_at` — the class's own where it has one, `read_at`
  on the blocking pool otherwise — into one managed buffer for the open.

## How it works

The archive's state holds the source as a value of three words, and every read of the directory or of an entry
is one call through the value's table, about 2 ns a buffer, against the microseconds of the read itself. An
exception the source's class throws from `read_at` is caught at that read and kept with the one operation under
way — this open, or the read of an entry that met it — never in the archive: the decoders under it end as on a
failed read, and the operation's own boundary throws it again, the same exception, to its caller. The archive
stays usable: its other entries, and the same one again once the source reads, are read as before.

A task of (10–12) asks the source's [stream_size](../../io/random_source/stream_size.md) once, before the first read,
on the blocking pool: a source's size may wait — an SFTP file's is a request the server answers, a class of the
program's may block — and a worker never waits for it. That is at most one hop to the pool and back for the open, a
few microseconds beside the reads of the directory, paid by an `io::file` the program opened too, whose size would
not have waited. The path forms (4–6) take the size of the file they opened in place, by one `fstat`, with no hop:
they are the cheaper task for an archive on the local disk.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the archive's path |
| `source` | a source of the archive read at positions: a file, an SFTP file, a class of the program's |
| `l` | the bounds of the reads: an entry's size and its decoders' memory ([limits](../limits.md)) |
| `o` | the password of the encrypted entries and the bounds of the reads ([options](../zip-options.md)) |

## Return value

The archive, or the [error](../error/README.md): no end of central directory (`errc::invalid_header`, "not a zip file"), a
directory that cannot be read or a count of entries it does not hold (`errc::corrupt`, `errc::invalid_header`), a
comment that runs past the end (`errc::unexpected_end`), a failure of the file or the source, its size among them
(`errc::io`).

## Complexity

Linear in the size of the central directory.

## Exceptions

- (1–6) None.
- (7–12) `std::invalid_argument` ("sgcl::compress::zip::archive: an empty random source") when `source` is empty —
  default-constructed, or made of an empty `io::file` or a null pointer — at the call, before anything is read;
  (10–12) throw it before a task is made. What the source's class throws from its size or a read reaches the caller
  of (7–9).
- (4–6), (10–12) The task's own exceptions are the task's, the source's among them, from its size as from its reads:
  its `co_await` rethrows them, the same exception.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    {
        io::writer file = *io::create("notes.zip");
        compress::zip::writer w(file);
        w.add("notes.txt", string("remember the milk\n").as_span());
        if (auto done = w.close(); !done) println("{}", done.error().message());
        if (auto done = file.close(); !done) println("{}", done.error().message());
    }
    auto a = compress::zip::archive::open("notes.zip");
    println("{} entry", a->entries().size());
    if (auto done = a->close(); !done) println("{}", done.error().message());

    println("{}", compress::zip::archive::open("missing.zip").error().message());
    io::remove("notes.zip");
}
```

Output:

```text
1 entry
input/output error: open missing.zip: No such file or directory
```

From any source: a file the program opened, a source of the program's, and an empty one:

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

#include <algorithm>
#include <stdexcept>

using namespace sgcl;

// A random source of the program's: bytes in memory, read at any offset
struct memory_source {
    using families = sgcl::families<io::family::reader_at, io::family::seeker>;
    vector<byte> bytes;
    uint64_t pos = 0;
    expected<size_t, io::error> read_at(span<byte> out, uint64_t offset) {
        if (offset >= bytes.size()) {
            return size_t(0);
        }
        size_t n = std::min<size_t>(out.size(), bytes.size() - offset);
        std::copy_n(bytes.begin() + offset, n, out.begin());
        return n;
    }
    expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) {
        uint64_t base = from == io::seek_from::current ? pos : 0;
        if (from == io::seek_from::end) {
            base = bytes.size();
        }
        pos = base + offset;
        return pos;
    }
    expected<uint64_t, io::error> stream_size() { return bytes.size(); }
};

int main() {
    io::buffer out;
    compress::zip::writer w(out);
    w.add("a.txt", string("from any source").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    io::write_file("a.zip", out.data());

    io::file f = *io::open("a.zip");
    auto from_file = compress::zip::archive::open(f);  // the file's state bound
    println("{}", string(slice<const byte>(*from_file->read("a.txt"))));
    if (auto done = f.close(); !done) println("{}", done.error().message());

    slice<const byte> made = out.data();
    vector<byte> bytes(made.begin(), made.end());
    tracked_ptr src = make_tracked<memory_source>(memory_source{.bytes = bytes});
    auto from_memory = compress::zip::archive::open(src);
    println("{}", from_memory->entries().size());
    try {
        (void)compress::zip::archive::open(io::random_source());  // nodiscard: it throws instead
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
    io::remove("a.zip");
}
```

Output:

```text
from any source
1
sgcl::compress::zip::archive: an empty random source
```

## See also

- [from](from.md): an archive in memory
- [io::random_source](../../io/random_source/README.md): what a source read at positions is made from
- [close](close.md)
- [sgcl::compress::zip::archive](README.md)
