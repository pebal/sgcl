[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::handler

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    struct handler {
        function<optional<value>(const oid& name)> get;
        function<optional<variable>(const oid& after)> next;
        function<optional<errc>(const oid& name, const value& v)> check;
        function<optional<errc>(const oid& name, const value& v)> set;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::handler` is a subtree an [agent](agent/README.md)'s program serves itself
([agent::handle](agent/handle.md)): a table whose rows come and go, values worked out when asked. The functions run
on the agent's task, outside its lock, and never wait.

## Member objects

| Member | Description |
|---|---|
| `get` | the value of an instance of the subtree; `nullopt`: noSuchInstance |
| `next` | the first instance after `after` in the subtree, with its value; `nullopt`: none (the walk goes on after the subtree) |
| `check` | SET's first phase: an error for a value it would refuse; empty: every value taken |
| `set` | SET's commit: an error when it failed (the agent answers commitFailed, nothing undone); empty: not writable (notWritable) |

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
    auto serving = async::spawn(a.async_serve(u));
    vector<string> names = {"eth0", "eth1"};
    a.handle(net::snmp::oid("1.3.6.1.4.1.99999.1"), {
        .get = [names](const net::snmp::oid& n) -> optional<net::snmp::value> {
            auto i = n.arc(n.size() - 1);
            return *i >= 1 && *i <= 2 ? optional(net::snmp::value::text(names[*i - 1])) : nullopt;
        },
        .next = [names](const net::snmp::oid& after) -> optional<net::snmp::variable> {
            for (int i : range(1, 3)) {
                net::snmp::oid n({1, 3, 6, 1, 4, 1, 99999, 1, uint64_t(i)});
                if (after < n) {
                    return net::snmp::variable{n, net::snmp::value::text(names[i - 1])};
                }
            }
            return nullopt;
        }});
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    vector<net::snmp::variable> rows = c.walk(net::snmp::oid("1.3.6.1.4.1.99999.1")).value();
    for (auto& v : rows) {
        println("{} {}", v.name, v.value.as_text().value());
    }
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
1.3.6.1.4.1.99999.1.1 eth0
1.3.6.1.4.1.99999.1.2 eth1
```

## See also

- [agent::handle](agent/handle.md)
- [snmp](README.md)
