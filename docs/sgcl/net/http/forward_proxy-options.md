[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [forward_proxy](forward_proxy/README.md) › options

# sgcl::net::http::forward_proxy::options

```cpp
#include <sgcl/net/http/forward_proxy.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class forward_proxy {
    public:
        struct options {
            function<bool(const string& username, string_view password)> authenticate;
            string realm = "proxy";
            function<bool(const endpoint& client, const string& target)> allow;
            function<bool(const endpoint& target)> allow_address;
            function<async::task<expected<net::connection, io::error>>(string target,
                                                                       async::stop_token stop)> dial;
            bool connect = true;
            http::client client = default_client();
            duration timeout = std::chrono::seconds(30);
            duration idle_timeout = std::chrono::minutes(10);
            string via;
            bool allow_anonymous = false;

            static http::client default_client();
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::forward_proxy::options` is who a [forward_proxy](forward_proxy/README.md) serves, where it lets
them go, and how it reaches the targets. A proxy with neither `authenticate` nor `allow_anonymous` set serves no one:
every proxy request is answered 407. `authenticate`, `allow`, `allow_address` and `dial` take what
[socks5::server](../socks5-server/README.md)'s fields of the same names take, so one rule serves both proxies (a
password read as a `string_view` serves both). An `authenticate` written `(const string& user, const string& password)`
does not compile, since a `string` is made of a view only explicitly; it would make a managed copy of the password on
every call, which nobody zeroes: the `string_view` form is the one to write.
`allow` sees the target as the client wrote it, a name not resolved (the host of a request in absolute form as the
URL parser reads it); `allow_address` sees each address the proxy connects to, a name's after its lookup, so a rule
on addresses (no loopback, no private networks) holds for a name that leads to a refused one.

## Member objects

| Member | Description |
|---|---|
| `authenticate` | set: Basic credentials in Proxy-Authorization required (RFC 7617), the function deciding, given the password as a view of bytes the proxy holds in a [crypto::secret_text](../../crypto/secret_text/README.md) for the time of the call and zeroes after it; else 407 with `Proxy-Authenticate: Basic realm="realm"`; empty by default: every CONNECT and request in absolute form answered so, unless `allow_anonymous` |
| `realm` | the realm the 407 names; `"proxy"` by default |
| `allow` | each request's target checked, `"host:port"` (the scheme's port for a URL without one) as the client wrote it (an absolute URL's host as the URL parser reads it: `127.1` is `127.0.0.1`), with the client's address; refused: 403; empty by default: every one |
| `allow_address` | each address the proxy connects to, for a CONNECT and for a request in absolute form (a name's after its lookup), checked before the connection is made, the unspecified address (`0.0.0.0`, `::`: this machine) refused first; every address of the target refused: 403; empty by default: every one. Not asked of the connections of `dial`, nor of the requests in absolute form when `client` has a dial or a proxy of its own; asked of those requests, it sends them through a pool of the proxy's own, never one shared with a copy of `client` |
| `dial` | the tunnels' connections out, given the target and a stop that `timeout` requests; empty by default: TCP from here |
| `connect` | CONNECT taken; true by default; false: 405 |
| `client` | what requests in absolute form are sent on with: its TLS settings, HTTP/2, timeouts and pool; `default_client()` by default: no proxy of its own, not the environment's, and 256 idle connections a host |
| `timeout` | a tunnel's connection out; 30 s by default; past it 504 |
| `idle_timeout` | a tunnel (a CONNECT's, or a request in absolute form the origin upgraded) silent both ways that long, or whose write (up to 32 KB) to a side that does not take it waited that long, ends (a side reading less than 32 KB in that time with it); 10 minutes by default; zero: none |
| `via` | Via appended both ways, `"1.1 via"`; empty by default: none |
| `allow_anonymous` | whether a proxy without `authenticate` relays anyone's: false by default, so that every CONNECT and request in absolute form is answered 407 with `Proxy-Authenticate: Basic realm="realm"`, before `allow`, `allow_address` or any connection out (a request in origin form still goes to the server's routes); true relays every client's, a proxy open to whoever reaches its address (a program's own on the loopback). `allow` and `allow_address` decide where a client may go, never who it is: a proxy with only those set refuses every client too. With `authenticate` set it changes nothing |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::test_server origin([](net::http::request, net::http::response_writer w) {
        w.write("hi\n");
    });
    net::http::forward_proxy::options o;
    o.authenticate = [](const string& user, string_view password) {
        return user == "alice" && password == "secret";
    };
    net::http::test_server proxy{net::http::forward_proxy(o)};
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    println("{}", c.get(origin.url() + "/")->status());
    c.proxy = net::http::proxy(string::concat("http://alice:secret@", proxy.url().substr(7)));
    println("{}", c.get(origin.url() + "/")->status());
}
```

Output:

```text
407
200
```

## See also

- [forward_proxy](forward_proxy/README.md)
- [socks5::server](../socks5-server/README.md)
