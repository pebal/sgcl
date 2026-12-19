[sgcl](../README.md) › [io](README.md)

# sgcl::io::from_fd

```cpp
#include <sgcl/io/file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    file from_fd(int fd, const string& name = {}) noexcept;
}
```

A file over a descriptor opened elsewhere (a pipe from a child process, a socket, a descriptor a C library gave),
which the file owns from now on: [close](file/close.md), or the collector when the file is dead, closes it. The
descriptor's flags are left as they are: one that is non-blocking already is served by the
[reactor](../async/readable.md), any other by the [blocking pool](../async/spawn_blocking.md); on macOS a non-blocking
FIFO, or a pipe made elsewhere, by the pool, its reads and writes waiting in the call. Only `SIGPIPE` is taken off:
a write to a pipe whose read end is closed fails with `EPIPE` and does not end the process. Go's `os.NewFile`.

## How it works

On macOS a descriptor that is non-blocking already and a FIFO (`S_ISFIFO`: a named FIFO, or a pipe made by `pipe(2)`
elsewhere, which nothing the system documents tells apart from one) is not the reactor's: macOS's kqueue and `poll(2)`
report neither a FIFO's end of file nor its reader's going, where `select(2)` reports both. It is served as
[open](open.md) serves a FIFO there: its [read](file/read.md) and [write](file/write.md) wait in the call, a task's on a
thread of the [blocking pool](../async/blocking_pool/README.md), and [is_nonblocking](file/is_nonblocking.md) is
`false`. Its `O_NONBLOCK` is kept, so a call that would block returns `EAGAIN` to the library, which waits for readiness
with `select(2)` for at most 100 ms and makes the call again, whatever the wait said: an event the wait misses costs
that long at most. Between the tries the file's [close](file/close.md) is looked at, so a close from another thread ends
a waiting read or write with `errc::closed` within 100 ms, until the file is given to a child process
([command](command/README.md)), which puts it in blocking mode; the call of a FIFO from `open`, left blocking, goes on
until its other end answers. The cost: a call waiting on a silent other end wakes ten times a second; a task's call
holds a thread of the pool for its whole wait, and the pool's cap
([blocking_pool::max_threads](../async/blocking_pool/max_threads.md)) bounds how many such calls wait at once, as for
`open`'s FIFO ([read](file/read.md#how-it-works)). Measured on macOS: 128 MB through such a FIFO in reads of 64 KB, 0.12
to 0.14 s on a thread and 0.13 to 0.16 s in a task. A terminal given non-blocking stays the reactor's, whose events
kqueue reports, and so do the two ends of [pipe](pipe.md), which the library makes. The [standard
streams](standard_stream/README.md) over such a descriptor are served the same way. On the other systems a non-blocking
descriptor, a FIFO too, is the reactor's.

## Parameters

| Parameter | Description |
|---|---|
| `fd` | an open descriptor, which nothing else closes from now on |
| `name` | the file's [path](file/path.md), which names it in the errors of its operations |

## Return value

The file over `fd`; nothing is checked of the descriptor.

## Complexity

Constant: one allocation and at most three system calls: `SIGPIPE` taken off (on Linux an `fstat(2)`, to see whether
the writes must hold the signal back themselves), the descriptor's flags read, and an `fstat(2)` of what it is: for a
blocking descriptor, whether its calls may wait (it is not a regular file nor a directory), and on macOS for a
non-blocking one, whether it is a FIFO.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <fcntl.h>
#include <unistd.h>

using namespace sgcl;

int main() {
    int fd = ::open("raw.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    io::file f = io::from_fd(fd, "raw.txt");
    f.write("written through the file");
    if (auto done = f.close(); !done) println("{}", done.error().message());
    println("{} {}", f.is_nonblocking(), *io::read_text("raw.txt"));

    int ends[2];
    ::pipe(ends);
    ::fcntl(ends[0], F_SETFL, O_NONBLOCK);
    io::file in = io::from_fd(ends[0]);
    io::file out = io::from_fd(ends[1], "out");
    println("{} {} '{}' {}", in.is_nonblocking(), out.is_nonblocking(), in.path(), out.path());
}
```

Sample output:

```text
false written through the file
false false '' out
```

## See also

- [fd](file/fd.md): the descriptor of a file
- [open](open.md): a file opened by the library
- [sgcl::io::file](file/README.md)
