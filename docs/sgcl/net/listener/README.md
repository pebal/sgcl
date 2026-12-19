[sgcl](../../README.md) › [net](../README.md)

# sgcl::net::listener

```cpp
#include <sgcl/net/connection.h>   // or <sgcl/net.h>

namespace sgcl::net {
    class listener {
    public:
        using families = sgcl::families<net::family::listener>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::listener` is a listening socket and the [connections](../connection/README.md) it accepts: what
[tcp::listen](../tcp/listen.md), [unix_domain::listen](../unix_domain/listen.md) and [tls::listen](../tls/listen.md) give.
It is Go's `net.Listener`: `Accept`, `Close` and `Addr` are [accept](accept.md),
[close](close.md) and [local_endpoint](local_endpoint.md). A server is a loop of `accept` and a
task per connection; [net::http::server](../http/server/README.md) takes a listener as it is, a TLS one included.

A listener is a handle of one word, a `tracked_ptr` to the object inside, as a [connection](../connection/README.md) is: a
copy is the same listener, and a handle passed by value into a task keeps it alive for as long as the task runs.

## Rules

- A listener made by the default constructor holds none (`!l`), nor does a copy of one: `operator bool` and `==` work
  on it, and every other operation throws `std::logic_error` at the call, an async form before its task is made. So
  does a function that takes a listener and goes on over it (a server's serve, as
  [http::server::serve](../http/server/serve.md), [tls::listen](../tls/listen.md),
  [proxy_protocol::listen](../proxy_protocol/listen.md), [ssh::client::serve_socks5](../ssh/client/serve_socks5.md)),
  before any task is made and keeping nothing of it.
- [accept](accept.md) has no deadline of its own: [close](close.md) from another task is how a
  wait for the next connection is ended (Go's `SetDeadline` on a listener, which a server uses for the same, is not
  here). The accepts in progress then end with `io::errc::closed`.
- When the descriptors run out, `accept` waits and tries again rather than spin or fail, as Go's server does.
- An accepted TCP connection has Nagle's algorithm off and keep-alive probes after 15 s, as a dialed one, as in Go.
- A unix listener's close removes its socket's file, as in Go.
- A listener not closed is closed by its destructor, on the collector's thread after the sweep that finds it dead.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](listener.md) | constructs the handle: no listener, or a copy that is the same listener |
| `(destructor)` | releases the handle; the socket is closed by `close`, or when the collector finds the listener dead |
| `operator=` | makes the handle the same listener as another |

#### Accepting

| Function | Description |
|---|---|
| [accept, async_accept](accept.md) | waits for the next connection |
| [close](close.md) | stops listening, and ends the accepts in progress |
| [is_closed](is_closed.md) | checks whether the listener was closed |

#### Observers

| Function | Description |
|---|---|
| [local_endpoint](local_endpoint.md) | the address it listens on, the port the system chose included |
| [path](path.md) | the path of a unix listener |
| [operator bool](operator_bool.md) | checks whether the handle holds a listener |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same listener |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> greet(net::connection c) {
    co_await c.async_write("hello\n");
    if (auto done = co_await c.async_close(); !done) println("{}", done.error().message());
}

// Accepts until the listener is closed, a task per connection
async::task<> serve(net::listener l) {
    while (auto c = co_await l.async_accept()) {
        async::go(greet(*c));
    }
}

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto server = async::spawn(serve(l));
    for (int i : range(3)) {
        net::connection c = net::tcp::connect(l.local_endpoint());
        println("{}: {}", i, c.read_line()->value());
        if (auto done = c.close(); !done) println("{}", done.error().message());
    }
    // the accept in progress ends, and so does the loop
    if (auto done = l.close(); !done) println("{}", done.error().message());
    server.wait();
}
```

Output:

```text
0: hello
1: hello
2: hello
```

## See also

- [family::listener](../family/listener.md): the family it declares
- [tcp::listen](../tcp/listen.md), [unix_domain::listen](../unix_domain/listen.md): what makes a listener
- [connection](../connection/README.md): what it accepts
- [tls::listen](../tls/listen.md), [proxy_protocol::listen](../proxy_protocol/listen.md): listeners over a listener
- `tests/net/socket.cpp`
