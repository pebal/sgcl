[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::options

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    struct options {
        string community = "public";
        snmp::user user;
        string context;
        int max_repetitions = 25;
        duration timeout = 1 * second;
        int retries = 3;
        async::stop_token stop;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::options` is how a [client](client/README.md) talks to an agent: SNMPv3 when `user.name` is set,
SNMPv2c with the community otherwise.

## Member objects

| Member | Description |
|---|---|
| `community` | SNMPv2c's community, when `user.name` is empty; `"public"` by default. A plain string, not a secret: SNMPv2c sends it in clear text in every datagram (SNMPv3's passwords are secrets) |
| `user` | SNMPv3's USM [user](user.md): noAuthNoPriv, authNoPriv or authPriv by its protocols; no name by default: v2c |
| `context` | v3's contextName; empty by default: the default context |
| `max_repetitions` | a walk's GETBULK repetitions; 25 by default |
| `timeout` | each attempt's wait; 1 s by default |
| `retries` | the attempts after the first; 3 by default |
| `stop` | ends the waits with `ECANCELED`; with it set, a call on a thread waits through a task |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::options v2 = {.community = "monitoring"};
    net::snmp::options v3 = {.user = {.name = "ops", .auth = net::snmp::auth::sha256,
                                      .auth_password = "authpass123"},
                             .timeout = 2 * second};
    println("{} {}", v2.user.name.empty(), v3.retries);
}
```

Output:

```text
true 3
```

## See also

- [client](client/README.md)
- [snmp](README.md)
