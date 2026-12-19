[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::set_write_deadline

```cpp
void set_write_deadline(time_point t) const;
```

Sets the deadline of [send](send.md) to `t`, an absolute time on the module's
[clock](../../../core/clock/README.md), Go's `SetWriteDeadline`: a send that starts after it fails with `ETIMEDOUT`
(`is_timeout()`) and sends nothing; a send that waits for room in the socket past it ends with `ETIMEDOUT`, its
datagram perhaps still leaving after. The association goes on.
`time_point()` removes it. The deadline is read when a send starts: a change reaches the sends that start after it.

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
    time_point t = clock::now() + 1s;
    c.set_write_deadline(t);
    println("{}", c.write_deadline() == t);
    c.set_write_deadline(clock::now());
    println("{}", c.send(string("late").as_span()).error().is_timeout());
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

- [write_deadline](write_deadline.md)
- [set_deadline](../../mixin/datagram_socket/set_deadline.md)
- [connection](README.md)
