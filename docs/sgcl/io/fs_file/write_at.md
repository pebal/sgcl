[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::write_at, async_write_at

```cpp
expected<size_t, error> write_at(span<const byte> data, uint64_t offset) const;       // (1)
async::task<expected<size_t, error>> async_write_at(const slice<const byte>& data,    // (2)
                                                    uint64_t offset) const;
```

Writes all of `data` at `offset`; a gap past the end is filled with zeros. A file opened with `append` writes at its
end whatever the offset. A short write is retried until all is written or an error comes.

1. Writes on this thread.
2. Returns a task that writes: on the [blocking pool](../../async/spawn_blocking.md) for a file of the disk, at once for
   a file in memory. The task holds the open file and the bytes' slice while it writes.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice, a text's `as_span()`), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |
| `offset` | the byte of the file to write at |

## Return value

`data.size()`, or the [error](../error/README.md): `EBADF` for a closed handle, or a file opened without
`write`; `EROFS` for a file of a read-only tree; on a [memory_fs](../memory_fs.md) `EFBIG` past its `max_file` and
`ENOSPC` past its `max_bytes` ([memory_fs_options](../memory_fs_options.md)), nothing written; the system's error of
`pwrite`.

## Complexity

Linear in the bytes written, and in memory in the gap filled; a file in memory that a reader of
[fs::open](../fs/open.md) holds is copied once first.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    io::fs_file f = tree.open_file("data.bin", {.write = true, .create = true}).value();
    f.write_at(string("end").as_span(), 5).value();
    byte ab[] = {byte('a'), byte('b')};
    f.write_at(ab, 0).value();
    println("{}", tree.read_file("data.bin").value());

    io::fs_file log = tree.open_file("log.txt", {.write = true, .create = true, .append = true}).value();
    log.write_at(string("one ").as_span(), 0).value();
    log.write_at(string("two").as_span(), 0).value();  // at the end
    println("{}", tree.read_text("log.txt").value());
}
```

Output:

```text
[97, 98, 0, 0, 0, 101, 110, 100]
one two
```

## See also

- [read_at, async_read_at](read_at.md)
- [sync](sync.md)
- [sgcl::io::fs_file](README.md)
