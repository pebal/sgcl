[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [archive](README.md)

# sgcl::compress::zip::archive::reader

```cpp
expected<io::reader, error> reader(const entry& e) const noexcept;                     // (1)
expected<io::reader, error> reader(const entry& e, const limits& l) const noexcept;    // (2)
expected<io::reader, error> reader(string_view name) const noexcept;                   // (3)
```

Makes an [io reader](../../io/reader/README.md) of an entry's data, decompressed and checked: exactly the central record's
size, then 0; fewer or more bytes is `errc::corrupt`, a wrong CRC-32 `errc::checksum`, at the read that reaches the
end, and a failure names the entry as its path. Its first read reads the entry's local header to find where the
data starts; its name and method must be the central record's, and with no data descriptor its CRC-32 and sizes
too (`errc::corrupt` otherwise). Readers of any number of entries may be open at once, from any
threads, each with a task form (`async_read`); the archive's source stays alive while one is. An exception the class
of a source of the program's throws from `read_at` reaches the caller of the reader's `read`, the same exception, at
that read and every one after it; the archive's other readers go on. Its decoders take the
[limits](../limits.md)' `max_memory`: an LZMA or xz entry's dictionary and a zstd entry's window past it are
refused before they are taken, at the first read. An encrypted entry's reader derives its keys at its first read and
zeroes them at the end of the data once its checks pass or fail, and at its first error; the archive's
[close](close.md) lets them go at once, and the reader's next read answers `io::errc::closed`.

1. The reader of the entry `e`, one of [entries](entries.md), with the archive's limits: those it was
   [opened](open.md) with, the defaults (1 GiB) where the open took none.
2. With the limits given.
3. The reader of the first entry of the name, with the archive's limits.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the entry |
| `l` | the bound on the entry's decoders' memory, `max_memory` ([limits](../limits.md)) |
| `name` | the entry's name |

## Return value

The reader, or the [error](../error/README.md): (3) no entry of the name (`errc::invalid_argument`).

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
    compress::zip::writer w(archive);
    w.add("log.txt", string("GET /\nGET /about\n").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::zip::archive::from(archive.data());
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
zip: no entry none.txt
```

## See also

- [read](read.md): the data whole
- [sgcl::compress::zip::archive](README.md)
