[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md)

# sgcl::net::ssh::authorized_keys

```cpp
#include <sgcl/net/ssh/authorized_keys.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    class authorized_keys {
    public:
        struct entry;   // a line: its key and its options
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::ssh::authorized_keys` is OpenSSH's authorized_keys file: the keys a server lets users in with, a line `[options]
key` each, the options a comma's list of names and `name="value"` pairs ([entry](../authorized_keys-entry/README.md)).
A server's `check_public_key` asks it, in one line, whether a key lets a user in ([allows](allows.md)) as sshd decides
it: a plain key's own line, or a user certificate signed by the key of a `cert-authority` line, valid now, with no
critical option it does not know, for the user (or for one of the line's `principals="…"`), within the line's
`expiry-time`; asked with the client's address (a server's `check_key_login`, a [key_login](../key_login.md)), it
holds the address to the line's `from="…"` too. The answer, an [authorization](../authorization/README.md), carries
the line it decided by, and the [server](../server/README.md) holds the login to that line's options as sshd(8) does:
a forced command, no terminal, no forwarding, the places a forwarding may go, an environment; a certificate's
extensions and `force-command` with them, the most restrictive of the two. Go's `ssh.ParseAuthorizedKey`, over a whole
file.

A handle of one word over the lines read: copies are the same set, read-only once made, safe from many threads.

## Rules

- Option names are read without case, as sshd reads them; a line whose options sshd(8)'s parser refuses (a name it
  does not know, a flag given a value, an option without its value, a repeated `from=`, `command=` or `principals=`,
  a value it does not read, more than 4097 entries of `permitopen` or of `permitlisten`, more than 1025 names of
  `environment`: the list on [allows](allows.md)) lets no one in by `allows`, and [find](find.md) still gives it.
- The options are applied in the line's order, as sshd applies them: `restrict,pty` gives a terminal, `pty,restrict`
  none.
- The options sshd(8) knows, and what decides each (the server's part for a login whose check answered `allows`, or a
  line the program made; for such a line the program has decided the first four itself, which the server does not
  check):

| Option | Decided by |
|---|---|
| `cert-authority` | [allows](allows.md) and [find](find.md): the line's key signs users' certificates |
| `principals="…"` | [allows](allows.md): the names a certificate must hold |
| `expiry-time="…"` | [allows](allows.md): the end of the line's validity, `YYYYMMDD[HHMM[SS]]` in the system's zone, in UTC with a `Z` after it |
| `from="…"` | [allows](allows.md) with the client's address (2); the form without one (1) lets no one in by such a line |
| `no-pty`, `pty` | the server: a session's terminal refused; `pty` allows it again |
| `no-port-forwarding`, `port-forwarding` | the server: every direct-tcpip and tcpip-forward refused, whatever the forwarding callbacks would say; `port-forwarding` allows them again |
| `no-agent-forwarding`, `agent-forwarding` | the server: the agent refused to the session ([agent](../server_session/agent.md) answers `ssh_request_refused`); `agent-forwarding` allows it again |
| `restrict` | the server: no terminal, no forwarding, no agent, from its place in the line |
| `command="…"` | the server: a session runs it in place of what the client asked, an exec, a shell or a subsystem ([forced_command](../server_session/forced_command.md), [original_command](../server_session/original_command.md)); `command=""` forces an empty command |
| `permitopen="host:port"` | the server: a direct-tcpip only to a listed place, the host `*` or as written (no pattern, no lookup: `localhost` is not `127.0.0.1`), the port `*` or equal, IPv6 in brackets; then the `allow_direct_tcpip` callback |
| `permitlisten="[host:]port"` | the server: a tcpip-forward only of a listed place, without a host any host, a host a pattern of `*` and `?` with its case matched against the requested host lowercased, as sshd does (a pattern holding a capital letter lets no host through; a requested host past 255 bytes only a place without a host or `*`), the port `*` (the only match of port 0) or equal; then the `allow_tcpip_forward` callback |
| `environment="NAME=value"` | the server: in the session's [env](../server_session/env.md), over the client's variable of the name; the first of a name holds. sshd sets it only with `PermitUserEnvironment yes`, its default `no` |
| `no-X11-forwarding`, `X11-forwarding`, `user-rc`, `no-user-rc`, `tunnel="…"` | nothing: they name what this module's server never does (X11, a user's rc file, tun devices) |
| `no-touch-required`, `verify-required` | nothing: options of security keys, whose kinds this module does not read |

## Member types

| Type | Definition |
|---|---|
| [entry](../authorized_keys-entry/README.md) | a line: its key and its options |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](authorized_keys.md) | an empty set |
| [load](load.md) | the lines of a file (static) |
| [parse](parse.md) | the lines of a text (static) |
| [find](find.md) | the line of a key |
| [allows](allows.md) | whether a key lets a user in |
| [size](size.md) | the lines held |

## Example

A key that may run the backup and nothing else: no terminal, no forwarding, no agent, its command forced whatever the
client asks.

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::private_key backup_key = net::ssh::private_key::generate();
    net::ssh::authorized_keys keys =
        net::ssh::authorized_keys::parse("restrict,command=\"backup --all\" " + backup_key.public_key().to_string());

    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_public_key = [keys](const string& user, const net::ssh::public_key& key) { return keys.allows(user, key); };
    srv.allow_direct_tcpip = [](const string&, const string&, uint16_t) { return true; };  // for other keys
    srv.handle([](net::ssh::server_session s) {
        s.output().write("running " + s.command() + ", asked for " + s.original_command());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.keys = {backup_key};
    o.agent = false;
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", c.run("rm -rf /")->out);
    println("{}", c.dial(l.local_endpoint().to_string()).has_value());
    srv.close();
}
```

Output:

```text
running backup --all, asked for rm -rf /
false
```

## See also

- [authorization](../authorization/README.md): what a check answers
- [server](../server/README.md): `check_public_key`
- [public_key](../public_key/README.md), [certificate](../certificate.md)
- [net::ssh](../README.md)
