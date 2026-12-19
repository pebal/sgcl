[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::server

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct server;  // async_serve(address) -> task<expected<void, io::error>>, and close()
}
```

The family of the servers of a protocol: whatever serves an address, `async_serve(address)`, until it is shut down
or closed, has `close()`, and declares the family in one line. Its members are the eleven servers of the library —
[dns::name_server](../dns-name_server/README.md), [grpc::server](../grpc/server/README.md),
[http::server](../http/server/README.md), [imap::server](../imap/server/README.md),
[mqtt::broker](../mqtt/broker/README.md), [ntp::server](../ntp/server/README.md),
[pop3::server](../pop3/server/README.md), [smtp::server](../smtp/server/README.md),
[snmp::agent](../snmp/agent/README.md), [socks5::server](../socks5-server/README.md) and
[ssh::server](../ssh/server/README.md). What they all share is those two; `async_serve` of a listener,
`async_serve_tls` and `async_shutdown` are the class's where it has them, and the provider gives their forms for a
thread there. The family is static: a function over it takes the full class and calls its operations through its own
type.

## Contract

What a function over `const req::declares<net::family::server> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `async_serve(address)` | `async::task<expected<void, io::error>> async_serve(const string& address) const`, exactly that task type | a task that listens on the address and serves until `close()` or a shutdown; its result never a value: `errc::server_closed`, or the error of the listen | required | a task for each connection (a datagram server: each request), for as long as it lives |
| `close()` | `close() const`; any result | the server stopped: its `async_serve` ends with `errc::server_closed` | required | the server's |

The contract asks for no `noexcept`: an [imap::server](../imap/server/README.md)'s and a
[pop3::server](../pop3/server/README.md)'s `async_serve` throw `std::invalid_argument` at the call for an empty
store.

## Implications

`server` implies nothing and is implied by nothing.

## Provider

[mixin::server\<D\>](../mixin/server/README.md) gives the forms for a thread, each the class's `async_` form waited
for: [serve](../mixin/server/serve.md) of an address, and of a listener where the class has
`async_serve(const net::listener&)`; [serve_tls](../mixin/server/serve_tls.md) where it has `async_serve_tls`;
[shutdown](../mixin/server/shutdown.md) where it has `async_shutdown`. A server whose serve takes a default address
(`dns::name_server`'s `":53"`, `ntp::server`'s `":123"`, `snmp::agent`'s `":161"`) declares its own `serve`, which
hides the provider's.

## Value

None. Nobody takes "any server" to keep; a server is the program's to run.

## The form of a function

- A function over any server takes the full class, `const req::declares<net::family::server> auto& s`, and calls
  `s.async_serve(address)`, `s.close()`, and the provider's `s.serve(address)`: the class's own members run (a
  server with a default address serves it), and nothing is made at the call. A task takes it by value, a copy of
  the handle; a function that needs `serve_tls` or `shutdown` asks for it in its own `requires`.
- A test checks membership with `static_assert(req::declares<T, net::family::server>)`, and its negation for a type
  outside the family: an [s3::server](../s3/server/README.md), a client, a [listener](../listener/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::server>;`, `async_serve(const string&)` and
`close()`; it derives [mixin::server](../mixin/server/README.md) for `serve` on a thread.

## Satisfied by

- the eleven servers above;
- a class with the line, `async_serve` of an address and `close()`.

Not by an [s3::server](../s3/server/README.md), a handler of an `http::server`'s requests that serves no address of
its own, nor by a client or a [listener](../listener/README.md), nor by a class with the same methods and no line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/s3.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

// Any server on a free port of the loopback for a moment, then closed; a task takes it by value
async::task<bool> try_serve(req::declares<net::family::server> auto srv) {
    auto serving = async::spawn(srv.async_serve("127.0.0.1:0"));
    co_await async::sleep(20ms);
    srv.close();
    auto served = co_await serving;
    co_return served.error().code() == net::errc::server_closed;
}

int main() {
    println("{} {}", try_serve(net::http::server()).wait(), try_serve(net::ntp::server()).wait());

    println("{} {}", req::declares<net::http::server, net::family::server>,
            req::declares<const net::ntp::server&, net::family::server>);
    println("{} {}", req::declares<net::s3::server, net::family::server>,
            req::declares<net::http::client, net::family::server>);
}
```

Output:

```text
true true
true true
false false
```

## See also

- [The families of net](README.md)
- [mixin::server](../mixin/server/README.md): the forms for a thread
- [req::declares](../../core/req/declares.md)
