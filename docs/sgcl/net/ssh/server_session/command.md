[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [server_session](README.md)

# sgcl::net::ssh::server_session::command

```cpp
string command() const;
```

The command the session runs (exec): the one the client sent, or the command forced on the user
([forced_command](forced_command.md)), which runs in place of whatever the client asked, an exec, a shell or a
subsystem ([original_command](original_command.md) is then the client's). The handler decides what it means
(OpenSSH's server would hand it to the user's shell). Empty for a shell or a subsystem.

## Parameters

None.

## Return value

The command, or an empty string.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>
#include <string>

using namespace sgcl;

int main() {
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([](net::ssh::server_session s) { s.output().write("[" + s.command() + "]"); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", c.run("make test")->out);
    srv.close();
}
```

Output:

```text
[make test]
```

## See also

- [kind](kind.md), [subsystem](subsystem.md)
- [sgcl::net::ssh::server_session](README.md)
