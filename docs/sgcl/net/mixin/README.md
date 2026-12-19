[sgcl](../../README.md) › [net](../README.md) › mixin

# sgcl::net::mixin

```cpp
#include <sgcl/net/mixin/datagram_socket.h>   // namespace sgcl::net::mixin; or <sgcl/net.h>
#include <sgcl/net/mixin/field_map.h>         // namespace sgcl::net::mixin; or <sgcl/net.h>
#include <sgcl/net/mixin/jsonrpc_caller.h>    // namespace sgcl::net::mixin; or <sgcl/net/jsonrpc.h>
#include <sgcl/net/mixin/message_body.h>      // namespace sgcl::net::mixin; or <sgcl/net/http.h>, <sgcl/net/s3.h>
#include <sgcl/net/mixin/server.h>            // namespace sgcl::net::mixin; or <sgcl/net.h>
```

The classes of net that do the same thing under different protocols form families
([the families of net](../family/README.md)): the servers, the sockets of datagrams, the messages with a body, the
fields of a message, the callers of a JSON-RPC service, and four whose members share only the shape of a call. A
**mixin** of net is a **provider**: a base class a member names itself as the argument of
(`class server : public net::mixin::server<server>`), which carries what the members of its family share, once — the
forms for a thread of a server's `async_` operations, the one deadline of both directions of a socket, the body of a
message whole on a thread, `empty()` over a map's `size()`, the form for a thread of a JSON-RPC notification. It is
the pattern of the [mixins of core](../../core/mixin/README.md) and of [io](../../io/mixin/README.md): a flat CRTP
base, no virtual method, no state, its default constructor public and its copy constructor and assignment protected
so that nothing takes it by value.

A provider declares nothing: the class lists its families in its own line,
`using families = sgcl::families<net::family::server>;`, and that line, with the contract, is what a function asks
for ([req::declares](../../core/req/declares.md)). The families whose members share the shape of a call and not a
body — [transport](../family/transport.md), [listener](../family/listener.md),
[event_stream_reader](../family/event_stream_reader.md) and [imap_backend](../family/imap_backend.md) — have no
provider: membership is the line alone. The streams of net are io's: a [connection](../connection/README.md) derives
io's [reader](../../io/mixin/reader/README.md) and [writer](../../io/mixin/writer/README.md), an
[sftp::file](../sftp/file/README.md) what an [io::file](../../io/file/README.md) derives; net has no provider of
streams of its own.

## The rules

- A provider is a base of the class it names, `D`, and calls `D`'s members by name: its `async_serve` for `serve`,
  its `set_read_deadline` and `set_write_deadline` for `set_deadline`, its `size()` for `empty()`. A member of a
  provider exists where `D` has what it calls (a condition on the method), so a server without `async_serve_tls` has
  no `serve_tls`.
- The forms for a thread that a provider carries (`serve`, `shutdown`, `bytes`, `text`, `notify`) are the `async_`
  form waited for: the work runs on the scheduler and the calling thread waits for it. They are for a thread of the
  program's (main's, as Go's `ListenAndServe` is), never for a worker, which would wait for itself. Their result is
  the `async_` form's, computed at the call: `bytes()` of an [s3::object](../s3/object/README.md) gives its
  `s3::error`, of an [http::response](../http/response/README.md) an `io::error`.
- A class whose own form is better hides the provider's with a member of the same name, as C++ hides a base's name:
  a server whose serve takes a default address (`dns::name_server`'s `":53"`, `ntp::server`'s `":123"`,
  `snmp::agent`'s `":161"`) declares its own `serve`, and brings the provider's other forms back with a
  using-declaration where it has them.
- A provider has no state and nothing virtual: an empty base, which changes no size and no layout.
- The library writes the bases one per line, in alphabetical order of the provider's name.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [datagram_socket](datagram_socket/README.md) | `sgcl/net/mixin/datagram_socket.h` | a socket of whole messages: `set_deadline` of both directions; `udp::socket`, `dtls::connection`; the provider of [family::datagram_socket](../family/datagram_socket.md) |
| [field_map](field_map/README.md) | `sgcl/net/mixin/field_map.h` | the fields of a message, a name to its values: `empty()`; `http::headers`, `grpc::metadata`, `query_params`; the provider of [family::field_map](../family/field_map.md) |
| [jsonrpc_caller](jsonrpc_caller/README.md) | `sgcl/net/mixin/jsonrpc_caller.h` | a caller of a JSON-RPC service: `notify` for a thread; `jsonrpc::client`, `jsonrpc::peer`; the provider of [family::jsonrpc_caller](../family/jsonrpc_caller.md) |
| [message_body](message_body/README.md) | `sgcl/net/mixin/message_body.h` | a message received with a body: `bytes()`, `text()`; `http::request`, `http::response`, `s3::object`; the provider of [family::message_body](../family/message_body.md) |
| [server](server/README.md) | `sgcl/net/mixin/server.h` | a server of a protocol: `serve`, `serve_tls`, `shutdown` for a thread; the eleven servers; the provider of [family::server](../family/server.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [dns::name_server](../dns-name_server/README.md) | server | `serve(listener)`, `serve_tls`, `shutdown`; its own `serve` of an address, `":53"` by default |
| [dtls::connection](../dtls/connection/README.md) | datagram_socket | `set_deadline` |
| [grpc::metadata](../grpc/metadata/README.md) | field_map | `empty()` |
| [grpc::server](../grpc/server/README.md) | server | `serve` of an address and of a listener, `serve_tls`, `shutdown` |
| [http::headers](../http/headers/README.md) | field_map | `empty()` |
| [http::request](../http/request/README.md) | message_body | `bytes()`, `text()` |
| [http::response](../http/response/README.md) | message_body | `bytes()`, `text()` |
| [http::server](../http/server/README.md) | server | `serve` of an address and of a listener, `serve_tls`, `shutdown` |
| [imap::server](../imap/server/README.md) | server | `serve` of an address and of a listener, `serve_tls`, `shutdown` |
| [jsonrpc::client](../jsonrpc/client/README.md) | jsonrpc_caller | `notify` |
| [jsonrpc::peer](../jsonrpc/peer/README.md) | jsonrpc_caller | `notify` |
| [mqtt::broker](../mqtt/broker/README.md) | server | `serve` of an address and of a listener, `serve_tls`, `shutdown` |
| [ntp::server](../ntp/server/README.md) | server | nothing: its own `serve`, `":123"` by default, and no `shutdown` (`close` ends it) |
| [pop3::server](../pop3/server/README.md) | server | `serve` of an address and of a listener, `serve_tls`, `shutdown` |
| [query_params](../query_params/README.md) | field_map | `empty()` |
| [s3::object](../s3/object/README.md) | message_body | `bytes()`, `text()` |
| [smtp::server](../smtp/server/README.md) | server | `serve` of an address and of a listener, `serve_tls`, `shutdown` |
| [snmp::agent](../snmp/agent/README.md) | server | nothing: its own `serve`, `":161"` by default, and no `shutdown` (`close` ends it) |
| [socks5::server](../socks5-server/README.md) | server | `serve` of an address and of a listener, `shutdown` |
| [ssh::server](../ssh/server/README.md) | server | `serve` of an address and of a listener, `shutdown` |
| [udp::socket](../udp-socket/README.md) | datagram_socket | `set_deadline` |

## See also

- [the families of net](../family/README.md): the contracts, and what each class declares
- [the mixins of io](../../io/mixin/README.md): the streams of net, a connection among them
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers
- [net](../README.md)
- `tests/net/families.cpp`: every member, the families both ways, the forms present and absent
