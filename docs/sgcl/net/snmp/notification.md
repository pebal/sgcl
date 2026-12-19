[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::notification

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    struct notification {
        endpoint from;
        bool inform = false;
        string community;
        string user;
        vector<byte> engine_id;
        string context;
        uint32_t uptime = 0;
        oid trap;
        vector<variable> variables;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::notification` is a trap or an inform a [trap_receiver](trap_receiver/README.md) received, an
inform already acknowledged when it is given.

## Member objects

| Member | Description |
|---|---|
| `from` | the sender's address and port |
| `inform` | an InformRequest (acknowledged), not a trap |
| `community` | v2c: its community |
| `user` | v3: the USM user it came under |
| `engine_id` | v3: the sender's engine id (a trap's authoritative engine) |
| `context` | v3: its contextName |
| `uptime` | sysUpTime.0: the sender's uptime, hundredths of a second |
| `trap` | snmpTrapOID.0: what happened |
| `variables` | the bindings after those two |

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
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0", {.users = {ops}}).value();
    net::snmp::oid cold_start("1.3.6.1.6.3.1.1.5.1");
    net::snmp::notify(rx.local_endpoint().to_string(), cold_start, {}, {.user = ops});
    net::snmp::notification n = rx.receive().value();
    bool ours = n.engine_id == net::snmp::process_engine_id();
    println("{} {} {} {}", n.user, n.trap, ours, n.inform);
    rx.close();
}
```

Output:

```text
ops 1.3.6.1.6.3.1.1.5.1 true false
```

## See also

- [trap_receiver](trap_receiver/README.md)
- [snmp](README.md)
