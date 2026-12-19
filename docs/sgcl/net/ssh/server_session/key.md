[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [server_session](README.md)

# sgcl::net::ssh::server_session::key

```cpp
ssh::public_key key() const;
```

The key the user came in by, as the client offered it: a plain key, or a certificate (its
[certificate](../public_key/certificate.md) gives the fields). An empty key for a login by a password,
keyboard-interactive or `none`. What a program keeping its keys elsewhere looks up its own records by (a git host's
account, a key's audit line), where OpenSSH's sshd tells the session through the `SSH_USER_AUTH` file of its
`ExposeAuthInfo`.

## Parameters

None.

## Return value

The key, or an empty key.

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

using namespace sgcl;

int main() {
    net::ssh::private_key ann_key = net::ssh::private_key::generate();
    net::ssh::public_key ann_pub = ann_key.public_key();
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_public_key = [ann_pub](const string& user, const net::ssh::public_key& k) { return k == ann_pub; };
    srv.check_password = [](const string& user, string_view password) { return password == "secret"; };
    srv.handle([ann_pub](net::ssh::server_session s) {
        net::ssh::public_key k = s.key();
        s.output().write(!k ? "no key" : k == ann_pub ? "ann's key" : "another key");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.keys = {ann_key};
    o.agent = false;
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client by_key = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", by_key.run("id")->out);
    o.keys = {};
    o.password = "secret";
    net::ssh::client by_password = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", by_password.run("id")->out);
    srv.close();
}
```

Output:

```text
ann's key
no key
```

## See also

- [user](user.md), [forced_command](forced_command.md)
- [server](../server/README.md): the callbacks of the authentication
- [sgcl::net::ssh::server_session](README.md)
