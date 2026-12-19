[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::in_memory

```cpp
static pair<connection, connection> in_memory() noexcept;
```

Makes two connected ends in memory: what one writes, the other reads. Go's `net.Pipe`, with the deadlines,
[close](close.md) and [close_write](close_write.md) as on a socket. A write waits for the reads of the other end
that take it: nothing is buffered, nothing copied twice. For tests of a protocol without sockets, and for a client
and a server in one program. One difference from Go's: a write that moved part of its bytes and then failed (its
deadline passed, the other end closed) returns the error alone, as a socket's [write](write.md) does, where
`net.Pipe` returns the count with the error; the bytes the other end took stay taken.

An end has no [endpoints](local_endpoint.md) and no [path](path.md); its errors name it `pipe`, and the socket
options ([set_no_delay](set_no_delay.md), [set_keep_alive](set_keep_alive.md)) are `EOPNOTSUPP`.

## How it works

Each direction of the pair is a meeting place of its writer and its reader, under a lock of the direction's own: a
free lock is taken with one compare-exchange, one that another thread holds is waited for with a short spin, then a
park. A write offers its bytes where they lie, in the writer's own memory, and waits for the answer; a read takes as
many of them as its buffer holds, copied once, straight from the writer's memory into the reader's, and answers; the
writer then offers the rest or returns. Nothing is buffered between the ends and nothing is copied twice.

An end reads one at a time and writes one at a time, so at most one reader and one writer wait on a direction, and a
wait needs no waiter of its own: the waiting task, or the waiting thread, stands in its side's place in the direction,
and a wait allocates nothing. A read and a write that meet wake each other once each way, after the lock is let go of:
a task woken by a worker goes to that worker's next slot, to run there as soon as the waker suspends, as two tasks
meet on a channel; one woken by another thread is handed to a worker as the
[scheduler](../../async/scheduler/README.md) hands such wakes; a woken thread is unparked. A task's [read](read.md),
[read_full](read_full.md) or [write](write.md) costs its task's frame and nothing more: the look at the direction and
the wait are made in that frame, and a wait adds no allocation, so a round trip of a write and a read_full each way
makes four frames. After [read_line](read_line.md), a read goes through its buffer, as on a socket.

A deadline is a timer only while one is set: [set_deadline](set_deadline.md),
[set_read_deadline](set_read_deadline.md) and [set_write_deadline](set_write_deadline.md) arm one for the direction,
and a change cancels it, and so does the end of its half: [close](close.md) cancels both directions' timers,
[close_write](close_write.md) the writes'. A deadline set on a half that has ended is kept as a time and arms no
timer. Where the timers' thread cannot be started (the process at its limit of threads), a deadline is armed all the
same, nothing thrown: its timer waits among the others and fires once a later timer's arming starts the thread, so a
wait under it ends late, never early; an operation that starts after the deadline fails at once all the same. The
timer keeps nothing of the end alive, so an end dropped with its deadline set is still collected. A read
or a write reads the clock only when its direction has a deadline, or a write under an HTTP server's idle bound.

An [http::server](../http/server/README.md) keeps its `write_idle_timeout` over the pair as over a socket: a write
whose reader takes none of its bytes for the bound fails with `std::errc::timed_out`, and each take starts the bound
again. Every write of the pair waits for the reader's answer, so under the bound a write reads the clock once each
time it waits for one; the direction's one timer of the bound is made at the first write that waits and again at most once per bound, never once
per write, and it too keeps nothing of the end alive. [close](close.md) and [close_write](close_write.md) cancel it.

Between the ends of a [simulated_network](../simulated_network/README.md) there are latencies, a bandwidth and
partitions, at the cost of a buffer and a second copy of every byte; this pair is for a test that needs none of them.

## Parameters

None.

## Return value

The two ends.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

// The protocol under test: a line in, the line quoted back
async::task<> quote(net::connection c) {
    while (auto line = co_await c.async_read_line()) {
        if (!*line) {
            break;
        }
        co_await c.async_write("you said: " + **line + "\n");
    }
    if (auto done = co_await c.async_close(); !done) println("{}", done.error().message());
}

int main() {
    auto [client, server] = net::connection::in_memory();
    auto serving = async::spawn(quote(server));
    client.write("hello\n");
    println("{}", client.read_line()->value());
    client.close_write();
    serving.wait();
}
```

Output:

```text
you said: hello
```

## See also

- [tcp::listen](../tcp/listen.md), [tcp::connect](../tcp/connect.md): the same over a socket
- [simulated_network](../simulated_network/README.md): hosts, latencies and partitions in memory, the code unchanged
- [sgcl::net::connection](README.md)
