[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md)

# sgcl::net::amqp::client

```cpp
#include <sgcl/net/amqp/client.h>   // or <sgcl/net/amqp.h>

namespace sgcl::net::amqp {
    class client;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::amqp::client` is a connection to an AMQP 0-9-1 broker: [connect](connect.md) dials, logs in (PLAIN)
and opens the vhost; [open_channel](open_channel.md) opens the [channels](../channel/README.md) the work is done on.
`amqp.Connection` of Go's amqp091-go, its channels the same.

## Rules

- A handle of one word, as a connection is: a copy is the same connection, and `==` compares which connection two
  handles hold. A client takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md),
  [atomic_ref](../../../core/atomic_ref-handle/README.md)), `atomic<net::amqp::client>`, compared by identity.
- A client made by the default constructor holds none (`!c`), nor does a copy of one, nor one moved from it (a move
  copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at the
  call, an async form before its task is made.
- A task of the module reads the connection and gives each frame to its channel; heartbeats go both ways at the
  interval the two sides agreed.
- After [close](close.md), the broker's connection.close or a failure of the connection, every call fails with
  the error that ended it.

## How it works

A connection's reader takes the frames as they come and hands each message to its consumer (or to the call that
waits for it). A body is made in the delivery's own string: a body frame whose bytes have not all arrived is read
straight into that string's room, not gathered in the reader's buffer and copied out. The room grows with what has
arrived (at most 64 KiB past it, doubling, never past the size the content header declares), so a broker's announced
size is trusted only as far as its bytes and the rooms of a body add up to under twice its size; the finished body
is handed over without a copy, and nothing of it stays with the channel. A body frame that came whole with the read
of its head is copied once out of the reader's buffer. A content header that declares a body past the options'
`max_body` (128 MiB by default) ends the connection with `errc::content_too_large` before a byte of the body is read.
The reader's buffer, which gathers every other frame until it is whole (`frame_max` at most), and the connect's own
buffer of the handshake's frames are plain memory the collector's trigger counts.

The reader's read after one that brought less than it asked waits for the socket's readiness without trying first:
on a TCP socket a short read took all there was, and the bytes that come after it bring the readiness, so a get or a
confirm costs one system call for its answer's read where a try that finds nothing made it two. What this does not
catch: a broker's urgent data (TCP's out-of-band byte, which AMQP does not use) ends a read before the bytes behind it
with no readiness for them, so those bytes are read with the broker's next bytes (its next heartbeat, when
heartbeats are on) or its close, rather than at once (macOS's getsockopt(2): a receive may return less when the next data is of
another type; Linux's epoll(7) reads a short read of a stream socket the same way, untested here). It stops holding
for a broker that sends urgent data; lifting it would take a try after every short read, a system call a read.

A synchronous method's timeout is one deadline, the options' `timeout` after the method is written, and one task of the
connection looks after the deadlines of all its channels: it sleeps until the earliest one it has seen, or, with none,
until a method or a confirmed publication stores one; no timer is made for a method. Past its deadline the method fails
with `ETIMEDOUT` and its channel is closed ([rule 5](../README.md#the-rules)). A confirmed publication's wait for its
ack is a deadline of the same kind, the timeout after the publication is written, looked after by the same task: past it
the publication fails with `ETIMEDOUT` and the channel goes on (the ack that comes later settles nothing). The task
looks at a channel's publications from the oldest and stops at the first not yet due or with no deadline stored yet, so
a look costs the publications it ends and one more. No method or publication fails before its deadline; one may fail
late by as long as its task was held up between reading the clock and storing the deadline, and a publication queued
behind an earlier one of its channel by as long as that one took to store its own deadline after it: its write, a wait
for room in the socket's buffer, a hold-up of its task. A write has the timeout only while it waits for room in the
socket's buffer; one that waits past it ends the connection with `ETIMEDOUT`.

A frame written while another write is in progress, and an acknowledgement, goes to the connection's outbox, which a
task of the connection writes as one block; a publication that finds more than 4 MiB there waits until that task has
taken it. The outbox and the block being written are plain memory the collector's trigger counts: a block past 1 MiB
is given back once written, and both are given back when the connection ends, whatever ends it (`close`, a write that
failed or waited past `timeout`, the broker's Close), not left to the sweep of a client the program let go of.

## Member types

| Type | Definition |
|---|---|
| [options](../client-options.md) | how a client talks to its broker |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | no connection, or a copy of one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another connection |
| [connect, async_connect](connect.md) | a connection to a broker |
| [open_channel, async_open_channel](open_channel.md) | a channel of the connection |
| [blocked](blocked.md) | whether the broker stopped reading publications |
| [close, async_close](close.md) | the connection ended |
| [operator bool](operator_bool.md) | whether the handle holds a connection |
| [operator==](operator_cmp.md) | whether two handles are the same connection |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/").value();
    net::amqp::channel ch = c.open_channel().value();
    ch.declare_queue("hello").value();
    ch.publish("", "hello", "Hello, World!").value();
    auto d = ch.get("hello").value();
    println("{}", d->text());
    ch.ack(d->delivery_tag);
    if (auto done = c.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
Hello, World!
```

## See also

- [channel](../channel/README.md)
- [amqp](../README.md)
