[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [archive](README.md)

# sgcl::compress::sevenzip::archive::walk, async_walk

```cpp
generator<pair<entry, io::reader>> walk() const noexcept;                                // (1)
generator<pair<entry, io::reader>> walk(const limits& l) const noexcept;                 // (2)
async::generator<pair<entry, io::reader>> async_walk() const noexcept;                   // (3)
async::generator<pair<entry, io::reader>> async_walk(const limits& l) const noexcept;    // (4)
```

Gives every entry in the archive's order, each with a reader of its data, decoding each folder once: `for (auto
[e, r] : a.walk())`. A reader serves until the walk goes on, which decodes and drops what the reader has not read of
its entry and makes the reader `io::errc::closed`. An entry the walk cannot read (encrypted with no password or a
wrong one, an unsupported method, a damaged folder) has a reader that fails, and the walk goes on to the next. An
exception the class of a source of the program's throws from `read_at` under the walk's decoder reaches the caller
of the `read` of the reader that meets the failure, the same exception. An
entry whose end in its folder (its offset and its size) passes the limits' `max_size` is not reached: its reader
fails with `errc::too_large` and nothing is decoded to it, and so do the entries after it in that folder; with
`limits{UINT64_MAX}` a walk reads a folder of any size. An encrypted folder's key is made when its data is first
decoded: a walk that passes the first entries of encrypted folders by without reading them makes no key, while
going on to a later entry of a solid folder decodes what comes before it, and makes the folder's key. The archive's
[close](close.md) lets the walk's decoder of an encrypted folder go at once, the folder's key with it, or at the end
of a read or a step under way; the reader of the current entry answers `io::errc::closed` at its next read, and a
step after the close makes no use of the keys made before it, and the readers of the later entries of that folder
and of the other encrypted folders answer `io::errc::closed` too.

1. A [generator](../../core/generator/README.md) for a thread, with the archive's [limits](../limits.md): those it
   was [opened](open.md) with, the defaults (1 GiB) where the open took none.
2. With the limits given.
3. The same for a task, an [async::generator](../../async/generator/README.md): `while (auto v = co_await g.next())`,
   with the archive's limits.
4. With the limits given.

## How it works

The readers a walk hands out share its one decoder of the current folder, and the walk and its readers take turns
on it: a reader's read holds the walk to the end of its decoding, and the walk's next step — dropping what is left of
the entry, or going on to a new folder's decoder — waits for a read in progress to end. A task's read let go of while
still running on the [blocking pool](../../async/spawn_blocking.md) therefore ends before the walk goes on, never
over a decoder the step replaces; a read that starts after the step gets `io::errc::closed`. When nothing waits,
taking a turn costs no allocation and no system call; a step that finds a read in progress sleeps until the read
ends, and the collector goes on meanwhile.

## Parameters

| Parameter | Description |
|---|---|
| `l` | the bounds on a folder's decoders and on an entry's end in its folder ([limits](../limits.md)) |

## Return value

The generator of the entries and their readers.

## Complexity

Linear in the size of the archive's data.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::sevenzip::writer w(archive);
    w.add_directory("docs");
    w.add("docs/notes.txt", string("remember the milk\n").as_span());
    w.add("readme.md", string("# readme\n").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::sevenzip::archive::from(archive.data());
    for (auto [e, r] : a->walk()) {  // one decoder a folder
        if (e.is_directory || e.is_anti) {
            println("{}/", e.name);
            continue;
        }
        auto data = r.read_all();  // checked against the entry's CRC-32
        println("{} {} bytes{}", e.name, data->size(), e.is_local() ? "" : " (not a local name)");
    }
}
```

Output:

```text
docs/
docs/notes.txt 18 bytes
readme.md 9 bytes
```

## See also

- [reader](reader.md): one entry
- [sgcl::compress::sevenzip::archive](README.md)
