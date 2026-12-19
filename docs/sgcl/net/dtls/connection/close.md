[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::close

```cpp
expected<void, io::error> close() const;
```

Ends the association: `close_notify` sent to the peer (once: a second close does nothing), the receives waiting
ended with `io::errc::closed`; a client's socket closed, a server's association taken out of its listener, so that a
datagram from the peer's address starts a new handshake there. The association's keys and secrets are zeroed before
it returns, and [export_keying_material](export_keying_material.md) is `io::errc::closed` after it.

## Parameters

None.

## Return value

Nothing: the call does not fail.

## Complexity

Constant: one datagram.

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

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();

    auto server = async::spawn([](net::dtls::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        vector<byte> room(64);
        auto r = co_await c->async_receive(room);
        println("{}", r.error().code() == io::errc::closed);  // the peer's close_notify
    }(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    net::dtls::connection c = net::dtls::connect(l.local_endpoint().to_string(), cfg).value();
    if (auto done = c.close(); !done) println("{}", done.error().message());
    server.wait();
    println("{}", c.is_closed());
    vector<byte> room(64);
    println("{}", c.receive(room).error().code() == io::errc::closed);
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
true
true
```

## See also

- [is_closed](is_closed.md)
- [connection](README.md)
