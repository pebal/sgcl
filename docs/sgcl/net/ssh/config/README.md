[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md)

# sgcl::net::ssh::config

```cpp
#include <sgcl/net/ssh/config.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    class config;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::ssh::config` is the OpenSSH client's configuration, ssh_config(5): the user's `~/.ssh/config` read
([load](load.md)), or a text ([parse](parse.md)), and a host [resolved](resolve.md) by it as `ssh -G host` resolves
it — the name it goes to, the port, the user, the identity files, the jump hosts, the proxy command — so that a tool
built on [client](../client/README.md) goes where the user's `ssh` goes, through the user's bastions
([client::connect](../client/connect.md) with a config). Go's x/crypto/ssh reads no configuration.

## Rules

- The lines before the first `Host` or `Match` apply to every host; a `Host` line's patterns (`*` any run, `?` one
  character, `!` a negation, case counted, matched against the name as given) say whether the lines after it apply,
  until the next `Host` or `Match`.
- `Match` takes `all`, `host` (the HostName obtained so far, else the name asked for; case not counted),
  `originalhost`, `user`,
  `localuser` and `final`, each negated by `!`, every criterion to hold; `canonical` and `exec` never match (no host
  name is canonicalized, no command run).
- The first value obtained wins; IdentityFile adds every one; the first of ProxyJump and ProxyCommand wins, `none`
  turning both off.
- `Include` reads its files when the configuration is read, relative to `~/.ssh`, globbed, in order, 16 deep at
  most; their lines apply where the `Include` stands.
- A keyword ssh does not know is kept as it is ([host_config::value](../host_config/value.md)).
- A handle of one word: copies share the lines read.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](config.md) | an empty configuration |
| `operator=` | the handle of another configuration |
| [load](load.md) | `~/.ssh/config`, or a file of the program's |
| [parse](parse.md) | a configuration of a text |
| [resolve](resolve.md) | a host's settings, as `ssh -G` gives them |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    auto c = net::ssh::config::parse("Host prod\n"
                                     "    HostName 10.0.0.5\n"
                                     "    User deploy\n"
                                     "    ProxyJump bastion.example.com\n"
                                     "Host *\n"
                                     "    Port 2222\n");
    auto h = c->resolve("prod");
    println("{}@{}:{} via {}", h->user, h->host_name, h->port, h->proxy_jump[0]);
}
```

Output:

```text
deploy@10.0.0.5:2222 via bastion.example.com
```

## See also

- [host_config](../host_config/README.md)
- [client::connect](../client/connect.md)
- [known_hosts](../known_hosts/README.md)
- ssh_config(5); `tests/net/ssh/config.cpp` (`ssh -G` as the oracle)
