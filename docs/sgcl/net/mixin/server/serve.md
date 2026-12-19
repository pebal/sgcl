[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md) › [server](README.md)

# sgcl::net::mixin::server\<D\>::serve

```cpp
expected<void, io::error> serve(const string& address) const;     // (1)
expected<void, io::error> serve(const net::listener& l) const;    // (2)
```

Serves on the calling thread until the server is shut down or closed: `D`'s `async_serve` waited for. The
connections are served on the scheduler, each in a task of its own, while the thread waits; it is Go's
`ListenAndServe` and `Serve`. For a thread of the program's (main's), never a worker, which would wait for itself:
a task writes `co_await s.async_serve(address)`.

1. Listens on `address` (`":8080"` every address of both families, `"127.0.0.1:8080"` one). Every member has it; a
   member whose own serve takes a default address hides it with that one.
2. Serves the connections of a listener the program made: of [tcp::listen](../../tcp/listen.md),
   [unix_domain::listen](../../unix_domain/listen.md) or [tls::listen](../../tls/listen.md). Takes part where `D`
   has `async_serve(const net::listener&)`.

What the server does with each connection, and when it ends, is the member's own: the page of its `serve`
([http::server::serve](../../http/server/serve.md) and the others) says it.

## Parameters

| Parameter | Description |
|---|---|
| `address` | the address to listen on, `"host:port"`; no host is every address, port 0 a free one |
| `l` | the listener whose connections are served |

## Return value

Never a value: [errc](../../errc.md)`::server_closed` once the server was shut down or closed, or the error of the
listen or of an accept, as the member's `async_serve` gives it.

## Complexity

A task for each connection, for as long as it lives.

## Exceptions

- `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- What `D`'s `async_serve` throws at the call: `std::invalid_argument` of an [imap::server](../../imap/server/README.md)
  or a [pop3::server](../../pop3/server/README.md) whose `backend` is empty; `std::logic_error` of an empty listener
  (default-constructed), which every member's form over a listener throws before a task is made.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /hello", [](net::http::request, net::http::response_writer w) {
        w.write("hello\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/hello";
    thread visitor([srv, url] {
        net::http::client web;
        net::http::response res = web.get(url);
        print("{}", res.text().value());
        srv.shutdown();
    });
    auto served = srv.serve(l);  // this thread, until the shutdown
    visitor.join();
    println("{}", served.error().code() == net::errc::server_closed);
}
```

Output:

```text
hello
true
```

## See also

- [serve_tls](serve_tls.md): over TLS
- [shutdown](shutdown.md): what ends it gracefully
- [sgcl::net::mixin::server](README.md)
