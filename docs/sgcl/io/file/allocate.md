[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::allocate, async_allocate

```cpp
expected<void, error> allocate(uint64_t size) const;                       // (1)
async::task<expected<void, error>> async_allocate(uint64_t size) const;    // (2)
```

Reserves the blocks of the file's first `size` bytes, so that a write within them later finds the space taken
already, and makes the file at least `size` bytes long, the new bytes zeros. A file `size` bytes long or longer is
left as it is: nothing is cut. On Linux `posix_fallocate(3)`; on macOS, which has no such call,
`fcntl(F_PREALLOCATE)` of what the file lacks (one contiguous run of blocks where the volume has one, else any
blocks, all of them or none) and then `ftruncate(2)` to the size, since a preallocation stays the file's only
within its size (`fcntl(2)`). The position does not move.

1. On the calling thread.
2. The same for a task, on the [blocking pool](../../async/spawn_blocking.md).

## Parameters

| Parameter | Description |
|---|---|
| `size` | the size the file is to have room for, in bytes |

## Return value

Nothing, or the [error](../error/README.md), its operation `allocate` and its path the file's: `errc::closed` for a
closed file, `EFBIG` for a size past the largest file offset, otherwise the error of the call (`ENOSPC` when the
volume has not the room, `EBADF` for a file not opened for writing, `ENODEV` or `ESPIPE` for a pipe,
`EOPNOTSUPP` on a file system without preallocation).

## Complexity

One or two system calls (on macOS a `fstat` and up to three); the file system's work grows with the blocks it
reserves.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Notes

A size of 0, or one the file has already, changes nothing and fails only on a closed file. Space reserved and not
written reads as zeros.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::file f = io::create("reserved.bin");
    println("{}", static_cast<bool>(f.allocate(1 << 20)));
    println("{}", f.stat()->size);
    f.write("head");
    println("{}", static_cast<bool>(f.allocate(16)));
    println("{}", f.stat()->size);
    println("{}", static_cast<bool>(io::open("reserved.bin").value().allocate(2 << 20)));
}
```

Output:

```text
true
1048576
true
1048576
false
```

## See also

- [truncate, async_truncate](truncate.md): the size set, longer or shorter, with no blocks reserved
- [stat](stat.md): the size of the file
- [sgcl::io::file](README.md)
