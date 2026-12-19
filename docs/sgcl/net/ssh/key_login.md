[sgcl](../../README.md) › [net](../README.md) › [ssh](README.md)

# sgcl::net::ssh::key_login

```cpp
#include <sgcl/net/ssh/keys.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    struct key_login {
        string user;
        ssh::public_key key;
        net::endpoint remote;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`net::ssh::key_login` is a login by a public key as a [server](server/README.md) asks its `check_key_login` about it:
the user, the key (a certificate's, once the server has checked it) and the client's address and port. What
`check_public_key` gets, with where the client comes from: a key held to the addresses it may come from, as
OpenSSH's `from="…"` holds it ([authorized_keys::allows](authorized_keys/allows.md) reads it). A plain struct, its
fields in the order the server fills them.

## Member objects

| Member | Description |
|---|---|
| `user` | the user the client logs in as |
| `key` | the key it signs with, or the certificate it presents |
| `remote` | the client's address and port ([endpoint](../endpoint/README.md)) |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_key_login = [key](const net::ssh::key_login& login) {
        println("{} from {}", login.user, login.remote.address().to_string());
        return login.key == key.public_key() && login.remote.address().is_loopback();
    };
    srv.handle([](net::ssh::server_session s) { s.output().write("in"); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.agent = false;
    o.keys = {key};
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", c.run("x")->out);
    srv.close();
}
```

Output:

```text
ann from 127.0.0.1
in
```

## See also

- [server](server/README.md): `check_key_login`
- [authorized_keys::allows](authorized_keys/allows.md): a key's line and its `from="…"`
- [public_key::certified_for](public_key/certified_for.md)
- [net::ssh](README.md)
