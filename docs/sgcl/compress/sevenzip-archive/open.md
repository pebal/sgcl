[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [archive](README.md)

# sgcl::compress::sevenzip::archive::open, async_open

```cpp
static expected<archive, error> open(const string& path) noexcept;                                 // (1)
static expected<archive, error> open(const string& path, const limits& l) noexcept;                // (2)
static expected<archive, error> open(const string& path, const options& o) noexcept;               // (3)
static async::task<expected<archive, error>> async_open(string path) noexcept;                     // (4)
static async::task<expected<archive, error>> async_open(string path, limits l) noexcept;           // (5)
static async::task<expected<archive, error>> async_open(string path, options o) noexcept;          // (6)
static expected<archive, error> open(const io::random_source& source);                             // (7)
static expected<archive, error> open(const io::random_source& source, const limits& l);            // (8)
static expected<archive, error> open(const io::random_source& source, const options& o);           // (9)
static async::task<expected<archive, error>> async_open(io::random_source source);                 // (10)
static async::task<expected<archive, error>> async_open(io::random_source source, limits l);       // (11)
static async::task<expected<archive, error>> async_open(io::random_source source, options opt);    // (12)
```

Opens an archive: reads the signature header and the header at the end — decoding it first when it is packed, and
decrypting it when it is encrypted — and nothing else. The entries' data is read when it is asked for.

- (1–6) The file at `path`, opened by the archive and closed by its [close](close.md).
- (7–12) Any source read at positions that knows its size, an [io::random_source](../../io/random_source/README.md):
  an [io::file](../../io/file/README.md) the program opened (its state bound, so `open(file)` is written as it
  always was), a [net::sftp::file](../../net/sftp/file/README.md), or a class of the program's that declares
  [io::family::reader_at](../../io/family/reader_at.md) and [io::family::seeker](../../io/family/seeker.md), made
  with `make_tracked` and passed as a `tracked_ptr`. The archive holds the source as long as it lives, past the
  caller's handle too; a source the caller gave stays the caller's to close.
- (1), (4), (7), (10) With the default [limits](../limits.md) and no password.
- (2), (5), (8), (11) With the limits given: `max_entries` and `max_memory` hold the header.
- (3), (6), (9), (12) With the password and the limits (`limit`) of the [options](../sevenzip-options.md); the rest
  of the options is the writer's. The password is read at the call, by the `async_` forms too: the keys are
  made then, and the task holds them.
- (1–12) The limits the archive is opened with are its reads' limits wherever a read gives none:
  [read](read.md), `async_read`, [reader](reader.md), [walk](walk.md) and `async_walk` without limits read with
  them; a form given limits reads with those.
- (4–6), (10–12) Return a task whose reads of the signature header and the header (and a packed header's streams) go
  into managed memory the slices given to the source hold, then decode from memory: (4–6) on the
  [blocking pool](../../async/spawn_blocking.md), the file's size taken in place, (10–12) through the source's
  `async_read_at`, the class's own where it has one, `read_at` on the blocking pool otherwise, the source's size
  asked on the blocking pool before the first read.

## How it works

The archive's state holds the source as a value of three words, and every read of the headers or of a folder's
packed data is one call through the value's table, about 2 ns a buffer, against the microseconds of the read
itself. An exception the source's class throws from `read_at` is caught at that read and kept with the one
operation under way — this open, the read of an entry, a walk's decoder — never in the archive: the decoders under
it end as on a failed read, and the operation's own boundary throws it again, the same exception, to its caller.
The archive stays usable: its other entries, and the same one again once the source reads, are read as before.

A task of (10–12) asks the source's [stream_size](../../io/random_source/stream_size.md) once, before the first
read, on the blocking pool: a source's size may wait — an SFTP file's is a request the server answers, a class of
the program's may block — and a worker never waits for it. That is at most one hop to the pool and back for the
open, a few microseconds beside the reads and the decoding of the header, paid by an `io::file` the program opened
too, whose size would not have waited. The path forms (4–6) take the size of the file they opened in place, by one
`fstat`, with no hop: they are the cheaper task for an archive on the local disk.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the archive's path |
| `source` | a source of the archive read at positions: a file, an SFTP file, a class of the program's |
| `l` | the bounds of the header and of the reads ([limits](../limits.md)) |
| `o`, `opt` | the password and the limits |

## Return value

The archive, or the [error](../error/README.md): not 7z (`errc::invalid_header`), a CRC-32 of a header that does not match
(`errc::checksum`), a header the format does not allow or a name that is not UTF-16 (`errc::corrupt`), a count, a
header or a key's rounds past the limits (`errc::too_large`), an encrypted header without a password
(`errc::password_required`) or with a wrong one (`errc::wrong_password`), a failure of the file or the source, its
size among them (`errc::io`).

## Complexity

Linear in the size of the header.

## Exceptions

- (1–6) None.
- (7–12) `std::invalid_argument` ("sgcl::compress::sevenzip::archive: an empty random source") when `source` is
  empty — default-constructed, or made of an empty `io::file` or a null pointer — at the call, before anything is
  read; (10–12) throw it before a task is made. What the source's class throws from its size or a read reaches
  the caller of (7–9).
- (4–6), (10–12) The task's own exceptions are the task's, the source's among them, from its size as from its
  reads: its `co_await` rethrows them, the same exception.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    {
        // the names hidden too
        compress::sevenzip::writer w("secret.7z", {.password = "correct horse"});
        w.add("plan.txt", string("meet at noon\n").as_span());
        if (auto done = w.close(); !done) println("{}", done.error().message());
    }
    auto none = compress::sevenzip::archive::open("secret.7z");
    println("{}", none.error().message());
    auto wrong = compress::sevenzip::archive::open("secret.7z", {.password = "battery staple"});
    println("{}", wrong.error().message());
    auto a = compress::sevenzip::archive::open("secret.7z", {.password = "correct horse"});
    println("{}", a->reader("plan.txt")->read_all_text().value_or(string("?")));
    if (auto done = a->close(); !done) println("{}", done.error().message());
    io::remove("secret.7z");
}
```

Output:

```text
offset 64: 7z: password required
offset 64: 7z: wrong password
meet at noon

```

## See also

- [from](from.md): an archive in memory
- [io::random_source](../../io/random_source/README.md): what a source read at positions is made from
- [sgcl::compress::sevenzip::archive](README.md)
