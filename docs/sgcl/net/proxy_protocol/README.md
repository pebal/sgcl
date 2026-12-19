[sgcl](../../README.md) › [net](../README.md) › proxy_protocol

# sgcl::net::proxy_protocol

```cpp
#include <sgcl/net/proxy_protocol.h>   // namespace sgcl::net::proxy_protocol
```

HAProxy's PROXY protocol, versions 1 and 2: what a load balancer in front of a server writes at the start of each
connection it passes on — the address of the client and the address the client connected to — so that the server
sees the client rather than the balancer. Version 1 is a line of text (`PROXY TCP4 203.0.113.7 192.0.2.1 51000
443\r\n`), version 2 a binary block that can carry more: the protocol the client agreed on by ALPN, the host name it
asked for, the balancer's id of the connection, its TLS (the TLVs).

Both sides are here. A [listener](listen.md) over a TCP or unix listener reads the header of each connection before
it hands the connection out, and the connection's `remote_endpoint()` and `local_endpoint()` are then the header's
addresses, so an HTTP server, an access log or a rate limit over it sees the client. [connect](connect.md) is the
balancer's side: a TCP connection whose first bytes are a [header](header/README.md). Go's standard library has no
PROXY protocol.

## The rules

1. A header is read only from a trusted source ([options](options.md)); a connection from any other is handed out as
   it came, its bytes untouched. A connection from no IP address (a unix socket) is trusted: its file's permissions
   decide who connects. With no trusted networks every source is trusted, so only the balancers may reach the port;
   a header not required then is refused by [listen](listen.md): every client could name its own address (over a
   unix socket it is taken).
2. A header that is broken, late (`header_timeout`), or missing when it is required closes the connection, which is
   never handed out; the listener goes on.
3. Nothing past the header is read: the connection's first bytes are the client's.
4. A LOCAL header (v2), an UNKNOWN line (v1), or a v2 block of no IP family leaves the socket's addresses.
5. TLS goes over the listener ([tls::listen](../tls/listen.md) takes a listener): the header first, then the
   handshake.

## Functions

| Function | Header | Description |
|---|---|---|
| [connect, async_connect](connect.md) | `proxy_protocol.h` | a TCP connection whose first bytes are the header |
| [header_of](header_of.md) | `proxy_protocol.h` | the header a connection came with |
| [listen, async_listen](listen.md) | `proxy_protocol.h` | a listener that reads each connection's header |

## Classes

| Class | Header | Description |
|---|---|---|
| [header](header/README.md) | `proxy_protocol.h` | what the balancer says of a connection: the addresses, the TLVs |
| [options](options.md) | `proxy_protocol.h` | the trusted sources, whether a header is required, its timeout, the connections pending at most |
| [tlv](tlv/README.md) | `proxy_protocol.h` | a type and its bytes, of v2's block |
| [tlv_type](tlv_type.md) | `proxy_protocol.h` | the TLV types the specification names |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [command](command.md) | `proxy_protocol.h` | LOCAL or PROXY |
| [version](version.md) | `proxy_protocol.h` | the text line or the binary block |

## See also

- [listener](../listener/README.md)
- [connection](../connection/README.md)
- [tls::listen](../tls/listen.md)
- The PROXY protocol, versions 1 and 2 (HAProxy, 2020); `tests/net/proxy_protocol.cpp` (curl's
  `--haproxy-protocol` as a client)
