[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::sync, async_sync

```cpp
expected<void, error> sync() const;                       // (1)
async::task<expected<void, error>> async_sync() const;    // (2)
```

Waits until what was written to the file, its data and its metadata, is on the medium. A write returns once the
kernel has the data; a sync returns once the drive has stored it, so that a crash or a power cut after it loses none.
On macOS that is `fcntl(F_FULLFSYNC)`, as Go's `File.Sync` does there: its `fsync(2)` hands the data to the drive,
which may keep it in its cache; F_FULLFSYNC asks the drive to store its cache too, and falls back to `fsync` on a
file system without it (a network volume). Elsewhere `fsync(2)`.

1. On the calling thread.
2. The same for a task, on the [blocking pool](../../async/spawn_blocking.md): a sync waits for the drive.

## How it works

The thread blocked in the flush, which waits for the medium, is read by the collector only down to the stack pointer
it published as the call began, so what its earlier, deeper calls left lower on its stack keeps nothing alive for the
length of the wait ([the rules of core](../../core/README.md#the-rules), rule 1).

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md), its operation `sync` and its path the file's: `errc::closed` for a closed file,
otherwise the `errno` of the call (`EIO`, `EINVAL` for a descriptor that cannot be synced, such as a pipe).

## Complexity

One system call (two on macOS where F_FULLFSYNC is refused), which waits for the drive to store what the file has
in the kernel's memory; on macOS also everything the drive holds in its cache, of any file, so a sync takes from
milliseconds to tens of them.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Notes

A file opened with `open_flags::sync` ([open_flags](../open_flags.md)) makes every write reach the drive before it
returns (`O_SYNC`, which on macOS leaves it in the drive's cache). [sync_data](sync_data.md) stores the data without
the metadata a reader does not need (cheaper on Linux); [barrier](barrier.md) only orders the writes, with no wait.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<expected<void, io::error>> save(io::file f, string state) {
    auto written = co_await f.async_write(state);
    if (!written) co_return unexpected(written.error());
    co_return co_await f.async_sync();
}

int main() {
    io::file f = io::create("state.txt");
    println("{}", static_cast<bool>(f.sync()));
    println("{}", static_cast<bool>(async::run(save(f, "saved"))));
    println("{}", *io::read_text("state.txt"));
}
```

Output:

```text
true
true
saved
```

## See also

- [write, async_write](write.md): what a sync stores
- [sync_data, async_sync_data](sync_data.md): the data, without the metadata a reader does not need
- [barrier, async_barrier](barrier.md): the order of the writes only, with no wait
- [open_flags](../open_flags.md): `sync`, a sync after every write
- [sgcl::io::file](README.md)
