[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [server_session](README.md)

# sgcl::net::ssh::server_session::forced_command

```cpp
string forced_command() const;
```

The command forced on the user: the `command="…"` of the authorized_keys line the user came in by (a check's
[authorization](../authorization/README.md)), or the `force-command` critical option of the user's certificate
(PROTOCOL.certkeys). The server runs it as sshd does: the session is an exec of it whatever the client asked, an
exec, a shell or a subsystem, so [kind](kind.md) is `exec`, [command](command.md) this command and
[subsystem](subsystem.md) empty; what the client asked is [original_command](original_command.md). Empty when nothing
is forced, and for a forced empty command (`command=""`), which `original_command` tells apart only when the client
asked an exec or a subsystem.

## Parameters

None.

## Return value

The forced command, or an empty string.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Notes

The server refuses a certificate with a critical option it does not know, or with `force-command` twice, before
`check_public_key` or `check_key_login` sees it; the command is the one the certificate's authority signed. A
certificate whose `force-command` differs from its authority line's `command="…"` lets no one in, as sshd accepts
such a certificate only when the two are identical.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    net::ssh::authorized_keys keys =
        net::ssh::authorized_keys::parse("command=\"make test\" " + key.public_key().to_string());

    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_public_key = [keys](const string& user, const net::ssh::public_key& k) { return keys.allows(user, k); };
    srv.handle([](net::ssh::server_session s) {
        s.output().write(s.forced_command() + " | " + s.command() + " | " + s.original_command());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.keys = {key};
    o.agent = false;
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", c.run("make deploy")->out);
    srv.close();
}
```

Output:

```text
make test | make test | make deploy
```

## See also

- [command](command.md), [original_command](original_command.md), [user](user.md)
- [authorized_keys](../authorized_keys/README.md): a line's options
- [certificate](../certificate.md): the critical options
- [server](../server/README.md): what the server checks of a certificate
- [sgcl::net::ssh::server_session](README.md)
