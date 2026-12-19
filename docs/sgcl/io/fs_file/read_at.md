[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::read_at, async_read_at

```cpp
expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) const;       // (1)
async::task<expected<size_t, error>> async_read_at(const slice<byte>& buffer,    // (2)
                                                   uint64_t offset) const;
```

Reads at most `buffer.size()` bytes of the file from `offset`, without a position of the handle: calls at different
offsets from many threads or tasks do not disturb each other.

1. Reads on this thread.
2. Returns a task that reads: on the [blocking pool](../../async/spawn_blocking.md) for a file of the disk, at once for
   a file in memory. The task holds the open file while it reads, though the handle goes meanwhile.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |
| `offset` | the byte of the file to read from |

## Return value

The number of bytes read, fewer than asked near the end, 0 at or past the end; or the [error](../error/README.md):
`EBADF` for a closed handle, or a file opened without `read`, the system's error of `pread`.

## Complexity

Linear in the bytes read: one `pread` on the disk, a copy under the tree's lock in memory.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("records.txt", "aaaabbbbcc").value();
    io::fs_file f = tree.open_file("records.txt").value();
    vector<byte> record(4);
    size_t n = f.read_at(record, 8).value();
    println("{} {}", n, string(record.as_slice(0, n)));
    println("{}", f.async_read_at(record, 4).wait().value());
    println("{}", f.read_at(record, 10).value());
}
```

Output:

```text
2 cc
4
0
```

## See also

- [write_at, async_write_at](write_at.md)
- [sgcl::io::fs_file](README.md)
