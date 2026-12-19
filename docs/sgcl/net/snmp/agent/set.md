[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::set

```cpp
void set(const oid& name, const value& v) const;                  // (1)
void set(const oid& name, const function<value()>& get) const;    // (2)
```

Puts a variable at an instance name — a scalar's `.0`, a table cell's column and index — or replaces the one there.

1. A fixed value.
2. A value worked out each time it is asked: `get` is called on the agent's task, outside its lock, and must not wait.

A variable set here is read-only to SNMP: a SET of it is `notWritable`.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the instance name |
| `v` | the value |
| `get` | a function of the value |

## Return value

None.

## Complexity

Logarithmic in the names of the MIB.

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
    a.set(net::snmp::oid("1.3.6.1.2.1.1.6.0"), net::snmp::value::text("rack 4"));  // sysLocation
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    println("{}", c.get(net::snmp::oid("1.3.6.1.2.1.1.6.0"))->to_string());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
STRING: "rack 4"
```

## See also

- [handle](handle.md): a subtree
- [remove](remove.md)
- [agent](README.md)
