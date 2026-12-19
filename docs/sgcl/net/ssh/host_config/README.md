[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md)

# sgcl::net::ssh::host_config

```cpp
#include <sgcl/net/ssh/config.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    struct host_config {
        string host;
        string host_name;
        string user;
        uint16_t port = 22;
        vector<string> identity_files;
        vector<string> proxy_jump;
        string proxy_command;
        vector<pair<string, string>> values;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::ssh::host_config` is a host as a [config](../config/README.md) resolves it, `ssh -G`'s answer: what
[client::connect](../client/connect.md) takes from it, and the first value of every other keyword the
configuration set.

## Member objects

| Member | Description |
|---|---|
| `host` | the name asked for (an alias of the configuration) |
| `host_name` | HostName, `%h` expanded, in lower case; the name asked for when none |
| `user` | User; the local user when none |
| `port` | Port; 22 when none |
| `identity_files` | every IdentityFile, in order, `~` and the tokens expanded; empty when none is set (the client then tries its own) |
| `proxy_jump` | ProxyJump's hops, `"[user@]host[:port]"` in order; empty: none |
| `proxy_command` | ProxyCommand, the tokens expanded; empty: none |
| `values` | every keyword taken, in lower case, with its first value as written |

## Member functions

| Function | Description |
|---|---|
| [value](value.md) | the first value of another keyword |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    auto c = net::ssh::config::parse("Host *\n  ServerAliveInterval 30\n  Compression yes\n");
    auto h = c->resolve("any");
    for (auto& [keyword, value] : h->values) {
        println("{} = {}", keyword, value);
    }
}
```

Output:

```text
serveraliveinterval = 30
compression = yes
```

## See also

- [config::resolve](../config/resolve.md)
- [config](../config/README.md)
