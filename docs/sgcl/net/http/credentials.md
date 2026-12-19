[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::credentials

```cpp
#include <sgcl/net/http/client.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct credentials {
        string user;
        crypto::secret_text password;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::credentials` is a user and a password a [client](client/README.md) answers a 401's challenge with: the
client's member `credentials`, for the requests to the origin of each request's own URL, or a request's own
([set_credentials](request/set_credentials.md)). The answer is Digest when the server offers it (the strongest algorithm
of SHA-512/256, SHA-256 and MD5), else Basic; the password is never sent before the server asks, nor to another origin a
redirect leads to. The password is a [crypto::secret_text](../../crypto/secret_text/README.md): a literal or a
designated initializer sets it (`net::http::credentials{"bot", "t0k"}`), any other text by name,
`crypto::secret_text(s)`, and a copy of the struct copies it into storage of its own.

## Rules

- The password is read where the `Authorization` is made: Basic's `user:password`, Digest's `user:realm:password` and
  the hash Digest makes of it (which stands for the password in its realm) are gathered in buffers zeroed as the call
  returns, never in a string.
- The value made of it — `Basic` and the base64 of `user:password`, Digest's answer — is the exchange's
  `Authorization` secret, never a field of the request, as a request's own
  ([set_authorization](request/set_authorization.md)) is: the head or the HTTP/2 HEADERS frame that carries it is
  zeroed once written, and the exchange's copy at the end of each hop.
- Each copy is zeroed when what holds it goes: the client's member with the client, a request's own
  ([set_credentials](request/set_credentials.md)) with the request's state, the copy each request's settings take
  when they are collected, and the one the pool keeps for a protection space it remembers after a 401 when the space
  is replaced by another of its realm, dropped as the oldest past 256, or when the pool is collected, or at once by
  the client's [close](client/close.md), which zeroes the pool's spaces and leaves the client's member to the program
  (`web.credentials.reset()` zeroes it). An object that holds a client and has a `close()` — [grpc::channel](../grpc/channel/close.md),
  [event_source](event_source/close.md), [reverse_proxy](reverse_proxy/close.md), [s3::client](../s3/client/close.md),
  [acme::manager](../acme/manager/close.md) (for the ACME clients it makes) — keeps the credentials in one copy its
  requests share and zeroes it at that `close()`, with the spaces of its pool kept for the same credentials; an ACME
  client the manager made and does not keep, its registration failed, has its copy and its spaces zeroed then.

## Member objects

| Member | Description |
|---|---|
| `user` | the user's name, as UTF-8 |
| `password` | the password, as UTF-8, a [crypto::secret_text](../../crypto/secret_text/README.md): read where the `Authorization` is made, zeroed when the struct goes |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::basic_auth("api", [](const string& u, string_view p) {
        return u == "bot" && p == "t0k";
    }));
    srv.route("GET /status", [](net::http::request req, net::http::response_writer w) {
        w.write("ok for " + req.authenticated_user());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::http::client web;
    web.credentials = net::http::credentials{"bot", "t0k"};
    auto res = web.get("http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/status");
    println("{}", res->text().value());
    srv.close();
}
```

Output:

```text
ok for bot
```

## See also

- [client](client/README.md)
- [request::set_credentials](request/set_credentials.md)
- [sgcl::net::http](README.md)
