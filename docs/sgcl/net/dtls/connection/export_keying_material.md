[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::export_keying_material

```cpp
expected<crypto::secret_bytes, io::error> export_keying_material(string_view label,
                                                                 span<const byte> context,
                                                                 size_t length) const;
```

Keying material derived from the session's secrets (RFC 5705; RFC 8446 §7.5 with DTLS 1.3's labels): both sides of
one association get the same bytes for the same label and context, and nobody else does. DTLS-SRTP's keys are
`export_keying_material("EXTRACTOR-dtls_srtp", {}, 2 * (key + salt))` (RFC 5764 §4.2), 60 bytes for profile 1.

The material is a key, so it is handed out as a secret, a
[crypto::secret_bytes](../../../crypto/secret_bytes/README.md): up to 64 bytes in the result itself, past them in a
block of plain memory, zeroed when it goes and never in managed memory. Its bytes are read through `as_span()`; the
example sends the server's to the client only to show that both ends have the same.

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
| `label` | the exporter's label, registered for its use (`"EXTRACTOR-dtls_srtp"`): at most 249 bytes, no NUL |
| `context` | the context, at most 65535 bytes; an empty one is none |
| `length` | the bytes wanted, from 1 to 255 times the length of the suite's hash: 8160 under SHA-256, 12240 under SHA-384 |

## Return value

The bytes, a `crypto::secret_bytes`, or the [io::error](../../../io/error/README.md): `EINVAL` for a label, a length
or a context outside the rule above; `io::errc::closed` once the association's work has ended — [close](close.md), a
failure, the end of its task — when its exporter's secret is zeroed ([connection](README.md#rules)).

## Complexity

Under DTLS 1.3 linear in `length` plus the context's length: the context is hashed once. Under DTLS 1.2 the PRF
hashes the label, both randoms and the context again for every block of its hash, so the cost is the number of
blocks in `length` times the context's length.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

#include <algorithm>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();

    async::go([](net::dtls::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        auto k = c->export_keying_material("EXTRACTOR-dtls_srtp", {}, 60);
        // a copy of the secret, sent only for the comparison below
        const vector<byte> shown(k->as_span().begin(), k->as_span().end());
        co_await c->async_send(shown);
    }(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    net::dtls::connection c = net::dtls::connect(l.local_endpoint().to_string(), cfg).value();
    vector<byte> server_keys(60);
    c.receive(server_keys);
    auto most = c.export_keying_material("EXTRACTOR-dtls_srtp", {}, 65535);
    println("{}", most.error().code() == std::errc::invalid_argument);
    auto keys = c.export_keying_material("EXTRACTOR-dtls_srtp", {}, 60).value();
    println("{} {}", keys.size(), std::ranges::equal(keys.as_span(), server_keys));
    if (auto done = c.close(); !done) println("{}", done.error().message());
    auto late = c.export_keying_material("EXTRACTOR-dtls_srtp", {}, 60);
    println("{}", late.error().code() == io::errc::closed);
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
60 true
true
```

## See also

- [srtp_profile](srtp_profile.md)
- [tls::export_keying_material](../../tls/export_keying_material.md): the same over TLS
- [connection](README.md)
