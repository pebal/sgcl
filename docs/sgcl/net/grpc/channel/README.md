[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md)

# sgcl::net::grpc::channel

```cpp
#include <sgcl/net/grpc/channel.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    class channel {
    public:
        struct options;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::channel` is a client's way to one gRPC server, Go's `grpc.ClientConn`: its calls share the HTTP/2
connections of one [http::client](../../http/client/README.md) — TLS with ALPN `h2` for an `https://` target,
HTTP/2 by prior knowledge (h2c) for `http://`, as gRPC's servers take a plain port — made when the first call needs
one and again after one is lost. The four kinds of call are its methods: [call](call.md) for a unary one,
[server_stream](server_stream.md), [client_stream](client_stream.md) and [bidi_stream](bidi_stream.md) for the
streaming ones, whose messages go through the channels of a [client_call](../client_call/README.md). The stubs
`tools/sgcl_protoc.py --grpc` writes call them with the paths and the types of a service's methods.

Every call carries its deadline as `grpc-timeout` and keeps it on this side too, its metadata after the channel's, and
`grpc-accept-encoding: gzip, identity`, so that a server may compress its answers; its stop resets its stream.

## Rules

- A handle of one word: a copy is the same channel, and its calls go over the same connections; `==` compares which
  channel two handles hold. The idle connections close after the HTTP client's `idle_timeout`; [close](close.md)
  closes them at once and cancels the calls in progress. A channel takes part in the atomics by its word
  ([atomic](../../../core/atomic-handle/README.md), [atomic_ref](../../../core/atomic_ref-handle/README.md)),
  `atomic<net::grpc::channel>`, compared by identity.
- A channel made by the default constructor holds none (`!ch`), nor does a copy of one, nor one moved from it (a
  move copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at
  the call, an async form before its task is made.
- A call is a task on the scheduler: the blocking forms wait for it on a thread of the program, never a worker; a
  task awaits the `async_` form. A streaming call's channels are its own: a dropped
  [client_call](../client_call/README.md) runs to its end.
- The HTTP client under it is a fresh one without a proxy (a proxy of the environment would take h2c as HTTP/1.1),
  or the one the [options](../channel-options.md) give, with HTTP/2 on, no redirects and no decoding of the body.
- A unary method's response metadata, head and trailer, are read through [server_stream](server_stream.md): the
  exchange on the wire is the same.

## Member types

| Type | Definition |
|---|---|
| [options](../channel-options.md) | the TLS, the defaults of the calls, the credentials, the limits, gRPC-Web, the HTTP client |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](channel.md) | a channel to a target, nothing dialed yet |

#### Calls

| Function | Description |
|---|---|
| [call, async_call](call.md) | a unary call: a request, its response |
| [server_stream](server_stream.md) | a request, the server's responses on a channel |
| [client_stream](client_stream.md) | the client's requests on a channel, one response |
| [bidi_stream](bidi_stream.md) | both sides streaming at once |

#### Modifiers

| Function | Description |
|---|---|
| [close](close.md) | the calls cancelled, the connections closed |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | checks whether the handle holds a channel |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles are the same channel |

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
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto reply = ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    println("{}", reply->name);
    srv.close();
}
```

Output:

```text
hello, Ann
```

## See also

- [server](../server/README.md): the other side
- [client_call](../client_call/README.md): a streaming call
- [http::client](../../http/client/README.md): the HTTP/2 under it
- [sgcl::net::grpc](../README.md)
