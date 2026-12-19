[sgcl](../../README.md) › [net](../README.md) › grpc

# sgcl::net::grpc

```cpp
#include <sgcl/net/grpc.h>   // namespace sgcl::net::grpc
```

gRPC, what Go has in `google.golang.org/grpc`, on the module's own HTTP/2: a [channel](channel/README.md), a
client's way to one server, over TLS with ALPN `h2` for an `https://` target and by prior knowledge (h2c) for
`http://`; a [server](server/README.md) of methods by their paths; the four kinds of call — unary, the server's
side streaming, the client's, both — with the streams as [async channels](../../async/channel/README.md) of messages;
deadlines sent as `grpc-timeout`, [metadata](metadata/README.md) both ways, gzip, the status in the trailer, the
[health](health_status.md) and reflection services, and gRPC-Web (`application/grpc-web`, `+proto` and `-text`) on
the same paths. The messages are the program's types described for [encoding::protobuf](../../encoding/protobuf/README.md),
which `tools/sgcl_protoc.py --grpc` writes from `.proto` files with a client and the handlers of every service.

The idea it rests on is that a call is a task and its streams are channels. A unary call is a request in and an
`expected` out, `call` on a thread, `co_await async_call` in a task; a streaming call is a
[client_call](client_call/README.md) whose `requests()` the program sends on and closes and whose `responses()` it
receives from, the end given by `finish()`. On the server a handler takes a [context](context/README.md) and the
request, or channels of them, and returns its response or its status; the context's stop token is the call's deadline,
its cancellation by the client and the server's close, which every wait of the library takes.

Errors are values of the module's own type, [error](error/README.md): one of gRPC's [codes](code.md), its text and
its details. A transport that fails is `unavailable`, a deadline that passes `deadline_exceeded` on both sides, a
stop `cancelled`, a message over the limit `resource_exhausted`; a handler's exception ends its call `internal`, "internal
error", told to the server's `on_error`, and the server goes on. The serving functions report the network's errors as the HTTP server does, in an
[io::error](../../io/error/README.md).

## The rules

1. A [channel](channel/README.md), a [server](server/README.md), a [client_call](client_call/README.md) and a
   [context](context/README.md) are handles of one word: a copy is the same object, and one passed into a task keeps
   it. An empty [channel](channel/README.md), [client_call](client_call/README.md) or [context](context/README.md)
   (default-constructed) throws `std::logic_error` from every operation but `operator bool` (and a channel's `==`).
   [metadata](metadata/README.md), [error](error/README.md) and [call_options](call_options.md) are values.
2. A message type is a struct with `describe(field_list&)` giving the numbers of its fields, or
   `vector<byte>` for a message as it is (a proxy); `Req` and `Resp` are named at the call:
   `ch.call<hello, reply>("/demo.Greeter/Hello", h)`. The generated stubs name them for the program.
3. A streaming call's channels hold a few messages; a send waits when the other side and HTTP/2's flow control
   have no room. `finish()` drops the responses nobody reads, so that the end never waits for a reader.
4. A server gives itself as an [http::handler](../http/handler/README.md) ([handler](server/handler.md)): mounted in
   an [http::server](../http/server/README.md) (as its `not_found`, or on `POST /pkg.Service/` routes), its calls
   share the port and the middleware with REST; that server's `max_body_bytes` then bounds a call's whole stream,
   where [serve](server/serve.md) sets none.
5. gRPC-Web carries unary calls and the server's streaming, as the protocol does; a channel with `web` refuses the
   client's streaming with `unimplemented`.

## Functions

| Function | Header | Description |
|---|---|---|
| [check_health, async_check_health](check_health.md) | `health.h` | the serving status of a service, through the health service (Check) |
| [to_string](to_string.md) | `error.h` | the name of a code as gRPC writes it: `NOT_FOUND` |
| [watch_health](watch_health.md) | `health.h` | the serving status of a service as it changes (Watch), on a channel |

## Classes

| Class | Header | Description |
|---|---|---|
| [call_options](call_options.md) | `channel.h` | the timeout, the stop, the metadata and the compression of one call |
| [channel](channel/README.md) | `channel.h` | a client's way to one server, Go's `ClientConn`: the four kinds of call |
| [channel::options](channel-options.md) | `channel.h` | the TLS, the default timeout and metadata, the credentials, the limits and gRPC-Web of a channel |
| [client_call](client_call/README.md) | `channel.h` | a streaming call in progress: its requests and responses as channels, its end |
| [context](context/README.md) | `server.h` | what a handler gets with its call: the metadata, the deadline as a stop token, the peer |
| [error](error/README.md) | `error.h` | what a call that did not end well ends with: the code, the text, the details |
| [metadata](metadata/README.md) | `metadata.h` | the fields of a call's head and trailer, keys and values as gRPC has them |
| [server](server/README.md) | `server.h` | a gRPC server, Go's `grpc.Server`: methods and their handlers, health, reflection, gRPC-Web |
| [server::options](server-options.md) | `server.h` | the limits, the health and reflection services and gRPC-Web of a server |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [code](code.md) | `error.h` | the codes a call ends with, gRPC's status codes |
| [health_status](health_status.md) | `health.h` | the serving status of the health service |

## See also

- [encoding::protobuf](../../encoding/protobuf/README.md): the messages
- [net::http](../http/README.md): the HTTP/2 under it, and the server a gRPC server mounts in
- [simulated_network](../simulated_network/README.md): deadlines, cancellations and partitions of calls tested without waiting
- [The module](../README.md)
