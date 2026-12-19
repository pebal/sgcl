[sgcl](../../../README.md) › [net](../../README.md) › [tls](../README.md) › [identity](README.md)

# sgcl::net::tls::identity::close

```cpp
void close() noexcept;
```

Ends the identity's work: its private key is zeroed and freed, for this handle and every copy of it, the
[configs](../config.md) that hold it among them. When no signature runs, that happens at once; when one runs on
another thread, the signature does it as it ends. `close()` never waits for it. A second call, from any copy, does
nothing. A key on a PKCS #11 token stays on the token: the identity stops signing with it.

After it the identity does no more work:

- a server's handshake for a client that chose it ends with an [io::error](../../../io/error/README.md) of code
  `io::errc::closed`, and the client is sent `internal_error`; the server does not fall back to another identity of
  its config, which goes on serving the clients that choose it;
- a client's handshake that would sign its `CertificateVerify` with it ends with `io::errc::closed`;
- an [acme::client::revoke](../../acme/client/revoke.md) by the identity's key answers `io::errc::closed`;
- a [saml::service_provider](../../saml/service_provider/README.md) of the identity refuses it at its constructor,
  its [login](../../saml/service_provider/login.md), [login_post](../../saml/service_provider/login_post.md) and
  [logout](../../saml/service_provider/logout.md) throw `std::logic_error` rather than send an unsigned request, and
  its [accept_logout](../../saml/service_provider/accept_logout.md) answers `io::errc::closed`;
- [certificates](certificates.md) and the [staple](ocsp_staple.md) answer as before, and a connection made before
  goes on with its own keys.

Without `close()` the key is zeroed when the collector takes the state after the last copy goes, which may be long
after its last use: a program that holds an identity calls `close()` where its work ends.

## How it works

The identity's state adds one word, the mark of its end. A signature publishes the state in its thread's block and
clears it as it ends: one atomic store each, on the handshake's thread, with no allocation once its thread has a block:
a thread's first use of a key makes that block (336 bytes of plain memory on arm64, never freed, handed to a later
thread when its thread ends; the costs as [jose::jwk](../../../crypto/jose-jwk/README.md) gives them). `close()` takes
no lock and waits for no handshake: it sets the mark and looks at the block of every thread that uses keys, and the key
is zeroed and freed by the calling thread or, when a signature still runs, by the last one as it ends. It allocates
nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the threads that use keys at once, and the zeroing of the key.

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
    net::tls::identity id(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                          crypto::read_secret("tests/net/tls_testdata/ecdsa.key"));
    net::tls::config server_cfg;
    server_cfg.identities = {id};
    net::listener transport = net::tcp::listen("127.0.0.1:0");
    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));

    id.close();
    auto pending = async::spawn(net::tls::async_connect(
        transport.local_endpoint().to_string(), cfg));
    auto served = net::tls::server(transport.accept().value(), server_cfg);
    auto c = pending.wait();
    println("{}", served.error().code() == io::errc::closed);
    println("{}", net::tls::alert_of(c.error()) == net::tls::alert::internal_error);
    println("{}", server_cfg.identities[0].certificates().size());
    if (auto done = transport.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
true
1
```

## See also

- [from_pem](from_pem.md): an identity of a key file
- [crypto::jose::jwk::close](../../../crypto/jose-jwk/close.md): the same end for a key of crypto
- [sgcl::net::tls::identity](README.md)
