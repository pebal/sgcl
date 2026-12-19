[sgcl](../../README.md) › [net](../README.md) › [udp](../udp/README.md) › socket

# sgcl::net::udp::socket

```cpp
#include <sgcl/net/socket.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct udp {
        class socket
        : public mixin::datagram_socket<socket> {
        public:
            using families = sgcl::families<net::family::datagram_socket>;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::udp::socket` is a UDP socket: what [udp::bind](../udp/bind.md) and [udp::connect](../udp/connect.md) give.
Bound, it receives datagrams from anyone ([receive_from](receive_from.md), which says who sent each, a
[udp::datagram](../udp-datagram.md)) and sends them to any address ([send_to](send_to.md)): Go's
`net.PacketConn` with its `ReadFrom` and `WriteTo`. Connected, it sends to its one peer and receives from it alone
([send](send.md), [receive](receive.md)), the `Read` and `Write` of the `net.Conn` Go's
`net.Dial("udp")` gives.

A socket is a handle of one word, a `tracked_ptr` to the object inside, as a [connection](../connection/README.md) is: a copy
is the same socket, and a handle passed by value into a task keeps it alive for as long as the task runs. Every
operation that may wait comes twice, a blocking form and an `async_` one, both on the
[reactor](../../async/readable.md), so that a close from any task and a deadline end either.

## Rules

- A socket made by the default constructor holds none (`!s`), nor does a copy of one: `operator bool` and `==` work on
  it, and every other operation throws `std::logic_error` at the call, an async form before its task is made. So does
  a function that takes a socket and goes on over it ([dtls::client](../dtls/client.md),
  [dtls::listen](../dtls/listen.md), the serves of [ntp::server](../ntp/server/serve.md),
  [snmp::agent](../snmp/agent/serve.md) and [dns::name_server](../dns-name_server/serve.md)), before any task is
  made and keeping nothing of it.
- A socket takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<net::udp::socket>`, compared by identity.
- A datagram is sent whole or not at all, never split: one larger than a system call is given (`INT_MAX` bytes,
  0x7ffff000 on Linux; macOS refuses more with `EINVAL`) is `EMSGSIZE` before the call. `ENOBUFS` (the interface's
  queue full) is an error, as in Go, not a wait: the socket has room, so a wait for it to be writable would come
  back at once.
- A datagram longer than the buffer of a receive is cut to it, and `truncated` says so (`MSG_TRUNC`).
- The deadlines are absolute, on the module's [clock](../../core/clock/README.md), as a connection's are
  ([set_deadline](../mixin/datagram_socket/set_deadline.md)).
- [close](close.md) from another task ends the receives and sends in progress with `io::errc::closed`.
  A socket not closed is closed by its destructor, on the collector's thread after the sweep that finds it dead.
- Errors are values, [expected\<T, io::error\>](../../io/error/README.md), the operation `read` or `write` and the path the
  socket (`udp 127.0.0.1:5353`, `udp 127.0.0.1:50000->127.0.0.1:53` once connected).
- The multicast members never wait. A group must be multicast and of the socket's family: an IPv4 socket's groups are
  IPv4, an IPv6 socket's IPv6 (a socket of both families takes no IPv4 group, as macOS takes none). The sender's
  settings (interface, TTL, loopback) are IPv4's on an IPv4 socket and IPv6's on the others.

## How it works

Every operation reaches the socket through the handle's one word, and its test for an empty handle is one comparison
of that word with null, on the word the call loads anyway. The throw is a call out of line, which an operation on a
handle that holds one never makes: measured on a send and a receive of multicast datagrams, the operations are no
slower for the test.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](udp-socket.md) | constructs the handle: no socket, or a copy that is the same socket |
| `(destructor)` | releases the handle; the socket is closed by `close`, or when the collector finds it dead |
| `operator=` | makes the handle the same socket as another |

#### Datagrams

| Function | Description |
|---|---|
| [receive_from, async_receive_from](receive_from.md) | receives the next datagram, with its sender |
| [send_to, async_send_to](send_to.md) | sends a datagram to an address |
| [receive, async_receive](receive.md) | receives the next datagram of a connected socket's peer |
| [send, async_send](send.md) | sends a datagram to a connected socket's peer |

#### Closing

| Function | Description |
|---|---|
| [close](close.md) | closes the socket, and ends the operations in progress |
| [is_closed](is_closed.md) | checks whether the socket was closed |

#### Deadlines

| Function | Description |
|---|---|
| [set_read_deadline](set_read_deadline.md) | sets the deadline of the receives |
| [set_write_deadline](set_write_deadline.md) | sets the deadline of the sends |
| [read_deadline](read_deadline.md) | the deadline of the receives |
| [write_deadline](write_deadline.md) | the deadline of the sends |

#### Multicast

| Function | Description |
|---|---|
| [join_group](join_group.md) | joins a multicast group on an interface |
| [leave_group](leave_group.md) | leaves a group |
| [join_source_group](join_source_group.md) | joins a group for one source's datagrams alone |
| [leave_source_group](leave_source_group.md) | leaves a source of a group |
| [set_multicast_interface](set_multicast_interface.md) | sets the interface the datagrams to groups leave by |
| [set_multicast_ttl](set_multicast_ttl.md) | sets their TTL, the hop limit for IPv6 |
| [multicast_ttl](multicast_ttl.md) | their TTL |
| [set_multicast_loopback](set_multicast_loopback.md) | sets whether this machine's members get them too |
| [multicast_loopback](multicast_loopback.md) | whether this machine's members get them |

#### Observers

| Function | Description |
|---|---|
| [local_endpoint](local_endpoint.md) | the address the socket is bound to |
| [remote_endpoint](remote_endpoint.md) | the peer of a connected socket |
| [operator bool](operator_bool.md) | checks whether the handle holds a socket |

#### From net::mixin::datagram_socket

[mixin::datagram_socket](../mixin/datagram_socket/README.md), over [set_read_deadline](set_read_deadline.md) and
[set_write_deadline](set_write_deadline.md).

| Function | Description |
|---|---|
| [set_deadline](../mixin/datagram_socket/set_deadline.md) | sets the deadline of both directions |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same socket |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

// Answers every datagram with its size
async::task<> measure(net::udp::socket s) {
    vector<byte> room(512);
    while (auto d = co_await s.async_receive_from(room)) {
        co_await s.async_send_to(to_string(d->size), d->from);
    }
}

int main() {
    net::udp::socket server = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(measure(server));

    net::udp::socket client = net::udp::bind("127.0.0.1:0");
    vector<byte> answer(16);
    for (string text : {"a", "datagram"}) {
        client.send_to(text.as_span(), server.local_endpoint());
        net::udp::datagram d = client.receive_from(answer).value();
        answer.resize(d.size);
        println("{}: {}", text, string(answer));
        answer.resize(16);
    }
    if (auto done = server.close(); !done) println("{}", done.error().message());
    serving.wait();
}
```

Output:

```text
a: 1
datagram: 8
```

## See also

- [family::datagram_socket](../family/datagram_socket.md): the family it declares
- [udp](../udp/README.md): what makes a socket, [listen_multicast](../udp/listen_multicast.md) a multicast one
- [udp::datagram](../udp-datagram.md): what a `receive_from` gives
- [connection](../connection/README.md): a stream
