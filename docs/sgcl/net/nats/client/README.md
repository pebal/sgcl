[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md)

# sgcl::net::nats::client

```cpp
#include <sgcl/net/nats/client.h>   // or <sgcl/net/nats.h>

namespace sgcl::net::nats {
    class client;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::nats::client` is a connection to a NATS server: [connect](connect.md) dials and sends CONNECT; then
[publish](publish.md), [subscribe](subscribe.md), [request](request.md) and [respond](respond.md). `nats.Conn` of
Go's nats.go.

## Rules

- A handle of one word: a copy is the same connection, and `==` compares which connection two handles hold; every
  call may come from any task at once. A client takes part in the atomics by its word
  ([atomic](../../../core/atomic-handle/README.md), [atomic_ref](../../../core/atomic_ref-handle/README.md)),
  `atomic<net::nats::client>`, compared by identity.
- A client made by the default constructor holds none (`!nc`), nor does a copy of one, nor one moved from it (a move
  copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at the
  call, an async form before its task is made.
- A task of the module reads the connection and gives each message to its subscription; another writes what the
  publications buffered; a third looks after the deadlines of the requests (How it works). PINGs go out every
  `ping_interval`, from a fourth; a server that leaves `max_pings_out` of them unanswered ends the connection as
  stale.
- There is no reconnection: a connection that ends ends the client; the program connects again.
- After [close](close.md), [drain](drain.md) or the connection's end, every call fails with the error that ended it.

## How it works

The connection's reader takes the server's lines and messages as they come, in reads of 32 KiB. A message of
under 32 KiB of data is copied once out of the read buffer into the message. A larger one is made in the message's
own string as its bytes arrive: its room grows with what has arrived (at most 64 KiB past it, doubling, never past
the size its line declares), so a size the server writes is trusted only as far as its bytes, the finished message
is handed to its subscription without a copy, and the read buffer holds only lines, small messages and the header
block of a larger one, which is read whole there before its data (`max_payload` at most). A read
buffer emptied after a message past 64 KiB is given back. The read buffer, and the connect's buffer of the server's
first lines, are plain memory the collector's trigger counts. The largest message taken either way is the server's
`max_payload`, at most 64 MiB whatever the server announces (nats-server's own ceiling): a larger one ends the
connection, and a larger publication is refused before it is sent.

The reader's read after one that brought less than it asked waits for the socket's readiness without trying first: on
a TCP socket a short read took all there was, and the bytes that come after it bring the readiness, so a reply costs
one system call for its read where a try that finds nothing made it two. What this does not catch: a server's urgent
data (TCP's out-of-band byte, which NATS does not use) ends a read before the bytes behind it with no readiness for
them, so those bytes are read with the server's next bytes (its PONG to the client's next PING, when `ping_interval`
is above zero) or its close, rather than at once (macOS's getsockopt(2): a receive may return less when the next data
is of another type; Linux's epoll(7) reads a short read of a stream socket the same way, untested here). It stops
holding for a server that sends urgent data; lifting it would take a try after every short read, a system call a read.

A request's timeout is one deadline, the timeout after its message is written, kept in the request itself; one task of
the client looks after the deadlines of all its requests: it sleeps until the earliest one it has seen, or, with none,
until a request stores one, and a request whose deadline comes before the one it sleeps until wakes it. No timer is made
for a request, nothing is allocated for its deadline and no lock is taken for it. A look goes over the requests in
flight, one step each under the client's lock; the task looks at the deadline it sleeps until and at each wake, so a
request whose deadline comes before those of every request in flight costs one look. Past its deadline the request fails
with `ETIMEDOUT` and is taken off the client, so a reply that comes later is dropped. No request fails before its
deadline. A write has the options' `timeout` only while it waits for room in the socket's buffer; one that waits past it
ends the connection with `ETIMEDOUT`.

A line written while another write is in progress goes to the client's outbox, which a task of the client writes as
one block; a publication that finds more than 4 MiB there waits until that task has taken it. The outbox and the block
being written are plain memory the collector's trigger counts: a block past 1 MiB is given back once written, and both
are given back when the connection ends, whatever ends it (`close`, a write that failed or waited past `timeout`, the
server's end), not left to the sweep of a client the program let go of.

## Member types

| Type | Definition |
|---|---|
| [options](../client-options.md) | how a client talks to its server |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | no connection, or a copy of one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another connection |
| [connect, async_connect](connect.md) | a connection to a server |
| [publish, async_publish](publish.md) | a message to a subject |
| [subscribe, async_subscribe](subscribe.md) | a subject's messages |
| [request, async_request](request.md) | a request and its reply |
| [respond, async_respond](respond.md) | a reply to a message |
| [flush, async_flush](flush.md) | everything written read by the server |
| [drain, async_drain](drain.md) | the subscriptions ended, the connection closed |
| [close](close.md) | the connection closed at once |
| [server_id](server_id.md) | the server's id |
| [max_payload](max_payload.md) | the largest message the server takes |
| [operator bool](operator_bool.md) | whether the handle holds a connection |
| [operator==](operator_cmp.md) | whether two handles are the same connection |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    net::nats::subscription sub = nc.subscribe("greetings.*").value();
    nc.publish("greetings.en", "Hello").value();
    nc.publish("greetings.pl", "Cześć").value();
    for (int i = 0; i < 2; ++i) {
        auto m = sub.receive().value();
        println("{}: {}", m.subject, m.text());
    }
}
```

Output:

```text
greetings.en: Hello
greetings.pl: Cześć
```

## See also

- [subscription](../subscription/README.md)
- [nats](../README.md)
