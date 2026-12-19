[sgcl](../../README.md) › [net](../README.md) › [tls](README.md)

# sgcl::net::tls::version

```cpp
#include <sgcl/net/tls.h>

namespace sgcl::net::tls {
    enum class version : uint16_t {
        tls12 = 0x0303,
        tls13 = 0x0304,
    };
}
```

The versions of TLS, by their numbers on the wire: Go's `tls.VersionTLS12` and `tls.VersionTLS13`. A
[config](config.md) bounds them with `min_version` and `max_version`, by default both, and the same on both sides: a
client's ClientHello offers 1.3 and 1.2 together, and a server without 1.3 answers in 1.2 (RFC 5246), as many load
balancers still do; a server takes 1.3, and 1.2 from a client without 1.3 (partner systems, appliances, Java 8,
Windows Server 2016 and 2019). `min_version = tls13` makes either side one of 1.3 alone. A [state](state.md) says
which one the handshake settled on.

TLS 1.2 is the modern part of it on both sides, the restricted profile of NIST SP 800-52r2: an ephemeral ECDHE key
exchange (X25519, X448, P-256, P-384, P-521) signed by the server's certificate, the AEAD suites alone ([cipher](cipher.md)),
the extended master secret of RFC 7627, required both ways (a peer without it is refused with `handshake_failure`),
RFC 5746's empty renegotiation_info and no renegotiation (a server answers a renegotiation with `no_renegotiation`
and ends the connection), ALPN, client certificates, resumption by tickets. A server of 1.3 that answers in 1.2 says
so in its random (RFC 8446 §4.1.3), and a client that offered 1.3 refuses such an answer with `illegal_parameter`:
something between has stripped 1.3 from the hello; a client that falls back from 1.3 (TLS_FALLBACK_SCSV) is refused
by such a server with `inappropriate_fallback`. A client with a [session_cache](session_cache/README.md) resumes 1.2
sessions by the server's ticket or session id, in the abbreviated handshake of RFC 5246 §7.3; the server resumes by
its tickets.

| Value | Description |
|---|---|
| `tls12` | TLS 1.2 (RFC 5246), for peers without 1.3, both sides; `config::min_version`'s default |
| `tls13` | TLS 1.3 (RFC 8446); `config::max_version`'s default, which a server's must be |

## Example

A default server answers a client of 1.2 alone in 1.2, with the first 1.2 suite of its list for its RSA leaf:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/rsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/rsa.key"))};
    net::listener incoming = net::tls::listen("127.0.0.1:0", server_cfg);
    string address = incoming.local_endpoint().to_string();

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.max_version = net::tls::version::tls12;  // a client of 1.2 alone
    auto c = net::tls::connect(address, cfg);
    net::connection accepted = incoming.accept();
    auto s = net::tls::state_of(accepted);
    println("{} {}", s->version == net::tls::version::tls12,
            s->cipher == net::tls::cipher::ecdhe_rsa_aes_128_gcm_sha256);
    c->write("hello\n");
    println("{}", **accepted.read_line());
    if (auto done = c->close(); !done) println("{}", done.error().message());
    if (auto done = accepted.close(); !done) println("{}", done.error().message());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true true
hello
```

A server of 1.3 alone refuses the same client, which sees the server's `protocol_version`:

```cpp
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
    server_cfg.min_version = net::tls::version::tls13;
    net::listener incoming = net::tls::listen("127.0.0.1:0", server_cfg);
    string address = incoming.local_endpoint().to_string();

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.max_version = net::tls::version::tls12;
    auto c = net::tls::connect(address, cfg);
    println("{}", net::tls::alert_of(c.error()) == net::tls::alert::protocol_version);
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
```

A client that requires 1.3 against the default server, which offers both:

```cpp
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
    net::listener incoming = net::tls::listen("127.0.0.1:0", server_cfg);
    string address = incoming.local_endpoint().to_string();

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.min_version = net::tls::version::tls13;
    auto c = net::tls::connect(address, cfg);
    println("{}", net::tls::state_of(*c)->version == net::tls::version::tls13);
    if (auto done = c->close(); !done) println("{}", done.error().message());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
```

## See also

- [config](config.md): `min_version`, `max_version`; [state](state.md): the version settled
- [cipher](cipher.md): the suites of each version
- [net::tls](README.md)
