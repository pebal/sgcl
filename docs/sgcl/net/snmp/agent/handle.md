[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::handle

```cpp
void handle(const oid& subtree, const handler& h) const;
```

Hands a subtree to the program: GET, GETNEXT, GETBULK and SET of names under `subtree` go to `h`
([handler](../handler.md)) — a table whose rows come and go, a value written through to the program. A handler of the
same subtree is replaced.

## Parameters

| Parameter | Description |
|---|---|
| `subtree` | the subtree's root |
| `h` | its get, next, check and set |

## Return value

None.

## Complexity

Linear in the handlers.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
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
    a.authorize = [](const string& user, const net::snmp::oid& name, net::snmp::access x) {
        return true;  // every user reads and writes
    };
    auto serving = async::spawn(a.async_serve(u));
    tracked_ptr<array<int32_t, 1>> level = make_tracked<array<int32_t, 1>>();
    a.handle(net::snmp::oid("1.3.6.1.4.1.99999.3"), {
        .get = [level](const net::snmp::oid&) -> optional<net::snmp::value> {
            return net::snmp::value::integer((*level)[0]);
        },
        .check = [](const net::snmp::oid&,
                    const net::snmp::value& v) -> optional<net::snmp::errc> {
            if (v.type() != net::snmp::type::integer) {
                return net::snmp::errc::wrong_type;
            }
            return nullopt;
        },
        .set = [level](const net::snmp::oid&,
                       const net::snmp::value& v) -> optional<net::snmp::errc> {
            (*level)[0] = int32_t(*v.as_int());
            return nullopt;
        }});
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    net::snmp::variable v = {net::snmp::oid("1.3.6.1.4.1.99999.3.0"), net::snmp::value::integer(7)};
    println("{}", c.set({v}).has_value());
    println("{}", c.get(v.name)->to_string());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
true
INTEGER: 7
```

## See also

- [handler](../handler.md)
- [agent](README.md)
