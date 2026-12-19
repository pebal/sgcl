[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& agent, const options& o = {});    // (1)
static async::task<expected<client, io::error>> async_connect(string agent,                // (2)
                                                              options o = {}) noexcept;
```

A client of the agent at `"host[:161]"`. Over v3 the agent's engine is discovered before it returns, so a failure
there is the first error, and the user's keys are made; over v2c nothing is sent until the first request.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `agent` | `"host[:161]"` |
| `o` | v2c's community or v3's user, the context, the waits ([options](../options.md)) |

## Return value

The client, or the [io::error](../../../io/error/README.md): `errc::weak_password` for a password of fewer than 8
characters, `ETIMEDOUT` when the discovery got no answer, the lookup's and the socket's errors.

## Complexity

v3: one round trip of discovery (two when the agent reports its time apart), and the keys: a megabyte of the hash
per password.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::snmp::user ops = {.name = "ops",
                           .auth = net::snmp::auth::sha256,
                           .auth_password = "authpass123",
                           .privacy = net::snmp::privacy::aes128,
                           .privacy_password = "privpass123"};
    net::snmp::agent a;
    a.users = {ops};
    a.set(net::snmp::oid("1.3.6.1.2.1.1.5.0"), net::snmp::value::text("router-7"));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(a.async_serve(u));
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    println("{}", c.engine_id() == a.serving_engine_id());
    net::snmp::user weak = {.name = "x", .auth = net::snmp::auth::sha1, .auth_password = "short"};
    println("{}", net::snmp::client::connect(at, {.user = weak}).error().message());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
true
snmp connect the authentication password of x: a password of fewer than 8 characters
```

## See also

- [options](../options.md)
- [client](README.md)
