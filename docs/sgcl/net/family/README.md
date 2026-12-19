[sgcl](../../README.md) › [net](../README.md) › family

# sgcl::net::family

```cpp
#include <sgcl/net/family.h>   // namespace sgcl::net::family; or <sgcl/net.h>

namespace sgcl::net::family {
    struct transport;             // a type: static connect(address), listen(address) and their async_ forms
    struct listener;              // accept(), async_accept(), close(), is_closed(), local_endpoint()
    struct datagram_socket;       // send, receive and their async_ forms, the endpoints, the deadlines
    struct server;                // async_serve(address) and close()
    struct message_body;          // body(), async_bytes(), async_text(), one error type
    struct event_stream_reader;   // next(), async_next(), last_event_id(), retry()
    struct field_map;             // get, contains, set, add, erase, size, begin and end over pairs
    struct jsonrpc_caller;        // async_call, async_notify, async_batch
    struct imap_backend;          // the operations of a store of mail of a server
}
```

The families of net say which classes of the module do the same thing under different protocols: the kinds of
stream socket, the listeners, the sockets of datagrams, the servers, the messages received with a body, the
readers of server-sent events, the fields of a message, the callers of a JSON-RPC service and the stores of mail of
a server. A **family** is a declaration and a contract, never a base class
([the families of core](../../core/family/README.md)): its tag is an empty type in `sgcl::net::family`, and a class
says which families it belongs to in one line in its body:

