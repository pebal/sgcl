[sgcl](../../../README.md) › [net](../../README.md) › [tls](../README.md) › [ticket_keys](README.md)

# sgcl::net::tls::ticket_keys::close

```cpp
void close() noexcept;
```

Ends the keys' work: the current key and the previous one are zeroed, for this handle and every copy of it, the
[configs](../config.md) that hold it among them. They are zeroed under the lock that sealing and opening a ticket and
[rotate](rotate.md) hold, so after the one running ends. A second call, from any copy, does nothing.

After it a server configured with the keys seals no ticket — TLS 1.3 sends no `NewSessionTicket`, TLS 1.2 an empty
one — and opens none: every handshake is a full one, as with `session_tickets` off. A ticket is never an error, so
nothing fails. [rotate](rotate.md) makes no key again.

Without `close()` the keys are zeroed when the collector takes the state after the last copy goes, which may be long
after their last use: a program calls `close()` where the keys' work ends.

## Parameters

None.

## Return value

None.

## Complexity

Constant: the zeroing of the two keys.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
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
    net::listener transport = net::tcp::listen("127.0.0.1:0");
    string address = transport.local_endpoint().to_string();

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.session_cache = net::tls::session_cache();
    for (int i : range(3)) {
        if (i == 2) {
            server_cfg.ticket_keys.close();
        }
        auto pending = async::spawn(net::tls::async_connect(address, cfg));
        net::connection served = net::tls::server(transport.accept().value(), server_cfg).value();
        auto c = pending.wait();
        served.write("hello\n");
        c->read_line();
        println("{}", net::tls::state_of(served)->resumed);
        if (auto done = c->close(); !done) println("{}", done.error().message());
        if (auto done = served.close(); !done) println("{}", done.error().message());
    }
    if (auto done = transport.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
false
true
false
```

## See also

- [rotate](rotate.md): a new current key, the old tickets given up
- [sgcl::net::tls::ticket_keys](README.md)
