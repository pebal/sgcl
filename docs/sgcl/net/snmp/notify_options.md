[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::notify_options

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    struct notify_options {
        snmp::user user;
        bool inform = false;
        vector<byte> engine_id;
        string context;
        uint32_t engine_boots = 1;
        duration timeout = 1 * second;
        int retries = 3;
        async::stop_token stop;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::notify_options` is how [notify](notify.md) sends a notification: SNMPv3 only.

## Member objects

| Member | Description |
|---|---|
| `user` | the USM [user](user.md) it goes under; its name required |
| `inform` | an InformRequest, acknowledged by the receiver and sent again until it is; false by default: a trap |
| `engine_id` | a trap's sender engine id, the authoritative one; empty by default: the [process's](process_engine_id.md) |
| `context` | the contextName; empty by default |
| `engine_boots` | a trap's sender boots (an agent's own when [agent::notify](agent/notify.md) sends it); 1 by default |
| `timeout` | an inform's wait for each attempt; 1 s by default |
| `retries` | an inform's attempts after the first; 3 by default |
| `stop` | ends an inform's wait with `ECANCELED` |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::notify_options o = {.user = {.name = "ops", .auth = net::snmp::auth::sha256,
                                            .auth_password = "authpass123"},
                                   .inform = true};
    println("{} {}", o.inform, o.retries);
}
```

Output:

```text
true 3
```

## See also

- [notify, async_notify](notify.md)
- [snmp](README.md)
