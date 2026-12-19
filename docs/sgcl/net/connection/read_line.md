[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::read_line, async_read_line

```cpp
expected<optional<string>, io::error> read_line() const;                       // (1)
async::task<expected<optional<string>, io::error>> async_read_line() const;    // (2)
```

Reads the next line, without its `"\n"` or `"\r\n"`: Go's `bufio.NewReader(c).ReadString('\n')` without the reader
to keep. The last line of the stream needs no `"\n"`; `nullopt` is the end of the stream.

The first call puts a buffer of 8 KB in front of the connection, which [read](read.md) and the functions over it
take from first from then on, so that lines and bytes read in turns lose nothing. The buffer is a block of managed
memory, which the connection holds and which goes with it at a collection; each line is copied out of it into the
string returned. A line is bounded, 64 KB by default ([set_max_line](set_max_line.md)): the input is the network's.

1. On the calling thread. Not for a task on a worker, which awaits (2): where the call waits for the socket, a build
   with assertions says so ([The rules of net](../README.md#the-rules), 2); a call that finds the socket ready waits
   for nothing and is not asserted.
2. The same for a task, which holds no worker while it waits.

## How it works

A call takes the connection's read lock, so that two readers of one connection never take the same line, and looks
for the line's end in the buffer's block, 64 bytes at a time. A line that lies whole in the block, every line of a
refill but the one the block's end cuts, is copied out of the block into the string returned, with no slice of the
block made, and the lock is let go of; a line still to come is read on under the lock, one read of the connection
per 8 KB that comes.

(2) takes such a line in its task's own frame when nobody holds the lock: the lock taken without a wait, the line
copied, nothing awaited. The call then costs the frame of its task, one managed frame, and the string, nothing more.
A line still to come, or a lock another task holds, waits in a frame more, with the buffer's reads under it, a
refill every 8 KB. Over [connection::in_memory](in_memory.md), a line of 64 B costs about 104 ns and about 420 B of
managed memory, garbage the sweep frees (Go's `ReadString` over `net.Pipe`: about 50 ns); most of it is the task a
call makes, its frame made, started, ended and swept. (1) makes no task: a line in the block costs the lock and its
string, which suits a thread that reads many lines.

## Parameters

None.

## Return value

The line, empty for an empty line; `nullopt` at the end of the stream. Or the [io::error](../../io/error/README.md):

- `io::errc::line_too_long`, its operation `read_line`, when the line passes [max_line](max_line.md);
- the error of the [read](read.md) underneath otherwise.

## Complexity

Linear in the length of the line; one read per 8 KB that comes.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when a read has to wait and the thread of the reactor, or of the timers, which its first
  use starts, cannot be made.

## Notes

A line too long is consumed when its end has come into the buffer: the next call reads the line after it. One whose
end has not come is not consumed, and the connection is then of no use but to close. The rules are those of
[buffered_reader::read_line](../../io/buffered_reader/read_line.md), which a connection keeps inside it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto [a, b] = net::connection::in_memory();
    auto writing = async::spawn([a]() -> async::task<> {
        co_await a.async_write("GET / HTTP/1.1\r\nHost: example\r\n\r\nbody");
        a.close_write();
    });
    for (;;) {
        optional<string> line = b.read_line().value();
        if (!line) {
            break;
        }
        println("[{}]", *line);
    }
    writing.wait();
}
```

Output:

```text
[GET / HTTP/1.1]
[Host: example]
[]
[body]
```

## See also

- [set_max_line](set_max_line.md): the bound of a line
- [read, async_read](read.md): bytes, taken from the line's buffer first
- [buffered_reader](../../io/buffered_reader/README.md): lines over any reader
- [sgcl::net::connection](README.md)
