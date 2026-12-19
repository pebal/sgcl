[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::set_read_deadline

```cpp
void set_read_deadline(time_point t) const;
```

Sets the deadline of [receive](receive.md) to `t`, an absolute time on the module's
[clock](../../../core/clock/README.md): a receive that starts after it, or would wait past it, fails with
`ETIMEDOUT` (`is_timeout()`), and the association goes on. `time_point()` removes it. The deadline is read when a
receive starts: a change reaches the receives that start after it.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the deadline; `time_point()` for none |

## Return value

None.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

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
    c.set_read_deadline(clock::now() + 20ms);
    vector<byte> room(64);
    auto r = c.receive(room);  // nothing was sent: nothing comes
    println("{}", r.error().is_timeout());
    c.set_read_deadline(time_point());
    println("{}", c.read_deadline() == time_point());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
true
```

## See also

- [read_deadline](read_deadline.md)
- [set_deadline](../../mixin/datagram_socket/set_deadline.md)
- [connection](README.md)
