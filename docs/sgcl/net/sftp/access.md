[sgcl](../../README.md) › [net](../README.md) › [sftp](README.md)

# sgcl::net::sftp::access

```cpp
#include <sgcl/net/sftp/types.h>   // or <sgcl/net/sftp.h>

namespace sgcl::net::sftp {
    struct access {
        string user;
        io::fs_op op = io::fs_op::stat;
        string name;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

What a request of an SFTP client wants, as [server_options](server_options.md)`::authorize` is asked about it: who,
what, where. The hook answers with a `decision<string>`: allow the name, deny the request, or replace the name with the
tree's own for it.

## Member objects

| Member | Description |
|---|---|
| `user` | the SSH session's user, as it authenticated; never mapped by the library (DESIGN 534) |
| `op` | the operation ([io::fs_op](../../io/fs_op.md)): `stat`, `read_dir`, `read`, `write`, `create`, `mkdir`, `remove`, `rename_from` and `rename_to` (a rename is asked for both names), `set_info`, `symlink`, `read_link`, `link` |
| `name` | the client's path as a valid name of the tree (`.` for the root), cleaned as text against the home (a `..` takes the element before it); or, asked again, the name a link on its way led to |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir_all("home/ann").value();
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([tree](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            net::sftp::server_options so;
            so.authorize = [](const net::sftp::access& a) {
                println("{} {} {}", a.user, int(a.op), a.name);
                return decision<string>::replace(io::path::join({"home", a.user, a.name}));
            };
            net::sftp::serve(s, tree, so);
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::sftp::client fs = net::sftp::client::connect(l.local_endpoint().to_string(), o);
    fs.mkdir("/docs");
    println("{}", tree.exists("home/ann/docs"));
    srv.close();
}
```

Output:

```text
ann 5 docs
true
```

## See also

- [server_options](server_options.md)`::authorize`
- [io::fs_op](../../io/fs_op.md), [io::mapped_fs](../../io/mapped_fs.md)
