[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [config](README.md)

# sgcl::net::ssh::config::resolve

```cpp
expected<host_config, io::error> resolve(string_view host) const;
```

The settings of `host`, as `ssh -G host` gives them: the lines read in order, those of the `Host` and `Match`
blocks that apply taken, the first value of each keyword winning (every IdentityFile kept); then the defaults — the
name asked for as the HostName, port 22, the local user (`$USER`) — and the tokens: `%h` in HostName, `~` and `%d`,
`%h`, `%i`, `%k`, `%l`, `%L`, `%n`, `%p`, `%r`, `%u` in IdentityFile, `%h`, `%n`, `%p`, `%r` in ProxyCommand, `%%`
everywhere. The HostName comes out in lower case, as ssh's. `"user@host"` names the user, as on ssh's command line, and wins over User.
In a [simulated run](../../../sim/README.md), on its thread, `$USER`, the home of `~` and `%d` and the user id of `%i`
are the machine's account's ([machine_options](../../../sim/machine_options.md)`::users`; `sim`, `/home/sim` and
1000 by default), never the process's.

A name longer than 1025 bytes (`NI_MAXHOST`, a host name's room) is no host or user: the patterns of `Host` and
`Match` lines take it only where a pattern is exactly `*`, so that catch-all blocks still apply, and no other
pattern reads it. A host name past it, the name asked for or HostName with its `%h` expanded, and a user past it
are refused, and so is a value the tokens expand past its room: an IdentityFile past 4096 bytes, a ProxyCommand past
16384, all of them together past 65536 (each expansion stops a byte past its room, so the tokens never multiply the
work or the memory). An empty name is a name: it resolves, and [client::connect](../client/connect.md) refuses it.

## Parameters

| Parameter | Description |
|---|---|
| `host` | the name asked for, an alias of the configuration, `"user@"` before it to name the user |

## Return value

The [host_config](../host_config/README.md). Or the [io::error](../../../io/error/README.md) `net::errc::invalid_ssh_config`,
its operation `ssh config` and its message the name asked for (its first 64 bytes) and what passed its limit: a host
name or a user longer than 1025 bytes, an IdentityFile expanded past 4096 bytes, a ProxyCommand past 16384, the
expansions together past 65536.

## Complexity

Linear in the lines read. Each `Host` or `Match` pattern is matched against its name in time linear in the two: by
going back to its last `*` while that stays within a few steps for each byte of the two, then by matching its parts
between the `*` in place, each looked for in the name by a linear search. A part between two `*` with more than 64 runs
of bytes between `?` costs the name's bytes times the part's length in words of 64 bytes, at most 17 words of the
1025 bytes a name may have (above). HostName's `%h` is expanded once a resolve, and stops past 1025 bytes; the tokens
of IdentityFile and ProxyCommand write at most 65536 bytes a resolve together.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    auto c = net::ssh::config::parse("Match originalhost web? !host web3\n"
                                     "    HostName %h.example.com\n"
                                     "    IdentityFile ~/.ssh/%r_key\n"
                                     "Host web*\n"
                                     "    User ops\n"
                                     "    ProxyCommand nc %h %p\n");
    auto h = c->resolve("web1");
    println("{} {} [{}]", h->host_name, h->user, h->proxy_command);
    println("{}", h->identity_files[0].ends_with("/.ssh/ops_key"));
    println("{}", c->resolve("root@web3")->host_name);
}
```

Output:

```text
web1.example.com ops [nc web1.example.com 22]
true
web3
```

## See also

- [host_config](../host_config/README.md)
- [client::connect](../client/connect.md)
- [config](README.md)
