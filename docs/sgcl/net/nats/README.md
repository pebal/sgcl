[sgcl](../../README.md) › [net](../README.md) › nats

# sgcl::net::nats

```cpp
#include <sgcl/net/nats.h>   // namespace sgcl::net::nats
```

A client of NATS: what Go has in `nats.go`. A [client](client/README.md) connects to a server, publishes
[messages](message/README.md) to subjects, [subscribes](client/subscribe.md) to them — "*" a token, ">" the rest, a
queue group sharing the messages among its members — and makes [requests](client/request.md) whose replies come to
an inbox of its own. Headers (NATS/1.0), user and password, a token, an nkey with its JWT, TLS.

Publications are buffered and written together by the client's writer, as NATS's clients do: a stream of them
costs an append each; [flush](client/flush.md) waits until the server has read everything before it. A request, a
reply and a subscription go out at once.

## The rules

1. A URL names the server: `nats://host[:4222]`, `nats://user:password@host`, `nats://token@host`, `tls://host`
   (TLS), or `host:port`; a server that requires TLS gets it. An error quotes the URL without its user and password.
2. NATS's core is at most once: a publication is written and gone, a message to a subscription whose queue is
   full is dropped (counted by [dropped](subscription/dropped.md)), as the clients of other languages drop them.
3. A refusal of the server's is an error of the category `"nats"` ([errc](errc.md)) with the server's text; one
   that is not about a subscription (an authorization, a payload past the limit) ends the connection.
4. Every call that waits has two forms, `request()` on a thread and `co_await async_request()` in a task.
5. A [client](client/README.md) is a handle of one word, a [subscription](subscription/README.md) one of two (its
   state and its client's): a copy is the same object. An empty one (default-constructed) throws `std::logic_error`
   from every operation but `operator bool` and `==`. A [message](message/README.md) holds strings and its data, a
   `slice<const byte>` with the object the bytes lie in.
6. A payload is bytes, in four forms: an object of the [bytes](../../core/family/bytes.md) family (a `string`, a
   `vector<byte>`, a slice, a class of the program) kept with its owner, no copy; a `span<const byte>` or a
   `string_view` (a literal, a `std::string`) copied once, into a byte buffer of its size class (at most about 1.55
   times the bytes below 32 752 bytes, twice up to 128 KiB), where a message is made; `nullptr` refused at compile time.
   [publish](client/publish.md) and [respond](client/respond.md) on a thread make the PUB of the caller's bytes
   during the call and copy nothing else; their `async_` forms, and [request](client/request.md), make the message at
   the call, so a task's arguments may be temporaries. A received message's data is a string of its own: its
   [text](message/text.md) is that string.
7. Verified against the module's own test server (`tests/net/nats/server.h`) and the protocol's documentation: no
   nats-server is installed where it was written. JetStream is not part of the module.

## Functions

| Function | Header | Description |
|---|---|---|
| [category](category.md) | `error.h` | the error category of `errc`, named `"nats"` |
| [make_error_code](make_error_code.md) | `error.h` | an `errc` as an `error_code` |

## Classes

| Class | Header | Description |
|---|---|---|
| [client](client/README.md) | `client.h` | a connection to a server: publish, subscribe, request |
| [client::options](client-options.md) | `client.h` | the credentials, TLS, PINGs, the timeout, the queue of messages |
| [message](message/README.md) | `types.h` | a message: subject, reply subject, data, headers |
| [subscription](subscription/README.md) | `client.h` | a subscription's messages |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [errc](errc.md) | `error.h` | the failures of NATS |

## See also

- [amqp](../amqp/README.md), [mqtt](../mqtt/README.md): the other brokers' clients
- [Benchmarks](../benchmarks.md)
- docs.nats.io, "Client Protocol"; `tests/net/nats/`
