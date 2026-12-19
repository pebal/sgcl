[sgcl](../../README.md) › [net](../README.md) › [webdav](README.md)

# sgcl::net::webdav::client_options

```cpp
#include <sgcl/net/webdav/client.h>   // or <sgcl/net/webdav.h>

namespace sgcl::net::webdav {
    struct client_options {
        string user;
        crypto::secret_text password;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::webdav::client_options` is the credentials of a [client](client/README.md), sent as HTTP Basic.

`password` is a [crypto::secret_text](../../crypto/secret_text/README.md): a literal sets it unchanged, in an
assignment or a designated initializer, a `string` by name, `crypto::secret_text(s)`, and it is read through
`as_string_view()`. The client makes the Basic credential of the user and the password in storage that zeroes itself
and keeps it, a `crypto::secret_text` of its state, until its [close](client/close.md), which zeroes it at once, or
as the request using it on another thread ends; a client never closed keeps it until the collector destroys its
state. Every request takes a copy as its `Authorization` secret, never a
field ([set_authorization](../http/request/set_authorization.md)): the bytes that carry it are zeroed once written,
and the request, the library's own, is set empty after the send, so its copy is zeroed then, not when it is
collected.
A URL's password is percent-decoded straight into a secret.

## Member objects

| Member | Description |
|---|---|
| `user` | the user; empty by default: none, or the URL's |
| `password` | its password, a `crypto::secret_text` |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::mkdir_all("private");
    net::webdav::server dav("private", {.prefix = "/dav", .authorize = [](const net::http::request& r) {
                                            return r.header("Authorization") == "Basic YWxpY2U6c2VjcmV0";  // alice:secret
                                        }});
    net::http::server srv;
    srv.route("/dav/", [dav](net::http::request r, net::http::response_writer w) { return dav.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("http://", l.local_endpoint().to_string(), "/dav/");
    net::webdav::client alice(url, {.user = "alice", .password = "secret"});
    net::webdav::client nobody(url);
    println("{} {}", bool(alice.list()), bool(nobody.list()));
    srv.close();
    serving.wait();
}
```

Output:

```text
true false
```

## See also

- [client](client/README.md)
