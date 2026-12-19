[sgcl](../../README.md) › [net](../README.md) › [tls](README.md)

# sgcl::net::tls::export_keying_material

```cpp
#include <sgcl/net/tls.h>

namespace sgcl::net::tls {
    expected<crypto::secret_bytes, io::error> export_keying_material(const net::connection& c,
                                                                     string_view label,
                                                                     span<const byte> context,
                                                                     size_t length);
}
```

Keying material of a TLS connection, the same bytes at both ends and known to no one else: TLS 1.3's exporter (RFC
8446 §7.5), HKDF-Expand-Label of the exporter secret for the label and the hash of the context; TLS 1.2's, both sides,
RFC 5705's PRF of the master secret over both randoms and the context with its length before it (an empty context
is none: the randoms alone, as Go's nil context and OpenSSL's without one). Go's
`ConnectionState.ExportKeyingMaterial`. What a protocol above binds itself to the connection with: SCRAM's
tls-exporter ([sasl::channel_binding_data](../sasl/channel_binding_data.md)), token binding, a key of its own.

The material is a key of the protocol above, so it is handed out as a secret, a
[crypto::secret_bytes](../../crypto/secret_bytes/README.md): up to 64 bytes in the result itself, past them in a block
of plain memory, zeroed when it goes and never in managed memory. Its bytes are read through `as_span()`.

One rule holds for the exporters of TLS and DTLS alike, in either version. The label has at most 249 bytes,
HkdfLabel's 255 less the six of `"tls13 "` or `"dtls13"`, and no NUL: RFC 5705's ASCII string without its
terminator, so a label holding a NUL is refused, never cut at it. The length is from 1 to 255 times the length of
the negotiated suite's hash, the limit of HKDF-Expand (RFC 5869 §2.3): 8160 bytes under a suite of SHA-256, 12240
under one of SHA-384, the same in 1.2, whose PRF has no limit of its own; a length of 0 is refused. The context has at
most 65535 bytes, the 16-bit length RFC 5705 gives it. Anything else is refused with `EINVAL` before anything is
derived, and the connection stays as it was: its reads, its writes and its exports go on.

## How it works

The rule is checked twice, on the lengths and the label's characters alone, never on a byte of a secret: first
against the longest hash a suite has (SHA-384) before the result is allocated, so a length no suite can give never
reaches the allocator; then, where the exporter's secret is read, against the negotiated suite's hash, before
anything is derived. A refusal changes nothing of the connection.

## Parameters

| Parameter | Description |
|---|---|
| `c` | a TLS connection whose handshake is done |
| `label` | the exporter's label (`"EXPORTER-Channel-Binding"`): at most 249 bytes, no NUL |
| `context` | the context, at most 65535 bytes; an empty one is none |
| `length` | the bytes wanted, from 1 to 255 times the length of the suite's hash: 8160 under SHA-256, 12240 under SHA-384 |

## Return value

The bytes, a `crypto::secret_bytes`. Or `EINVAL` for a connection without TLS (an empty handle included), and for a
label, a length or a context outside the rule above; `io::errc::closed` once the connection's work has ended —
`close()` or `async_close()`, or a failure in either direction — when its exporter's secret is zeroed
([rule 20](README.md#the-rules)). The peer's `close_notify` and `close_write()` do not end it: the bytes come until
then. An export in progress at that moment finishes first.

## Complexity

Under TLS 1.3 linear in `length` plus the context's length: the context is hashed once, then one HKDF of `length`.
Under TLS 1.2 the PRF hashes the label, both randoms and the context again for every block of its hash, so the cost
is the number of blocks in `length` times the context's length.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener l = net::tls::listen("127.0.0.1:0", server_cfg);
    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    auto client = async::spawn(net::tls::async_connect(l.local_endpoint().to_string(), cfg));
    net::connection s = l.accept();
    net::connection c = client.wait().value();
    auto none = net::tls::export_keying_material(c, "EXPERIMENTAL my-protocol", {}, 0);
    println("{}", none.error().code() == std::errc::invalid_argument);
    auto mine = net::tls::export_keying_material(c, "EXPERIMENTAL my-protocol", {}, 16);
    auto theirs = net::tls::export_keying_material(s, "EXPERIMENTAL my-protocol", {}, 16);
    println("{} {}", mine->size(), *mine == *theirs);
    net::connection plain = net::tcp::connect(l.local_endpoint());
    println("{}", net::tls::export_keying_material(plain, "x", {}, 16).has_value());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    auto late = net::tls::export_keying_material(c, "EXPERIMENTAL my-protocol", {}, 16);
    println("{}", late.error().code() == io::errc::closed);
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
16 true
false
true
```

## See also

- [state_of](state_of.md)
- [sasl::channel_binding_data](../sasl/channel_binding_data.md)
- [net::tls](README.md)
