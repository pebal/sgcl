[sgcl](../../README.md) › [encoding](../README.md) › [compound_file_writer](README.md)

# sgcl::encoding::compound_file_writer::write

```cpp
expected<void, error> write(const io::writer& out) const;
```

The file into a stream (a file, an [io::buffer](../../io/buffer/README.md), a socket): laid out, then written from
the header to the last stream. The stream is the caller's, written to and never closed or flushed beyond the
writer's own buffer. The writer is not changed: it may be written again, and the same entries give the same bytes.

## How it works

The layout is computed first, from the entries' sizes alone, so a file of 2 GB or more is refused before a byte is
written. The tables, the directory and the mini stream go out through a buffer of 64 KiB; a stream as large as the
buffer is handed to the stream where it lies, then the zeros that fill its last sector. A failed write stops the
writing: what was written before it stays in the stream.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the stream |

## Return value

Nothing, or the [error](../error/README.md): `errc::limit_exceeded` for a file of 2 GB or more; `errc::io` when the
stream fails, with its [io_error](../error/io_error.md).

## Complexity

Linear in the file's bytes, and n log n in its n entries.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Data", vector<byte>(from_range, string("12 34 56").as_span()));
    io::buffer out;
    println(w.write(out).has_value());
    println(out.size());
    println(string(encoding::compound_file::read(out.data())->stream("Data").value()));
}
```

Output:

```text
true
2560
12 34 56
```

## See also

- [to_bytes](to_bytes.md): the file's bytes in one vector
- [sgcl::encoding::compound_file_writer](README.md)
