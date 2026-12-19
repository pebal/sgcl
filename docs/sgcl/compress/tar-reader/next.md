[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [reader](README.md)

# sgcl::compress::tar::reader::next, async_next

```cpp
expected<optional<entry>, error> next() const;                       // (1)
async::task<expected<optional<entry>, error>> async_next() const;    // (2)
```

Goes to the next entry: skips what is left of the current entry's data, reads the headers before the next one —
global and per-entry pax records, GNU's long names, the ustar header — and gives the [entry](../tar-entry/README.md) they
make together. The reads give its data from then on. At the end of the archive it gives `nullopt`, and so on every
call after.

An archive that ends inside the padding after the last entry's data (the zeros that fill its last block) is read as Go
reads it: the entry's data is whole, and the next call gives `nullopt`. bsdtar and Python's `tarfile` refuse such an
archive as cut short. It is what a [writer](../tar-writer/README.md) leaves when its output fails at the next header,
or when it is dropped without a close after an entry's data: the padding goes out with the next header.

A sparse file or a multi-volume part is `errc::unsupported` naming the entry, and the next call goes on to the entry
after it. Every other failure stops the reader: this call and every call after give the same error.

1. Blocks the calling thread for the reads of `in`.
2. Returns a task that does the same and gives the worker back while `in` reads.

## Parameters

None.

## Return value

The next entry, `nullopt` at the end of the archive, or the [error](../error/README.md): a header that cannot be read or a
block of zeros followed by more (`errc::invalid_header`), a header checksum that does not match (`errc::checksum`), a
pax header or a long name past 1 MiB, or global records copied into more entries than the archive's size allows
(`errc::too_large`), a sparse file or a multi-volume part
(`errc::unsupported`), data cut short (`errc::unexpected_end`), a failure of `in` (`errc::io`).

## Complexity

Linear in the size of the headers and of the data skipped: a key given again in a pax header is found by an index,
and the global records copied into the entry are held to the archive's size.

## Exceptions

- (1–2) `std::logic_error` when the reader is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `read` of `in` throws.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::tar::writer w(archive);
    for (string name : {"one.txt", "two.txt", "three.txt"}) {
        w.write_header({.name = name, .size = name.size()});
        w.write(name);
    }
    if (auto done = w.close(); !done) println("{}", done.error().message());

    compress::tar::reader r(archive);
    while (auto e = r.next()) {  // the data not read is skipped
        if (!*e) {
            break;
        }
        println("{} ({} bytes)", (*e)->name, (*e)->size);
    }
}
```

Output:

```text
one.txt (7 bytes)
two.txt (7 bytes)
three.txt (9 bytes)
```

## See also

- [read](read.md): the entry's data
- [sgcl::compress::tar::reader](README.md)
