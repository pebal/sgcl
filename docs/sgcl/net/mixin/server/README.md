[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md)

# sgcl::net::mixin::server\<D\>

```cpp
#include <sgcl/net/mixin/server.h>   // or <sgcl/net.h>

namespace sgcl::net::mixin {
    template<class D>
    class server;
}
```

`sgcl::net::mixin::server<D>` is the provider of the servers of a protocol: a server listens on an address, or
takes the connections of a listener the program made, and serves them until it is shut down or closed. The class has
what is its own — `async_serve` of an address (and of a listener, or of a UDP socket, where it has them),
`async_serve_tls`, `async_shutdown` and `close()` — and the provider gives the forms for a thread, each the `async_`
form waited for: [serve](serve.md), [serve_tls](serve_tls.md), [shutdown](shutdown.md). `serve` blocks the thread
(main's, as Go's `ListenAndServe` blocks its goroutine) while the connections are served on the scheduler.

The class declares [family::server](../../family/server.md) in its own `families` line; the provider declares
nothing. Every server of the library derives it: [dns::name_server](../../dns-name_server/README.md),
[grpc::server](../../grpc/server/README.md), [http::server](../../http/server/README.md),
[imap::server](../../imap/server/README.md), [mqtt::broker](../../mqtt/broker/README.md),
[ntp::server](../../ntp/server/README.md), [pop3::server](../../pop3/server/README.md),
[smtp::server](../../smtp/server/README.md), [snmp::agent](../../snmp/agent/README.md),
[socks5::server](../../socks5-server/README.md) and [ssh::server](../../ssh/server/README.md).

## Rules

- `D` names itself as the argument (`class server : public net::mixin::server<server>`), declares
  [family::server](../../family/server.md) in its own line and has `async_serve(const string&)`; each other form
  exists where `D` has its `async_` form: `serve(listener)` where it has `async_serve(listener)`, `serve_tls` where
  it has `async_serve_tls`, `shutdown` where it has `async_shutdown`. `socks5::server` and `ssh::server` have no
  `serve_tls`.
- A server whose serve takes a default address declares its own `serve`, which hides the provider's by ordinary
  lookup: `dns::name_server` (`":53"`) brings the provider's other forms back with a using-declaration;
  `ntp::server` (`":123"`) and `snmp::agent` (`":161"`) serve datagrams, have no `shutdown` (`close()` ends them) and
  use nothing of the provider.
- The forms are for a thread of the program's, never a worker, which would wait for itself; a task writes
  `co_await s.async_serve(address)`.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The server that derives the provider and names itself as the argument. It declares [family::server](../../family/server.md) in its own line and has `async_serve(const string&)`, and `async_serve(const net::listener&)`, `async_serve_tls` and `async_shutdown` where it has them. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Serving

| Function | Description |
|---|---|
| [serve](serve.md) | serves an address, or a listener of the program's, until the server is shut down or closed |
| [serve_tls](serve_tls.md) | the same over TLS, with the config's certificates |
| [shutdown](shutdown.md) | ends the server gracefully and waits for its connections to finish |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

// A server of the program: a greeting over HTTP, served by an http::server it keeps. It declares the
// family and gives async_serve, of an address and of a listener, async_shutdown and close; the provider
// gives serve and shutdown, the forms for a thread.
class greeter
    : public net::mixin::server<greeter> {
public:
    using families = sgcl::families<net::family::server>;

    greeter() {
        _http.route("GET /", [](net::http::request, net::http::response_writer w) {
            w.write("hello\n");
        });
    }

    async::task<expected<void, io::error>> async_serve(const string& address) const {
        return _http.async_serve(address);
    }

    async::task<expected<void, io::error>> async_serve(const net::listener& l) const {
        return _http.async_serve(l);
    }

    async::task<> async_shutdown() const { return _http.async_shutdown(); }
    void close() const { _http.close(); }

private:
    net::http::server _http;
};

int main() {
    greeter g;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    string url = "http://" + l.local_endpoint().to_string() + "/";
    // a client on a thread of its own, which shuts the server down once answered
    thread client([g, url] {
        net::http::client web;
        auto r = web.get(url);
        print("{}", r ? r->text().value() : r.error().message());
        g.shutdown();
    });
    auto served = g.serve(l);
    client.join();
    println("{}", served.error().code() == net::errc::server_closed);
}
```

Output:

```text
hello
true
```

## See also

- [family::server](../../family/server.md): what `D` declares and has, and what a function over any member takes
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [the mixins of net](../README.md)
