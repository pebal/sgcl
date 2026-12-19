[sgcl](../../README.md) › [io](../README.md) › [reader](README.md)

# sgcl::io::reader::read, async_read

```cpp
expected<size_t, error> read(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const;    // (2)
```

Reads bytes of the stream into `buffer`, at most `buffer.size()`: the class's own `read`, called through the table.
Both are `const`, as a call through a pointer is: the reader is not what a read changes.

1. Reads on the calling thread, into the caller's memory, of which nothing is kept once it returns. For a stream that
   has only `async_read`, its task is spawned on a managed block of the buffer's size and waited for here, and what
   it read is copied into `buffer`.
2. Returns a task that reads. For a stream that has only `read`, the task runs it on the
   [blocking pool](../../async/spawn_blocking.md), a thread of which it holds until the read returns; a `buffer` without
   an owner is read into a managed block, copied into `buffer` when the task resumes.

## How it works

A stream's own half is one indirect call through the table, about 2 ns beside the read. The half the reader makes
costs more. A read (1) of a stream with only `async_read` takes a managed block of the buffer's size — 8 KB, 32 KB,
or a block of its own size past that, never cut, so that a reader of messages returns one whole message — spawns the
task on it, waits on the calling thread, and copies what it read into `buffer`: one block and one copy a call. The
block is the task's own, since a task may outlive its caller's frame, and the caller's memory is touched only on the
calling thread, after the wait. The block is not zeroed, and only the bytes the stream says it read are copied out:
its cost is the allocation, with no fill. The block is of the buffer's size whatever arrives, so a stream
that gives little at a time into a large buffer — 1 KB a call into a 1 MB span — costs a block of the buffer a call;
a program that reads so reads through a [buffered_reader](../buffered_reader/README.md), which refills its own block
through the task, no block a refill, or in a task with `async_read`, which takes the slice with no block at all.
[read_full](read_full.md), [read_all](read_all.md) and [read_all_text](read_all_text.md) of such a stream do not
loop over this read: they run their form for a task, `read_full` a part of up to 1 MB at a time, and take no block
a read ([io::read_full](../read_full.md#how-it-works), [io::read_all](../read_all.md)). A read (2) of a
stream with only `read` holds a thread of the blocking pool for the length of the read.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends — a `vector<byte>` converts to it; an `array<byte, N>` does not: a slice of its bytes is made only by a copy, `slice<const byte>(a)`, which a read cannot fill |

## Return value

The number of bytes read, from 1 to `buffer.size()`; 0 at the end of the stream, which is not an error. Or the
stream's error.

## Complexity

That of the stream's read; for a half the reader made, a task spawned and waited for (1), or a job on the blocking
pool (2).

## Exceptions

- (1–2) `std::logic_error` when the reader is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) What the stream's own `read` throws; for a stream that has only `async_read`, what its task throws, rethrown
  by the wait.
- (2) The task's own exceptions are the task's: its `co_await` rethrows them.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<size_t> total(io::reader in) {
    vector<byte> block(4);
    size_t sum = 0;
    while (true) {
        auto n = co_await in.async_read(block);
        if (!n || *n == 0) {
            co_return sum;
        }
        sum += *n;
    }
}

int main() {
    io::reader in = io::buffer("abcdefghij");
    vector<byte> block(4);
    auto n = in.read(block);
    println("{} bytes, the first '{}'", *n, char(block[0]));
    println("{} bytes after them", async::run(total(in)));

    int left = 3;
    // read alone: async_read runs it on the blocking pool
    io::reader blocking = [&](span<byte> b) -> size_t {
        return left-- > 0 ? b.size() : 0;
    };
    println("{} bytes from the pool", async::run(total(blocking)));
}
```

Output:

```text
4 bytes, the first 'a'
6 bytes after them
12 bytes from the pool
```

## See also

- [read_full](read_full.md): fills the whole buffer
- [read_all](read_all.md): everything to the end
- [has_read](has_read.md), [has_async_read](has_async_read.md): which half is the stream's own
- [sgcl::io::reader](README.md)
