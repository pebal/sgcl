[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md)

# sgcl::net::grpc::server

```cpp
#include <sgcl/net/grpc/server.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        struct options;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::server` is a gRPC server, Go's `grpc.Server`: methods by their paths, `/package.Service/Method`,
each with a handler of one of the four kinds — [unary](unary.md), [server_streaming](server_streaming.md),
[client_streaming](client_streaming.md), [bidi_streaming](bidi_streaming.md) — the checks run before every handler
([use](use.md)), and the services the library serves for it: [health](../health_status.md) and reflection. It serves
over the module's HTTP server: HTTP/2 by prior knowledge (h2c) on a plain port, h2 by ALPN over TLS, and gRPC-Web on
the same paths, from [serve](serve.md); or as the [handler](handler.md) of an HTTP server of the program's, beside
REST. The stubs `tools/sgcl_protoc.py --grpc` writes register a service's handlers with `add_to`.

A handler takes the call's [context](../context/README.md) and its request, or channels of them, and returns its
response or its status, plainly or as a task; it runs on the scheduler, a call per task. Its error ends the call with
it; an exception ends it `internal`, "internal error", nothing of the exception sent, the
[options](../server-options.md)' `on_error` told, and the server goes on. A call stopped after its deadline passed
(the context's stop) ends with `deadline_exceeded` whatever the handler returns after the stop, whether the handler
or the server writes first; a call whose status went out before the deadline keeps it.

## Rules

- **Who is served.** With no check added by [use](use.md) the server serves every client's call of a method it has,
  those of the health and reflection services among them when the [options](../server-options.md) serve them, as an
  RPC service is closed by its own checks; a check refuses a call by the error it returns (`unauthenticated`,
  `permission_denied`), with that code and text, before the handler. A call of a method the server does not have is
  answered `unimplemented` before any check runs.
- A handle of one word: a copy is the same server. Its methods, checks and health may be set while it serves; each
  call reads them as it starts.
- The status is written once: in the trailer after the messages (HTTP/2's trailing fields, gRPC-Web's last frame), or
  in the head alone when the call ends before its first message (Trailers-Only).
- A response the handler gave goes in one write with the status; a stream's responses go as they are sent, those
  waiting together in one flush.
- The handler's return ends the call, whether or not its client has ended its requests: the requests it did not read
  are dropped, the status goes out after the responses it sent, and the server ends the request's side it no longer
  reads. Over HTTP/2 the stream's reset `NO_ERROR` follows the whole response (RFC 9113 §8.1), and what the client
  sends after it is dropped, its bytes given back to the connection's window; over HTTP/1.1 (gRPC-Web) the server
  answers and closes the connection, the body unread. A client that keeps its side open sees the status as Go's does,
  at once; one that sends on sees its sends fail once the call has ended. The same holds when the server's deadline
  passes: `deadline_exceeded` goes out though the client sends nothing more.
- A server takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)),
  `atomic<net::grpc::server>`, compared by identity.

## Member types

| Type | Definition |
|---|---|
| [options](../server-options.md) | the limits, health, reflection, gRPC-Web, the calls of a connection |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server with no method |

#### Methods

| Function | Description |
|---|---|
| [unary](unary.md) | a unary method and its handler |
| [server_streaming](server_streaming.md) | a method whose server streams |
| [client_streaming](client_streaming.md) | a method whose client streams |
| [bidi_streaming](bidi_streaming.md) | a method where both stream |
| [use](use.md) | a check before every handler |
| [add_descriptor](add_descriptor.md) | a file's descriptor, for reflection |
| [set_serving_status](set_serving_status.md) | what the health service says of a service |

#### Serving

| Function | Description |
|---|---|
| [serve, async_serve](serve.md) | serves on an address or a listener |
| [serve_tls, async_serve_tls](serve_tls.md) | serves over TLS |
| [handler](handler.md) | the server as an HTTP handler |
| [shutdown, async_shutdown](shutdown.md) | stops serving, the calls in progress finished |
| [close](close.md) | stops serving at once |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for; the
pages above say what this server does in them.

| Function | Description |
|---|---|
| [serve](../../mixin/server/serve.md) | serves an address or a listener on the calling thread |
| [serve_tls](../../mixin/server/serve_tls.md) | serves over TLS on the calling thread |
| [shutdown](../../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles are the same server |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

int main() {
    net::grpc::server srv({.health = true});
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    println("{}", net::grpc::check_health(ch).has_value());
    srv.shutdown();
}
```

Output:

```text
hello, Ann
true
```

## See also

- [family::server](../../family/server.md): the family it declares
- [channel](../channel/README.md): the client's side
- [context](../context/README.md): what a handler gets
- [http::server](../../http/server/README.md): the HTTP under it
- [sgcl::net::grpc](../README.md)
