[sgcl](../../README.md) › [net](../README.md) › dtls

# sgcl::net::dtls

```cpp
#include <sgcl/net/dtls.h>   // namespace sgcl::net::dtls
```

Datagram TLS: DTLS 1.2 (RFC 6347) and DTLS 1.3 (RFC 9147), the client and the server, over UDP. A
[connection](connection/README.md) carries whole messages with their boundaries kept, each in one protected
record; what the network loses or reorders stays lost or reordered, as UDP's datagrams do — DTLS protects them, it
does not make a stream of them. It is TLS for what cannot wait for a lost byte to come again: WebRTC's data and its
SRTP keys (`use_srtp`, RFC 5764), CoAP, VPNs, game state, telemetry. Go's standard library has none (`crypto/tls`
is TLS over streams alone); pion/dtls is Go's, OpenSSL's `DTLS_method` C's.

DTLS shares with [tls](../tls/README.md) everything that is not about datagrams: a [tls::config](../tls/config.md)
gives the versions (`version::tls12` is DTLS 1.2 and `version::tls13` DTLS 1.3, both by default), the cipher suites,
the groups, the identities and the roots, ALPN, client certificates, the session cache, the key log and DANE; the
handshake is the module's TLS machines in their DTLS mode, so a certificate, a group or a suite works the same over
both. [options](options.md) holds what is about datagrams: the MTU, the retransmission's first wait, the
handshake's time, the SRTP profiles.

## The rules

1. A client is [connect](connect.md) to `"host:port"` (a UDP socket of its own, connected to the server) or
   [client](client.md) over a connected UDP socket of the program's; a server is [listen](listen.md), one UDP
   socket whose peers each get an association of their own, given by [listener::accept](listener/accept.md) once
   its handshake is done.
2. Every call that waits has two forms ([the rules of net](../README.md#the-rules), 2): `c.receive(b)` on a thread,
   `co_await c.async_receive(b)` in a task.
3. A message is sent as one record and must fit one datagram:
   [max_message_size](connection/max_message_size.md) is the MTU less the record's overhead, and a longer message is
   `EMSGSIZE`. A message received into a shorter buffer is cut to it. An empty message is a message, of size 0.
4. The end of a connection is the peer's `close_notify`: a receive after the messages before it is
   `io::errc::closed`. A record that does not open, a replay and a record of an old epoch are dropped without a word
   (RFC 6347 §4.1.2.7, RFC 9147 §4.5.2): a forged datagram cannot end an association.
5. The handles, [connection](connection/README.md) and [listener](listener/README.md), are one word, a `tracked_ptr`
   to the association or the listener: copies are the same one.
6. No connection id (RFC 9146, RFC 9147 §9) in this version: `options::connection_id` is reserved, so a peer whose
   address changes (a NAT's rebinding) needs a new handshake.
7. A listener bounds its handshakes in progress by its [tls::config](../tls/config.md)'s `max_handshakes` and
   `max_handshakes_per_address` (1000 and 100 by default, zero no limit), as [tls::listen](../tls/listen.md) does. A
   peer counts only once its hello's cookie has proved its address; a hello past either bound is dropped unanswered
   before the server's flight is made, and its client sends it again ([listen](listen.md#how-it-works)). A replay of
   a hello whose handshake has ended is dropped there too, the association untouched. A hello whose cookie does not
   check (another peer's, in DTLS 1.2 another hello's, or older than 60 s) is answered statelessly: a fresh cookie in DTLS 1.2, a fatal
   `illegal_parameter` alert in DTLS 1.3, which ends its client's call. A handshake held after the server's flight
   costs about 60 to 68 KB of the process, about 36 KB of it managed memory.

## Functions

| Function | Header | Description |
|---|---|---|
| [client, async_client](client.md) | `dtls.h` | the client's handshake over a connected UDP socket of the program's |
| [connect, async_connect](connect.md) | `dtls.h` | the client's handshake with `"host:port"` over a UDP socket of its own |
| [listen, async_listen](listen.md) | `dtls.h` | a server on a UDP address or socket: stateless cookies, an association per peer |

## Classes

| Class | Header | Description |
|---|---|---|
| [connection](connection/README.md) | `dtls.h` | a DTLS association: whole messages to and from one peer, protected |
| [listener](listener/README.md) | `dtls.h` | the server's side: one UDP socket, the associations whose handshake is done |
| [options](options.md) | `dtls.h` | what is about datagrams: the MTU, the retransmission's wait, the handshake's time, SRTP |

## See also

- [tls](../tls/README.md): the config, the identities, the state, over streams
- [udp](../udp/README.md): the sockets under it
- [crypto](../../crypto/README.md): the ciphers and signatures
- RFC 6347, RFC 9147, RFC 5764; `tests/net/dtls/` (OpenSSL's `s_client` and `s_server -dtls1_2` both ways, loss,
  duplication and reordering, the reassembly's bounds)
- [net](../README.md)
