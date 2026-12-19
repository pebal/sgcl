[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::read, async_read

```cpp
expected<size_t, error> read(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const;    // (2)
```

Reads what is available at the position into `buffer`, at most its size, and moves the position past it: the
`read(2)` of the descriptor, made again when a signal interrupts it.

1. On the calling thread. On a blocking descriptor (a regular file, a terminal, on macOS a FIFO) the call waits in the
   kernel; on a non-blocking one (a pipe from [pipe](../pipe.md), a FIFO on another system) a read that would block
   waits on the [reactor](../../async/readable.md) for readiness, the thread held meanwhile. On macOS a FIFO or pipe
   given non-blocking to [from_fd](../from_fd.md) waits in the call too: a read that would block waits for readiness
   by `select(2)`, at most 100 ms a wait, and is made again. Not for a task on a worker, which awaits (2): a build
   with assertions says so at the wait on the reactor; a read that finds data, and a wait in the kernel or by
   `select(2)`, are not asserted ([The rules of io](../README.md#the-rules), 4).
2. The same for a task, which holds no worker while it waits: a regular file's (and a terminal's, and on macOS a FIFO's,
   [from_fd](../from_fd.md)'s non-blocking one too) read runs on the [blocking pool](../../async/spawn_blocking.md), a
   disk having no readiness to wait for; a non-blocking descriptor's waits for readiness on the reactor and is made by
   the task when it will not block.

## How it works

The thread blocked in `read(2)` of a terminal, a pipe or a socket left blocking is read by the collector only down to
the stack pointer it published as the call began, so what its earlier, deeper calls left lower on its stack keeps
nothing alive for the length of the wait ([the rules of core](../../core/README.md#the-rules), rule 1). A regular
file's read publishes nothing: that would cost a cached 4 KB read 2 to 3 percent, and the read waits for the disk
alone; a non-blocking descriptor's wait for readiness publishes the pointer as every wait of the library does.

A read of a file that waits in its calls (a terminal; on macOS a FIFO, [open](../open.md)) holds the calling thread, and
(2) a thread of the [blocking pool](../../async/blocking_pool/README.md), until data, the end of file or the other end's
close comes: [close](close.md) does not end the call, but for a FIFO or pipe given non-blocking to
[from_fd](../from_fd.md) on macOS, whose read waits at most 100 ms between tries and ends with `errc::closed` within 100
ms of the close, until it is given to a child process ([command](../command/README.md)), which puts it in blocking mode.
The end of the program does not wait for such a thread of the pool: once every thread left in the pool is in such a
call, it lets them go, and a thread whose call returns after that touches nothing more and stays until the process ends.
[scheduler::stop](../../async/scheduler/stop.md) and [blocking_pool::stop](../../async/blocking_pool/stop.md) wait for
it until its call returns. The pool's cap ([blocking_pool::max_threads](../../async/blocking_pool/max_threads.md), the
larger of 64 and four times the cores by default) bounds how many such reads wait at once: at the cap, every other
blocking job ([spawn_blocking](../../async/spawn_blocking.md), a regular file's asynchronous read or write) waits in the
queue until one of them returns.

One call of `read(2)` is given at most `INT_MAX` bytes (0x7ffff000 on Linux): macOS refuses a larger count with
`EINVAL`, and Linux reads no more. A larger `buffer` of a file the system reads gets at most that many bytes a call,
as a read that returns fewer than asked; [read_full](../mixin/reader/read_full.md) fills it, one call per that many
bytes.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go, its size the most read: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The number of bytes read, fewer than the size of `buffer` when fewer were there, and at most `INT_MAX` (0x7ffff000
on Linux) for a file the system reads (a file on a [simulated disk](../simulated_disk/README.md) has no such
cap); 0 at the end of the file, and for an empty `buffer`. Or the [error](../error/README.md), its operation
`read` and its path the file's:

- `errc::closed` when the file was closed before the call, or while it waited for readiness on the reactor, or
  between the tries of a non-blocking FIFO's or pipe's read from [from_fd](../from_fd.md) on macOS, until the file is
  given to a child process ([command](../command/README.md)), which puts it in blocking mode (a read waiting in its
  system call is not interrupted: [close](close.md));
- `ECANCELED` when the reactor stopped while it waited;
- the `errno` of `read(2)` otherwise (`EBADF` for a file opened only for writing).

## Complexity

One system call, linear in the bytes read; on a non-blocking descriptor, one more per wait for readiness (on macOS a
non-blocking FIFO or pipe from [from_fd](../from_fd.md): a `select(2)` of at most 100 ms and the read again per wait).

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.
- (1) `std::system_error` when the file is served by the reactor ([is_nonblocking](is_nonblocking.md)), the read
  has to wait, and the thread of the reactor, or of the timers, which its first use starts, cannot be made.
- (2) The task's own exceptions are the task's: its `co_await` rethrows them.

## Notes

The end is not an error: a read of 0 is how a file says it has no more, as in Go. To fill the whole buffer or fail,
[read_full](../mixin/reader/read_full.md); to read to the end, [read_all](../mixin/reader/read_all.md).

`buffer` of (2) is a slice with its owner (a `vector`, a [buffer](../buffer/README.md)'s), read into as it is, on the
pool for a regular file: the owner keeps it alive however long the pool's thread runs.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("digits.txt", "0123456789");
    io::file f = io::open("digits.txt");
    byte chunk[4];
    for (;;) {
        size_t n = f.read(chunk).value();
        println("read {}", n);
        if (n == 0) {
            break;
        }
    }
}
```

Output:

```text
read 4
read 4
read 2
read 0
```

A task reads a regular file on the pool and a pipe on the reactor:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> show(io::file f) {
    vector<byte> buffer(64);
    auto n = co_await f.async_read(buffer);
    println("{}: {} bytes, nonblocking {}", f.path(), *n, f.is_nonblocking());
}

int main() {
    io::write_file("digits.txt", "0123456789");
    auto [in, out] = io::pipe().value();
    out.write("hello");
    async::run(show(io::open("digits.txt")));
    async::run(show(in));
}
```

Output:

```text
digits.txt: 10 bytes, nonblocking false
pipe: 5 bytes, nonblocking true
```

## See also

- [write, async_write](write.md): the other direction
- [read_at, async_read_at](read_at.md): a read at an offset, the position untouched
- [read_full](../mixin/reader/read_full.md), [read_all](../mixin/reader/read_all.md): a whole buffer, the whole
  file
- [buffered_reader](../buffered_reader/README.md): lines over a file
- [sgcl::io::file](README.md)
