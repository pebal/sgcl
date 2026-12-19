[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [server_session](README.md)

# sgcl::net::ssh::server_session::env

```cpp
vector<pair<string, string>> env() const;
```

The environment variables of the session, as names and values: those the client set before the start, in their
order (at most 256 are kept), then those of the authorized_keys line the user came in by (`environment="NAME=value"`,
the first of a name, at most 1025), each over the client's variable of the same name, as sshd sets them. sshd sets a
line's variables only with `PermitUserEnvironment yes`, which its default `no` refuses; this server sets them, the
program having chosen the line. The handler decides what they mean.

## Parameters

None.

## Return value

The variables.

## Complexity

Linear in the variables, and the line's sorted: O((c + l) log l) for c of the client's and l of the line's.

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
    srv.handle([](net::ssh::server_session s) {
        for (auto& [name, value] : s.env()) {
            s.output().write(name + "=" + value + ";");
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    net::ssh::session s = c.open_session();
    s.set_env("LANG", "C");
    s.set_env("EDITOR", "vi");
    s.exec("env");
    println("{}", s.output().read_all_text().value());
    srv.close();
}
```

Output:

```text
LANG=C;EDITOR=vi;
```

## See also

- [session::set_env](../session/set_env.md)
- [sgcl::net::ssh::server_session](README.md)
