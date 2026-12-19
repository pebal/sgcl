[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::remove

```cpp
void remove(const oid& name) const;
```

Takes a name or a subtree out: the variable at `name`, and a handler of the subtree `name`. A name not there is
nothing to remove.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name or the subtree's root |

## Return value

None.

## Complexity

Logarithmic in the names, linear in the handlers.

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
    a.remove(net::snmp::oid("1.3.6.1.2.1.1.5.0"));
    println("{}", c.get(net::snmp::oid("1.3.6.1.2.1.1.5.0"))->to_string());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
No Such Object available on this agent at this OID
```

## See also

- [set](set.md)
- [agent](README.md)
