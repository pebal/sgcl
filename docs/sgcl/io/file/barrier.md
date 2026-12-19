[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::barrier, async_barrier

```cpp
expected<void, error> barrier() const;                       // (1)
async::task<expected<void, error>> async_barrier() const;    // (2)
```

Orders the writes: those made before the call reach the medium before any made after it, of this file or another on
the same drive, and the call does not wait for them to get there. A crash may lose the last writes, never an earlier one
while keeping a later one. On macOS `fcntl(F_BARRIERFSYNC)` (`fcntl(2)`: the data handed to the drive as `fsync(2)`
hands it, then a barrier the drive keeps), `F_FULLFSYNC` where the file system has no barrier. Linux documents no
barrier cheaper than a durable write, so there it is `fdatasync(2)`, as [sync_data](sync_data.md) is.

A log that writes in batches calls it between the batches, so that no batch is stored without the ones before it, and
commits with [sync_data](sync_data.md) or [sync](sync.md) where an answer to the caller must wait for the record to be
stored.

1. On the calling thread.
2. The same for a task, on the [blocking pool](../../async/spawn_blocking.md).

## How it works

The thread blocked in the flush, which waits for the medium, is read by the collector only down to the stack pointer
it published as the call began, so what its earlier, deeper calls left lower on its stack keeps nothing alive for the
length of the wait ([the rules of core](../../core/README.md#the-rules), rule 1).

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md), its operation `barrier` and its path the file's: `errc::closed` for a
closed file, otherwise the `errno` of the call (`EIO`, `EINVAL` for a descriptor that cannot be synced, such as a
pipe).

## Complexity

One system call (two on macOS where the barrier is refused); on macOS it waits for the drive to take the data, not to
store it, on Linux for the drive to store it.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto flags = io::open_flags::write | io::open_flags::create | io::open_flags::append;
    io::file log = io::open("wal.log", flags);
    for (int batch : range(3)) {
        log.write(batch == 2 ? "commit\n" : "batch\n");
        auto stored = batch == 2 ? log.sync_data() : log.barrier();
        println("{}", static_cast<bool>(stored));
    }
    println("{}", io::read_text("wal.log")->size());
}
```

Output:

```text
true
true
true
19
```

## See also

- [sync_data, async_sync_data](sync_data.md): the data on the medium before it returns
- [sync, async_sync](sync.md): the data and the metadata on the medium before it returns
- [sgcl::io::file](README.md)
