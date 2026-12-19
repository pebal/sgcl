[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::receiver_options

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    struct receiver_options {
        vector<string> communities = {"public"};
        vector<snmp::user> users;
        vector<byte> engine_id;
        size_t queue = 1024;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::receiver_options` is what a [trap_receiver](trap_receiver/README.md) takes.

## Member objects

| Member | Description |
|---|---|
| `communities` | v2c notifications of these communities are taken; `{"public"}` by default; empty: no v2c. Plain strings, not secrets: SNMPv2c sends its community in clear text in every datagram |
| `users` | v3: the users whose notifications are taken, from any sender's engine, each key localized to an engine when it first authenticates; empty by default |
| `engine_id` | v3 informs: this receiver's engine id; empty by default: a random one |
| `queue` | notifications kept until received, the oldest dropped past it (and counted); 1024 by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::snmp::receiver_options o = {.communities = {}, .queue = 16};  // v3 alone, 16 kept
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0", o).value();
    println("{}", rx.dropped());
    rx.close();
}
```

Output:

```text
0
```

## See also

- [trap_receiver](trap_receiver/README.md)
- [snmp](README.md)
