[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [server_session](README.md)

# sgcl::net::ssh::server_session::original_command

```cpp
string original_command() const;
```

What the client asked to run when a command is forced on the user ([forced_command](forced_command.md): the
`command="…"` of the user's authorized_keys line, the `force-command` of the user's certificate), which the session
runs in its place: an exec's command, a subsystem's name. Empty for a shell, and when nothing is forced
([command](command.md) and [subsystem](subsystem.md) are then the client's own). sshd gives the forced command the
same text as `SSH_ORIGINAL_COMMAND`, but for a subsystem it gives the program its configuration names for the
subsystem, where this server, which runs no program of its own, gives the subsystem's name.

## Parameters

None.

## Return value

The client's command or subsystem, or an empty string.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

A forced command that runs only the git commands it knows, the client's as it asked them:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    net::ssh::authorized_keys keys = net::ssh::authorized_keys::parse(
        "restrict,command=\"git-serve\",environment=\"ACCOUNT=ann\" " + key.public_key().to_string());

    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_public_key = [keys](const string& user, const net::ssh::public_key& k) { return keys.allows(user, k); };
    srv.handle([](net::ssh::server_session s) {
        string account;
        for (auto& [name, value] : s.env()) {
            if (name == "ACCOUNT") {
                account = value;
            }
        }
        s.output().write(s.command() + " for " + account + ": " + s.original_command());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "git";
    o.keys = {key};
    o.agent = false;
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    net::ssh::session s = c.open_session();
    s.set_env("ACCOUNT", "root");  // the line's wins, as in sshd
    s.exec("git-upload-pack 'site.git'");
    println("{}", s.output().read_all_text().value());
    srv.close();
}
```

Output:

```text
git-serve for ann: git-upload-pack 'site.git'
```

## See also

- [forced_command](forced_command.md), [command](command.md), [key](key.md)
- [authorized_keys](../authorized_keys/README.md): a line's options
- [sgcl::net::ssh::server_session](README.md)