`using families = sgcl::families<net::family::server>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. No family of net implies another.

Eight of the nine are **static**: a function over any member takes the full class,
`const req::declares<net::family::server> auto& s`, and calls the contract's and the provider's members by name,
`s.serve(address)`, `s.close()`; the class's own method is the one that runs, and nothing is made at the call. The
members are the library's classes, and no function of the library keeps "any server" or "any socket of datagrams"
past a call; a value for a static family may come later with no change to its members. One is **dynamic**:
[imap_backend](imap_backend.md), whose value [imap::backend](../imap/backend/README.md) is what an
[imap::server](../imap/server/README.md) and a [pop3::server](../pop3/server/README.md) keep their mail in — the
library's two stores or one of the program's, held past the call, asked once per command.

A **provider**, `mixin::<name><D>` ([the mixins of net](../mixin/README.md)), is where a family's shared code
lives: [mixin::server](../mixin/server/README.md) gives a server the forms of `serve`, `serve_tls` and `shutdown`
for a thread, [mixin::datagram_socket](../mixin/datagram_socket/README.md) one deadline of both directions,
[mixin::message_body](../mixin/message_body/README.md) `bytes()` and `text()`,
[mixin::field_map](../mixin/field_map/README.md) `empty()`, [mixin::jsonrpc_caller](../mixin/jsonrpc_caller/README.md)
`notify` for a thread. A class derives the providers it wants and keeps the line that declares its families; a
provider declares nothing. `transport`, `listener`, `event_stream_reader` and `imap_backend` have no provider: their
members share the shape of a call and not a body. The streams of net are io's: a
[connection](../connection/README.md) declares `io::family::reader`, `writer` and `closer`
([the families of io](../../io/family/README.md)).

## The rules

- **One line declares.** A class lists every family of net it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout, and costs nothing at run
  time.
- **The static form.** A function over any member takes the full class: `const req::declares<net::family::x> auto&`
  where it reads or calls the members, which are `const` on the handles of the library;
  `req::declares<net::family::field_map> auto&` where it changes a map of fields; the class by value in a task or
  where it keeps the object. [transport](transport.md) is a family of types, not of objects: a function over any
  transport takes it as a template parameter, `template<class T> requires req::declares<T, net::family::transport>`.
- **The value.** A function that keeps a store of mail takes [imap::backend](../imap/backend/README.md),
  `const imap::backend&` on a thread, by value in a task or a field. A member converts to it at the call — the
  library's two stores, a `tracked_ptr`, a temporary — and an lvalue of a plain store does not: a store of the
  program's is made with `make_tracked` and passed as a `tracked_ptr`.
- **A class of the program.** A class joins a family by the line and the contract's members; every function of the
  static form takes it then as it takes the library's. A type the program cannot change joins through one
  specialization of `sgcl::family_traits<T>` with its `families` line.
- **A test** checks membership with `static_assert(req::declares<T, net::family::server>)`, and its negation for a
  type outside the family: a class with the methods and no line, a class with the line and a member missing.

## Families

The tags of net, each with its page: the contract as a table, the provider, the members, and the form a function and
a test take.

| Family | Header | Description |
|---|---|---|
| [datagram_socket](datagram_socket.md) | `family.h` | a socket of whole messages, both directions and their deadlines: `udp::socket`, `dtls::connection`; the provider `mixin::datagram_socket` |
| [event_stream_reader](event_stream_reader.md) | `family.h` | a reader of server-sent events, `next`, `last_event_id`, `retry`: `http::event_reader`, `http::event_source` |
| [field_map](field_map.md) | `family.h` | the fields of a message, names to values in the order they came: `http::headers`, `grpc::metadata`, `query_params`; the provider `mixin::field_map` |
| [imap_backend](imap_backend.md) | `family.h` | a store of mail of a server: `imap::memory_backend`, `imap::maildir_backend`, a store of the program's; the value `imap::backend` |
| [jsonrpc_caller](jsonrpc_caller.md) | `family.h` | the side that calls a JSON-RPC 2.0 service: `jsonrpc::client`, `jsonrpc::peer`; the provider `mixin::jsonrpc_caller` |
| [listener](listener.md) | `family.h` | a listening endpoint, `accept` of the next connection of its kind: `net::listener`, `dtls::listener` |
| [message_body](message_body.md) | `family.h` | a message received with a body, as a stream and whole: `http::request`, `http::response`, `s3::object`; the provider `mixin::message_body` |
| [server](server.md) | `family.h` | a server of a protocol, `async_serve(address)` and `close()`: the eleven servers of the library; the provider `mixin::server` |
| [transport](transport.md) | `family.h` | a kind of stream socket, a type with static `connect` and `listen`: `tcp`, `unix_domain` |

## What each class declares

| Class | Declares |
|---|---|
| [dns::name_server](../dns-name_server/README.md), [grpc::server](../grpc/server/README.md), [http::server](../http/server/README.md), [imap::server](../imap/server/README.md), [mqtt::broker](../mqtt/broker/README.md), [ntp::server](../ntp/server/README.md), [pop3::server](../pop3/server/README.md), [smtp::server](../smtp/server/README.md), [snmp::agent](../snmp/agent/README.md), [socks5::server](../socks5-server/README.md), [ssh::server](../ssh/server/README.md) | `server` |
| [dtls::connection](../dtls/connection/README.md), [udp::socket](../udp-socket/README.md) | `datagram_socket` |
| [dtls::listener](../dtls/listener/README.md), [listener](../listener/README.md) | `listener` |
| [grpc::metadata](../grpc/metadata/README.md), [http::headers](../http/headers/README.md), [query_params](../query_params/README.md) | `field_map` |
| [http::event_reader](../http/event_reader/README.md), [http::event_source](../http/event_source/README.md) | `event_stream_reader` |
| [http::request](../http/request/README.md), [http::response](../http/response/README.md), [s3::object](../s3/object/README.md) | `message_body` |
| [imap::backend](../imap/backend/README.md), [imap::maildir_backend](../imap/maildir_backend/README.md), [imap::memory_backend](../imap/memory_backend/README.md) | `imap_backend` |
| [jsonrpc::client](../jsonrpc/client/README.md), [jsonrpc::peer](../jsonrpc/peer/README.md) | `jsonrpc_caller` |
| [tcp](../tcp/README.md), [unix_domain](../unix_domain/README.md) | `transport` |

Of io's families: [connection](../connection/README.md) declares `closer`, `reader` and `writer`;
[sftp::file](../sftp/file/README.md) `closer`, `reader`, `reader_at`, `seeker`, `writer` and `writer_at`;
[sftp::file_info](../sftp/file_info/README.md) `file_status`; [http::response_writer](../http/response_writer/README.md)
`writer`.

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of net](../mixin/README.md): the providers
- [imap::backend](../imap/backend/README.md): the value of `imap_backend`
- [the families of io](../../io/family/README.md): the streams of net
- `tests/net/families.cpp`, `tests/net/families_errors.cpp`, `tests/net/families_values.cpp`
