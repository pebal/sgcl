[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::write, async_write

```cpp
expected<size_t, error> write(span<const byte> data) const;                        // (1)
async::task<expected<size_t, error>> async_write(const slice<const byte>& data)    // (2)
    const;
```

Writes the whole of `data` at the position, or at the end for a file opened with `open_flags::append`, and moves
the position past it: the `write(2)` of the descriptor, made again for the rest after a short write and when a
signal interrupts it.

1. On the calling thread. On a blocking descriptor (a regular file, a terminal, on macOS a FIFO) the call waits in the
   kernel; on a non-blocking one (a pipe from [pipe](../pipe.md), a FIFO on another system) a write that would block —
   a full pipe — waits on the [reactor](../../async/readable.md) until there is room, the thread held meanwhile. On
   macOS a FIFO or pipe given non-blocking to [from_fd](../from_fd.md) waits in the call too: a write that would block
   waits for room by `select(2)`, at most 100 ms a wait, and is made again. Not for a task on a worker, which awaits
   (2): a build with assertions says so at the wait on the reactor; a write that finds room, and a wait in the kernel
   or by `select(2)`, are not asserted ([The rules of io](../README.md#the-rules), 4).
2. The same for a task, which holds no worker while it waits: a regular file's (and a terminal's, and on macOS a
   FIFO's, [from_fd](../from_fd.md)'s non-blocking one too) write runs on the
   [blocking pool](../../async/spawn_blocking.md), a non-blocking descriptor's waits for room on the reactor.

The overloads for a text and for one byte come from [mixin::writer](../mixin/writer/write.md), brought in beside
these: `f.write("text")`, `f.write(s)` for a `string` or a slice of one, `f.write(byte{0})`.

## How it works

The thread blocked in `write(2)` to a terminal, a pipe or a socket left blocking is read by the collector only down to
the stack pointer it published as the call began, so what its earlier, deeper calls left lower on its stack keeps
nothing alive for the length of the wait ([the rules of core](../../core/README.md#the-rules), rule 1). A regular
file's write publishes nothing, as its read does not ([read](read.md)).

A write to a file that waits in its calls (a terminal; on macOS a FIFO, [open](../open.md)) holds the calling thread,
and (2) a thread of the [blocking pool](../../async/blocking_pool/README.md), until there is room or the reader's close
(`EPIPE`) comes: [close](close.md) does not end the call, but for a FIFO or pipe given non-blocking to
[from_fd](../from_fd.md) on macOS, whose write waits at most 100 ms between tries and ends with `errc::closed` within
100 ms of the close, until it is given to a child process ([command](../command/README.md)), which puts it in blocking
mode. The end of the program does not wait for such a thread of the pool,
[scheduler::stop](../../async/scheduler/stop.md) and [blocking_pool::stop](../../async/blocking_pool/stop.md) do, and
the pool's cap bounds how many such calls wait before other blocking jobs queue, as for a read
([read](read.md#how-it-works)).

One call of `write(2)` is given at most `INT_MAX` bytes (0x7ffff000 on Linux): macOS refuses a larger count with
`EINVAL`, and Linux writes no more. Larger `data` is written in as many calls as it takes, each going on where the
last stopped, as after a short write; the cap costs one comparison a call.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to write: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The size of `data`: everything was written. Or the [error](../error/README.md), its operation `write` and its path the
file's:

- `errc::closed` when the file was closed before the call, or while it waited for room on the reactor, or between
  the tries of a non-blocking FIFO's or pipe's write from [from_fd](../from_fd.md) on macOS, until the file is given
  to a child process ([command](../command/README.md)), which puts it in blocking mode (a write waiting in its system
  call is not interrupted: [close](close.md));
- `ECANCELED` when the reactor stopped while it waited;
- the `errno` of `write(2)` otherwise (`EBADF` for a file opened only for reading, `ENOSPC` for a full disk,
  `EPIPE` for a pipe or a FIFO whose read end is closed: the write raises no `SIGPIPE`, which would end the
  process).

## Complexity

Linear in the size of `data`: one system call for each `INT_MAX` bytes (0x7ffff000 on Linux), more after a short
write; on a non-blocking descriptor, one more per wait for room (on macOS a non-blocking FIFO or pipe from
[from_fd](../from_fd.md): a `select(2)` of at most 100 ms and the write again per wait).

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.
- (1) `std::system_error` when the file is served by the reactor ([is_nonblocking](is_nonblocking.md)), the write
  has to wait, and the thread of the reactor, or of the timers, which its first use starts, cannot be made.
- (2) The task's own exceptions are the task's: its `co_await` rethrows them.

## Notes

The data of (2) stays alive while the task awaits: it is a slice with its owner (a `string`, a `vector`, a
[buffer](../buffer/README.md)), written as it is, and the owner keeps it alive however long the pool's thread, which
may outlive the frame of a task let go of, runs.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::file f = io::create("out.txt");
    vector<byte> bytes = {byte{'a'}, byte{'b'}, byte{'c'}};
    println("{}", *f.write(bytes));
    println("{}", *f.write(" and a text"));  // the text overload of mixin::writer
    if (auto done = f.close(); !done) println("{}", done.error().message());
    println("{}", *io::read_text("out.txt"));

    auto denied = io::open("out.txt").value().write(bytes);
    println("{}", denied.error().message());
}
```

Output:

```text
3
11
abc and a text
write out.txt: Bad file descriptor
```

A task writes a regular file on the pool and a pipe on the reactor:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> fill(io::file f) {
    string text = "from a task";
    auto n = co_await f.async_write(text);
    println("{}: {}", f.path(), *n);
    if (auto done = f.close(); !done) println("{}", done.error().message());
}

int main() {
    async::run(fill(io::create("task.txt")));
    auto [in, out] = io::pipe().value();
    async::run(fill(out));
    println("{}, {}", *io::read_text("task.txt"), *in.read_all_text());
}
```

Output:

```text
task.txt: 11
pipe: 11
from a task, from a task
```

## See also

- [read, async_read](read.md): the other direction
- [write_at, async_write_at](write_at.md): a write at an offset, the position untouched
- [write](../mixin/writer/write.md): a text or a byte
- [write_file](../write_file.md): a whole file in one call
- [buffered_writer](../buffered_writer/README.md): small writes gathered into one
- [sgcl::io::file](README.md)
