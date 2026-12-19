[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::close

```cpp
expected<void, error> close() const;
```

Ends the file, from any thread or task: no operation starts after it, and a task or a thread waiting for readiness on
the [reactor](../../async/readable.md) in `read` or `write` wakes to `errc::closed`. A read or a write waiting in its
system call, on a descriptor left blocking (a terminal; on macOS a FIFO from [open](../open.md)), is not interrupted: it
ends when data, the end of file or the other end's close comes, and returns what its call returned; a task's such call
keeps its thread of the blocking pool until then, which the end of the program does not wait for
([read](read.md#how-it-works)). On macOS a FIFO or pipe given non-blocking to [from_fd](../from_fd.md) also waits in its
call, but in waits of at most 100 ms between tries, at which the close is looked at: its waiting read or write ends with
`errc::closed` within 100 ms, until the file is given to a child process ([command](../command/README.md)), which puts
it in blocking mode. The descriptor is given back to the kernel by whoever lets go of it last, `close()` itself or the
last operation in progress (a count of the operations and a closing bit in one word, as net's sockets hold theirs), so
that no read in progress lands on the number the kernel gives to the next file opened. A second `close` does nothing and
succeeds.

A file that is not closed keeps its descriptor until the collector finds the file dead and its destructor, on the
collector's thread after that sweep, closes it — later than the last use. A file that is done is closed: `close()`
releases the descriptor now and reports what the deferred close could not.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md) of `close(2)`, its operation `close` and its path the file's (`EIO`, or on some
file systems the error of a write the kernel had kept).

## Complexity

Constant: one system call, or none when an operation in progress makes it.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Notes

A close never waits, so it has no `async_` form: closing an end of a [pipe](../pipe.md) that a task reads is how the
task is woken.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> listen(io::file in) {
    vector<byte> b(16);
    auto n = co_await in.async_read(b);  // waits: nothing is written to the pipe
    println("{}", n.error().message());
}

int main() {
    auto [in, out] = io::pipe().value();
    auto waiting = async::spawn(listen(in));
    if (auto done = in.close(); !done) println("{}", done.error().message());
    waiting.wait();

    io::file f = io::create("closed.txt");
    println("{} {}", static_cast<bool>(f.close()), static_cast<bool>(f.close()));
    println("{} {}", f.is_closed(), f.fd());
    println("{}", f.write("late").error().message());
}
```

Output:

```text
read pipe: stream closed
true true
true -1
write closed.txt: stream closed
```

## See also

- [is_closed](is_closed.md): whether the file was closed
- [fd](fd.md): `-1` once closed
- [sgcl::io::file](README.md)
