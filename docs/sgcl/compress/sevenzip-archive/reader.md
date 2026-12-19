[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [archive](README.md)

# sgcl::compress::sevenzip::archive::reader

```cpp
expected<io::reader, error> reader(const entry& e) const noexcept;                     // (1)
expected<io::reader, error> reader(const entry& e, const limits& l) const noexcept;    // (2)
expected<io::reader, error> reader(string_view name) const noexcept;                   // (3)
```

Makes an [io reader](../../io/reader/README.md) of an entry's data, decompressed and checked: its folder decoded from the
start and what comes before the entry dropped, the data counted to the entry's size and checked against its CRC-32.
A reader that reaches its entry's end leaves its decoder to the archive while the folder goes on, and a reader (or a
[read](read.md)) of a later entry of that folder, with the same limits, opened after it goes on from there: the entries
of a solid folder read one after another decode it once. Readers of any entries may be open at once, from any threads
(one of them takes the decoder left); entries read out of their order decode their folder from its start each, the
square of the folder's size, which [walk](walk.md) never costs. An entry without data gives a reader of nothing. An
exception the class of a source of the program's throws from `read_at` reaches the caller of the reader's `read`, the
same exception, at that read and every one after it; the archive's other readers go on. A reader of an encrypted
folder opened before the archive's [close](close.md) answers `io::errc::closed` at its next read and lets its decoder
go, the folder's key with it.

1. With the archive's [limits](../limits.md): those it was [opened](open.md) with, the defaults (1 GiB) where the open
   took none.
2. With the limits given: `max_memory` bounds the folder's decoders, `max_size` the entry's end in its folder (its
   offset and its size, what the reads decode), `errc::too_large` at the first read past it.
3. The first entry of the name, with the archive's limits.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the entry |
| `l` | the bounds on the folder's decoders and the entry's end ([limits](../limits.md)) |
| `name` | the entry's name |

## Return value

The reader, or the [error](../error/README.md): (3) no entry of the name (`errc::invalid_argument`). The errors of the data
— a password missing or wrong, a damaged folder, a CRC-32 that does not match, the entry's end past `max_size` — are
the reader's reads'.

## Complexity

Constant; (3) linear in the number of entries.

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
    w.add("log.txt", string("GET /\nGET /about\n").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::sevenzip::archive::from(archive.data());
    auto r = a->reader("log.txt");
    io::buffered_reader lines(*r);
    for (auto line : lines.lines()) {
        println("[{}]", line);
    }
    println("{}", a->reader("none.txt").error().message());
}
```

Output:

```text
[GET /]
[GET /about]
7z: no entry none.txt
```

## See also

- [read](read.md): the data whole; [walk](walk.md): every entry in order
- [sgcl::compress::sevenzip::archive](README.md)
