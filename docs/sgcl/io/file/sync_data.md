[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::sync_data, async_sync_data

```cpp
expected<void, error> sync_data() const;                       // (1)
async::task<expected<void, error>> async_sync_data() const;    // (2)
```

Waits until the data written to the file is on the medium, and of its metadata only what reading the data back needs
(the size, not the times). On Linux `fdatasync(2)`, cheaper than a [sync](sync.md) by the metadata it leaves. macOS has
no data-only call that empties the drive's cache, so there it is `fcntl(F_FULLFSYNC)`, as [sync](sync.md) is, at the
same cost, falling back to `fsync(2)` on a file system without it. On every system a crash or a power cut after it loses
none of the data.

1. On the calling thread.
2. The same for a task, on the [blocking pool](../../async/spawn_blocking.md).

## How it works

The thread blocked in the flush, which waits for the medium, is read by the collector only down to the stack pointer
it published as the call began, so what its earlier, deeper calls left lower on its stack keeps nothing alive for the
length of the wait ([the rules of core](../../core/README.md#the-rules), rule 1).

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md), its operation `sync_data` and its path the file's: `errc::closed` for a
closed file, otherwise the `errno` of the call (`EIO`, `EINVAL` for a descriptor that cannot be synced, such as a
pipe).

## Complexity

One system call (two on macOS where F_FULLFSYNC is refused), which waits for the drive to store the data; on macOS
also everything the drive holds in its cache, as [sync](sync.md) does.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto flags = io::open_flags::write | io::open_flags::create | io::open_flags::append;
    io::file log = io::open("journal.log", flags);
    for (int i : range(3)) {
        log.write("record\n");
        println("{}", static_cast<bool>(log.sync_data()));
    }
    println("{}", io::read_text("journal.log")->size());
}
```

Output:

```text
true
true
true
21
```

## See also

- [sync, async_sync](sync.md): the data and the metadata
- [barrier, async_barrier](barrier.md): the order of the writes only, with no wait
- [write, async_write](write.md): what a sync stores
- [sgcl::io::file](README.md)
