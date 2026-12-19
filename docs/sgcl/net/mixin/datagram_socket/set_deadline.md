[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md) › [datagram_socket](README.md)

# sgcl::net::mixin::datagram_socket\<D\>::set_deadline

```cpp
void set_deadline(time_point t) const;
```

Sets the deadline of both directions to `t`, an absolute time on the module's [clock](../../../core/clock/README.md):
Go's `SetDeadline`. It is `D`'s `set_read_deadline(t)` and `set_write_deadline(t)` together. A receive or a
send that starts after the deadline of its direction, or would wait past it, fails with `ETIMEDOUT`
(`is_timeout()`), even when a datagram is there. `time_point()` removes the deadline. A change applies to the
operations in progress too.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the deadline; `time_point()` for none |

## Return value

None.

## Complexity

Constant; the operations waiting are woken to look at the new deadline.

## Exceptions

What `D`'s `set_read_deadline` and `set_write_deadline` throw: `std::logic_error` when the handle of a
[udp::socket](../../udp-socket/README.md) or a [dtls::connection](../../dtls/connection/README.md) is empty
(default-constructed).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::udp::socket s = net::udp::bind("127.0.0.1:0");
    s.set_deadline(clock::now() + 20ms);
    vector<byte> room(64);
    auto d = s.receive_from(room);  // nobody sends
    println("{} {}", d.error().is_timeout(), d.error().op());

    s.set_deadline(time_point());
    println("{} {}", s.read_deadline() == time_point(), s.write_deadline() == time_point());
}
```

Output:

```text
true read
true true
```

A DTLS association, the same call:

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
    time_point t = clock::now() + 20ms;
    c.set_deadline(t);
    println("{}", c.read_deadline() == t && c.write_deadline() == t);
    vector<byte> room(64);
    println("{}", c.receive(room).error().is_timeout());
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

- [udp::socket::set_read_deadline](../../udp-socket/set_read_deadline.md),
  [udp::socket::set_write_deadline](../../udp-socket/set_write_deadline.md): one direction
- [connection::set_deadline](../../connection/set_deadline.md): the deadlines of a stream, the same rules
- [sgcl::net::mixin::datagram_socket](README.md)
