[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md)

# sgcl::net::dtls::connection

```cpp
#include <sgcl/net/dtls.h>

namespace sgcl::net::dtls {
    class connection
    : public mixin::datagram_socket<connection> {
    public:
        using families = sgcl::families<net::family::datagram_socket>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dtls::connection` is a DTLS association: protected messages to and from one peer, a client's made by
[connect](../connect.md) or [client](../client.md), a server's given by [listener::accept](../listener/accept.md).
Unlike a [net::connection](../../connection/README.md) it is not a stream: [send](send.md) sends one message as one
record of one datagram, [receive](receive.md) gives one message whole, and what the network loses stays lost — an
application that needs it again asks again, as over UDP. The handshake, the flights sent again and the keys are the
association's own business; the application sees messages.

## Rules

- A handle of one word, a `tracked_ptr` to the association: copies are the same association. A connection made by the
  default constructor holds none (`!c`), nor does a copy of one: `operator bool` and `==` work on it, the assignment
  gives it an association, and every other operation throws `std::logic_error` at the call, an async form before its
  task is made.
- One message per call, at most [max_message_size](max_message_size.md) bytes: the MTU less the record's overhead.
- A forged, damaged, replayed or stale record is dropped without a word; nothing the network does ends the
  association but its silence. The peer's `close_notify` ends it: [receive](receive.md) gives the messages before
  it, then `io::errc::closed`.
- [close](close.md) sends `close_notify`; a client's closes its socket, a server's leaves its listener.
- The association's tasks keep it alive while it runs: a handle dropped without [close](close.md) does not end it.
- Its secrets are zeroed when its work ends, not when the collector takes it. [close](close.md) and the end of its
  task — closed, failed, timed out, replaced by a new handshake from the peer's address, not accepted — zero the keys
  of every epoch, the exporter's secret, the secret of resumption and what the handshake still held; a failure (this
  side's alert or the peer's) zeroes them at once. The peer's `close_notify` zeroes the epochs it read and the secret
  of resumption, and a datagram after it is dropped. After the end
  [export_keying_material](export_keying_material.md) is `io::errc::closed`.
- A connection takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)),
  `atomic<net::dtls::connection>`, compared by identity.

## How it works

Every operation reaches the association through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds one never makes: measured on an echo of DTLS 1.3 messages, the operations are no
slower for the test.

Each association has an engine that runs the module's TLS 1.2 and 1.3 machines in their DTLS mode, and two tasks:
one reads the datagrams (a server's association gets its own from the listener's task, through an inbox of 64
datagrams) and one runs the engine, putting each message it opens on a queue of 256 for [receive](receive.md); past
either bound a datagram or a message is dropped, as the network drops one. A record is opened into a block of
16.6 KiB that belongs to the thread and is wiped after each record: a received record allocates the message kept for
the application, nothing else.

