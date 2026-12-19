[sgcl](../../README.md) › [io](../README.md) › [follower](README.md)

# sgcl::io::follower::read, async_read

```cpp
expected<size_t, error> read(span<byte> buffer) const;                                        // (1)
async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const noexcept;    // (2)
```

Reads the bytes of the file past the offset into `buffer`, at most its size, and moves the offset by them. At the end
of the file the read waits — for an event of the file's directory, the next poll, or the close — and looks again: new
bytes are returned, a new file at the path or a truncation is followed (the old file's last bytes first), and the
close or the stop token ends the read with 0, the end of the stream. A path removed and not made again is waited for.
Once the end of the program has begun (`main` returned: [async](../../async/README.md#coroutines)), a wait begun then
is told of no change, so a read that comes to the end of the file, or to a path with no file, gives 0 instead and lets
go of the file as the stop does, and so does every read after it; what the file held up to there is read first. A read
already waiting when the end begins goes on waiting, as every wait on the runtime then does, unless a change of the
file wakes it first.

1. Waits on this thread.
2. Returns a task that waits without holding a thread: a select over the directory's events, the poll's timeout and
   the stop.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The number of bytes read, 0 only after the close, the stop or the end of the program (or for an empty `buffer`); or the
[error](../error/README.md) of the `pread` or of the opening of a new file at the path.

## Complexity

One `pread` a wake; one `stat` of the path each time the end of the file is met.

## Exceptions

- (1) None.
- (2) None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("data.log", "abcdef").value();
    io::follower f = io::follow("data.log", {.from_start = true}).value();
    vector<byte> block(4);
    println("{}", f.read(block).value());
    println("{}", f.read(block).value());
    f.close();
    println("{}", f.read(block).value());
}
```

Output:

```text
4
2
0
```

## See also

- [close](close.md)
- [sgcl::io::follower](README.md)
