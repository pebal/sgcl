[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::operator==

```cpp
friend bool operator==(const client& a, const client& b) noexcept;
```

Whether `a` and `b` are the same client: copies of one handle. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same client.

## Complexity

Constant.

## Exceptions

None.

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
    net::snmp::client same = c;
    println("{} {}", same == c, net::snmp::client() == c);
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
true false
```

## See also

- [operator bool](operator_bool.md)
- [client](README.md)