The handshake's messages are cut into fragments of the MTU, each in a record of its own, and put back together by
their sequence numbers: at most 16 messages ahead of the next, 64 pieces a message, 512 KiB in all, the memory the
bytes that came (no buffer of a message's declared length); each fragment is written once into the run of bytes it
extends, and a gap that joins two runs copies the shorter into the longer, so fragments in either order cost linear
time and no byte is copied more than log2 of the message's length times in any order. A flight not answered is sent
again after `options::retransmit` (1 s), the wait doubling to 60 s, ten times at most; DTLS 1.3 acknowledges the
client's last flight and every message after the handshake (ACK, RFC 9147 §7), and a retransmission sends only the
fragments not acknowledged. The records waiting for an ACK are kept in order and once each, a copy of one listed
adding nothing, and at most 2 × (`options::mtu` / 16) of them: 150 at the default MTU of 1200, 2400 bytes. A
record added to a full list cuts the list to its newest half, as an ACK names the newest
first, and one older than every record of a full list is not listed. A client that sends its hello again, after a
HelloVerifyRequest or a HelloRetryRequest, drops the handshake messages buffered ahead: no answer to that hello can
have come yet, so they are another handshake's. The messages buffered ahead, the flight kept for its retransmission
and the lists of records sent and to acknowledge are plain memory the collector's trigger counts, given back when the
association ends, whatever ends it ([close](close.md), an alert, `handshake_timeout`, the retransmissions given up),
not left to the sweep; a client's copy of the server's OCSP response is given back once its handshake is done. At the
same end the association gives back the keys of its epochs, zeroed first, and what its handshake kept of the
configuration (the identities' chains, the ECH keys and configs): only the handshake's results stay, which the
connection reads for its life (the peer's chain, the version, the suite).

Records under keys have a replay window of 64 per epoch, moved once a record opens; records in the clear (epoch 0)
have none: their numbers prove nothing, their messages are told apart by their sequence numbers and a
ChangeCipherSpec by the machine's state, a fragment in the clear that adds no bytes changes nothing, and one that
contradicts a message in the clear begins it again. Handshake messages are taken in the clear only where the version
sends them (DTLS 1.3 the hellos before the handshake keys, DTLS 1.2 up to the peer's ChangeCipherSpec), and once the
peer writes protected nothing in the clear is read but a copy of the client's hello at a server still in its
handshake, which is answered with the server's flight and taken for nothing else (RFC 9147 §5.8.1); an alert in the clear counts only before that. DTLS 1.3 encrypts
the record numbers (RFC 9147 §4.2.3). A KeyUpdate changes the sending keys only when an ACK names its own record,
data flowing under the old keys meanwhile, and the peer's old keys are kept until its new ones open a record; a
peer's KeyUpdate sent before its previous one was acknowledged fails the association (`unexpected_message`).

The overhead of a record: DTLS 1.3 22 bytes (a header of 5, the inner type, a tag of 16); DTLS 1.2 37 with AES-GCM
(a header of 13, an explicit nonce of 8, a tag of 16) and 29 with ChaCha20-Poly1305. A message is at most 16384
bytes whatever the MTU.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](connection.md) | none, or a copy that is the same association |
| `operator=` | the handle of another association |
| [receive, async_receive](receive.md) | the next message |
| [send, async_send](send.md) | one message as one record |
| [max_message_size](max_message_size.md) | the longest message a record of one datagram carries |
| [close](close.md) | `close_notify` sent, the association ended |
| [is_closed](is_closed.md) | whether it was closed here |
| [local_endpoint](local_endpoint.md) | this side's address and port |
| [remote_endpoint](remote_endpoint.md) | the peer's address and port |
| [set_read_deadline](set_read_deadline.md) | the deadline of receive |
| [set_write_deadline](set_write_deadline.md) | the deadline of send |
| [read_deadline](read_deadline.md) | the deadline of receive |
| [write_deadline](write_deadline.md) | the deadline of send |
| [state](state.md) | what the handshake settled: the version, the suite, the group, the peer's chain, ALPN |
| [srtp_profile](srtp_profile.md) | the `use_srtp` profile chosen |
| [export_keying_material](export_keying_material.md) | keys derived from the session (RFC 5705): DTLS-SRTP's |
| [operator bool](operator_bool.md) | whether it is an association |
| [operator==](operator_cmp.md) | whether two handles are the same association |

#### From net::mixin::datagram_socket

[mixin::datagram_socket](../../mixin/datagram_socket/README.md), over [set_read_deadline](set_read_deadline.md) and
[set_write_deadline](set_write_deadline.md).

| Function | Description |
|---|---|
| [set_deadline](../../mixin/datagram_socket/set_deadline.md) | sets the deadline of both directions |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> echo(net::dtls::listener l) {
    for (;;) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        vector<byte> room(2048);
        while (auto n = co_await c->async_receive(room)) {
            co_await c->async_send(room.as_slice(0, *n));
        }
    }
}

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();
    async::go(echo(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    net::dtls::connection c = net::dtls::connect(l.local_endpoint().to_string(), cfg).value();
    for (string m : {"one", "", "three"}) {
        c.send(m.as_span());
        vector<byte> room(2048);
        size_t n = c.receive(room).value();
        println("{} [{}]", n, string(room.as_slice(0, n)));
    }
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
3 [one]
0 []
5 [three]
```

## See also

- [family::datagram_socket](../../family/datagram_socket.md): the family it declares
- [listener](../listener/README.md): the server's side
- [net::connection](../../connection/README.md): a stream, over TCP or TLS
- [udp::socket](../../udp-socket/README.md): datagrams without protection
- [sgcl::net::dtls](../README.md)
