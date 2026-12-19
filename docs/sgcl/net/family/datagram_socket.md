[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::datagram_socket

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct datagram_socket;  // send, receive and their async_ forms, close(), is_closed(), the two
                             // endpoints, the deadlines of both directions
}
```

The family of the sockets of datagrams: whatever sends and receives messages whole or not at all, `send(data)` and
`receive(buffer)` with their forms for a task, closes, gives its two endpoints and has a deadline for each
direction, and declares the family in one line. Its members are a [udp::socket](../udp-socket/README.md), a
connected or bound UDP socket, and a [dtls::connection](../dtls/connection/README.md), an association of DTLS over
one: the shapes coincide to the error type. It is what Go's `net.PacketConn` and a DTLS `net.Conn` share. The family
is static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<net::family::datagram_socket> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `receive(buffer)` | `expected<size_t, io::error> receive(span<byte> buffer) const`; anything convertible | one message put at the front of `buffer`, written in place, its size; or the error | required | one message, waited for on the calling thread up to the read deadline |
| `async_receive(buffer)` | `async::task<expected<size_t, io::error>> async_receive(const slice<byte>& buffer) const`, exactly that task type | the same, as a task | required | the same |
| `send(data)` | `expected<size_t, io::error> send(span<const byte> data) const`; anything convertible | `data`, read where it lies, sent as one message, its size; or the error | required | one message |
| `async_send(data)` | `async::task<expected<size_t, io::error>> async_send(const slice<const byte>& data) const`, exactly that task type | the same, as a task | required | one message |
| `close()` | `expected<void, io::error> close() const`; anything convertible | the socket closed | required | one system call |
| `is_closed()` | `bool is_closed() const`; anything convertible | whether it was closed | required | constant |
| `local_endpoint()`, `remote_endpoint()` | `endpoint local_endpoint() const`, `endpoint remote_endpoint() const`; anything convertible | the address the socket is bound to, and the peer's | required | constant |
| `set_read_deadline(t)`, `set_write_deadline(t)` | `void set_read_deadline(time_point t) const`, the same for writing; any result | the absolute time a wait of that direction ends at, `time_point()` none | required | constant |
| `read_deadline()`, `write_deadline()` | `time_point read_deadline() const`, the same for writing; anything convertible | the deadline in effect | required | constant |

The contract asks for no `noexcept`, and the members' operations are not: on an empty handle each throws
`std::logic_error`. The forms on the calling thread take a `span`, so any contiguous memory passes, a buffer on the
stack among it; the forms for a task take a `slice`, which keeps its owner alive until the task ends.

## Implications

`datagram_socket` implies nothing and is implied by nothing: a message is received whole, so a socket of datagrams
is not a [reader](../../io/family/reader.md) of io, whose reads take a stream in pieces of any size.

## Provider

[mixin::datagram_socket\<D\>](../mixin/datagram_socket/README.md) gives a member
[set_deadline](../mixin/datagram_socket/set_deadline.md), one deadline of both directions over the class's
`set_read_deadline` and `set_write_deadline`.

## Value

None. No function of the library keeps "any socket of datagrams"; the servers over UDP take the `udp::socket` they
serve.

## The form of a function

- A function over any socket of datagrams takes the full class,
  `const req::declares<net::family::datagram_socket> auto& s`, and calls `s.send(data)`, `s.receive(buffer)`, and
  the provider's `s.set_deadline(t)`: the class's own members run, and nothing is made at the call. A task takes it
  by value, a copy of the handle.
- A test checks membership with `static_assert(req::declares<T, net::family::datagram_socket>)`, and its negation
  for a type outside the family: a [connection](../connection/README.md), a stream; [udp](../udp/README.md), the
  kind whose functions make a socket.

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::datagram_socket>;`, and the members of the
contract's shape; it derives [mixin::datagram_socket](../mixin/datagram_socket/README.md) for `set_deadline`.

## Satisfied by

- [udp::socket](../udp-socket/README.md), [dtls::connection](../dtls/connection/README.md);
- a class with the line and the members of the contract.

Not by a [connection](../connection/README.md), a stream of bytes, nor by [udp](../udp/README.md), the kind of
socket whose functions make one, nor by a class with the same methods and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net.h>

using namespace sgcl;

// A message out on any socket of datagrams, its size or the error
string send_note(const req::declares<net::family::datagram_socket> auto& s, const string& note) {
    auto n = s.send(note.as_span());
    return n ? to_string(*n) + " bytes" : n.error().message();
}

int main() {
    net::udp::socket in = net::udp::bind("127.0.0.1:0");
    net::udp::socket out = net::udp::connect(in.local_endpoint().to_string());
    println("{}", send_note(out, "hello"));

    println("{} {}", req::declares<net::udp::socket, net::family::datagram_socket>,
            req::declares<net::dtls::connection, net::family::datagram_socket>);
    println("{} {}", req::declares<net::connection, net::family::datagram_socket>,
            req::declares<net::udp, net::family::datagram_socket>);
}
```

Output:

```text
5 bytes
true true
false false
```

## See also

- [The families of net](README.md)
- [mixin::datagram_socket](../mixin/datagram_socket/README.md): one deadline of both directions
- [udp::socket](../udp-socket/README.md), [dtls::connection](../dtls/connection/README.md): the members
- [req::declares](../../core/req/declares.md)
