[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::listener

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct listener;  // accept() -> expected<C, io::error>, C a class, async_accept(), close(),
                      // is_closed(), local_endpoint()
}
```

The family of the listening endpoints: whatever gives the next connection of its kind, `accept()` and
`async_accept()`, has `close()`, `is_closed()` and `local_endpoint()`, and declares the family in one line. The kind
of connection is the class's: a [net::listener](../listener/README.md), of TCP, of unix sockets and of TLS over
them, gives a [connection](../connection/README.md); a [dtls::listener](../dtls/listener/README.md) a
[dtls::connection](../dtls/connection/README.md), an association over UDP. It is Go's `net.Listener`, whose `Accept`
gives one interface for every kind; here a function over any listener gets the class's own connection, by its type.
The family is static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<net::family::listener> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `accept()` | `expected<C, io::error> accept() const`, `C` a class (the kind of connection) | the next connection, waited for on the calling thread; or the error, `io::errc::closed` after `close()` | required | the kind's: a wait for the next connection, or for a handshake to end |
| `async_accept()` | `async::task<expected<C, io::error>> async_accept() const`, a task whose `wait()` gives the result of `accept` | the same, as a task that gives its worker back while it waits | required | the kind's |
| `close()` | `expected<void, io::error> close() const`; anything convertible | no more connections; the accepts in progress end | required | one system call |
| `is_closed()` | `bool is_closed() const`; anything convertible | whether `close()` was called | required | constant |
| `local_endpoint()` | `endpoint local_endpoint() const`; anything convertible | the address the listener is bound to, its port among it | required | constant |

The contract asks for no `noexcept`.

## Implications

`listener` implies nothing and is implied by nothing.

## Provider

None. An accept of a stream socket and one of DTLS share nothing but the name — `net::listener`'s waits on the
reactor for the kernel's next connection, `dtls::listener`'s for a handshake over a UDP socket to end.

## Value

None. No function of the library keeps "any listener"; the servers take the `net::listener` they serve.

## The form of a function

- A function over any listener takes the full class, `const req::declares<net::family::listener> auto& l`, and
  calls `l.accept()`, `l.local_endpoint()`, `l.close()`: the class's own members run, and nothing is made at the
  call. A task takes it by value, a copy of the handle.
- A test checks membership with `static_assert(req::declares<T, net::family::listener>)`, and its negation for a
  type outside the family: a [connection](../connection/README.md), a class with the methods and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::listener>;`, and the five members of the
contract's shape.

## Satisfied by

- [net::listener](../listener/README.md) (TCP, unix sockets, TLS over them),
  [dtls::listener](../dtls/listener/README.md);
- a class with the line and the five members.

Not by a [connection](../connection/README.md), nor by an [http::websocket](../http/websocket/README.md), whose
accept is the upgrade of one request, nor by a class with the same methods and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

// Any listener: where it listens, then closed
void stop(const req::declares<net::family::listener> auto& l) {
    println("closing {}", l.local_endpoint().address());
    if (auto done = l.close(); !done) println("{}", done.error().message());
    println("{}", l.is_closed());
}

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    stop(l);

    println("{} {}", req::declares<net::listener, net::family::listener>,
            req::declares<net::dtls::listener, net::family::listener>);
    println("{} {}", req::declares<net::connection, net::family::listener>,
            req::declares<net::http::websocket, net::family::listener>);
}
```

Output:

```text
closing 127.0.0.1
true
true true
false false
```

## See also

- [The families of net](README.md)
- [net::listener](../listener/README.md), [dtls::listener](../dtls/listener/README.md): the members
- [transport](transport.md): the kinds whose `listen` gives a `net::listener`
- [req::declares](../../core/req/declares.md)
