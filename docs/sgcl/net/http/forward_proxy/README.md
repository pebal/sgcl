[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::forward_proxy

```cpp
#include <sgcl/net/http/forward_proxy.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class forward_proxy {
    public:
        struct options;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::http::forward_proxy` is a forward proxy in a [server](../server/README.md): what a client configured with
`http_proxy`, `curl --proxy` or [client::proxy](../client/README.md) reaches every origin through, Squid's job. A
`CONNECT host:port` opens a tunnel, a pipe of bytes to the target that the client then speaks TLS (or anything) over;
a request whose target is a whole URL (`GET http://example.com/x HTTP/1.1`, the absolute form) is sent on to that
URL and its response passed back, as a [reverse_proxy](../reverse_proxy/README.md) passes a backend's. Go has no
forward proxy in its standard library.

It is a middleware and a handler: `srv.use(proxy)` takes the proxy's requests ahead of the routes and leaves the
others to them, so the server keeps pages of its own (a health check); `srv.route("/", proxy)` answers every request
as the proxy's.

## Rules

- A CONNECT and a request in absolute form are the proxy's; a request in origin form (`GET /x`) is the server's
  ([wrap](wrap.md), `use`), or 400 for the plain handler ([operator()](operator_call.md)).
- **Who is served.** With `authenticate`, a request without Basic credentials in Proxy-Authorization that it
  accepts is answered 407 with `Proxy-Authenticate: Basic realm="…"`. A proxy with no `authenticate` and the
  options' `allow_anonymous` false, the default, answers every CONNECT and request in absolute form 407 so, before
  any rule or connection out: a 407 from a proxy whose `authenticate` is not set has that cause. `allow_anonymous`
  true names the proxy open to whoever reaches it. `allow` sees the client's address and the target as the client
  wrote it (`"host:port"`, the scheme's port for a URL without one; the host of a request in absolute form as the URL
  parser reads it, `http://127.1/` as `127.0.0.1:80`) and its refusal is 403. `allow_address` sees each address the
  proxy connects to, a name's after its lookup, before the connection is made, and its refusal of every address of
  the target is 403: the rule on addresses, which a name leading to a refused address does not pass. With it set,
  the unspecified address (`0.0.0.0`, `::`), which reaches this machine, is refused before the rule is asked. It is
  asked of the requests in absolute form only when `client` has no dial and no proxy of its own, and then they go
  through a pool of connections of the proxy's own. Neither rule goes further than the proxy.
- The hop-by-hop fields of a request sent on are not passed on (Proxy-Authorization and Proxy-Connection among
  them); its Host is the URL's; Via is appended when `via` is set; no X-Forwarded-For is added (a forward proxy is
  the client's).
- A target that cannot be reached is 502, one that takes longer than `timeout` 504. An origin that refuses a
  request in absolute form before it has read the whole body (a 413, a 503) has that answer passed back to the
  client, not 502, the body stopped at it (the [client's rule](../client/README.md#rules)); one that answers 200 at
  once and reads on gets the whole body. A refusal that comes while the client's upload pauses is passed back when
  the upload goes on, as through a [reverse_proxy](../reverse_proxy/README.md). A CONNECT to a host the C library
  reads as a number but [ip_address](../../ip_address/README.md) refuses (`127.1`, `0x7f.1`) cannot be reached.
- A tunnel's bytes go both ways as they come; one side's end is passed to the other as a half close (awaited in the
  tunnel's task; over TLS its `close_notify` waits at most `idle_timeout` when one is set, else 5 s), and the tunnel
  ends when both have ended, when it is silent `idle_timeout` both ways, when its write of up to 32 KB to a side
  that does not take it has waited `idle_timeout` (a side reading less than 32 KB in that time is cut as one that
  does not read), when the server closes, or at [close](close.md). Bytes the client sent after its CONNECT, before
  the answer, go first. A request in absolute form that the origin upgrades (`101 Switching Protocols`) is a tunnel
  from then on: relayed the same way, with the same `idle_timeout`, counted by [tunnels](tunnels.md) and ended as a
  CONNECT's is.
- CONNECT over HTTP/2 is answered 501: an HTTP/2 stream is not a connection to tunnel.
- A handle of one word: a copy shares the settings and the tunnels.

## Member types

| Type | Definition |
|---|---|
| [options](../forward_proxy-options.md) | the credentials, the rules, the dial, the client, the timeouts, Via |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](forward_proxy.md) | a proxy with the options given, or the defaults |
| `operator=` | the handle of another proxy |
| [operator()](operator_call.md) | the handler: every request the proxy's |
| [wrap](wrap.md) | the middleware around a handler |
| [tunnels](tunnels.md) | the tunnels open |
| [close](close.md) | every tunnel closed |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::test_server origin([](net::http::request r, net::http::response_writer w) {
        w.write("hello, Via " + r.header("Via") + "\n");
    });
    net::http::forward_proxy::options o;
    o.via = "gate";
    o.allow_anonymous = true;  // every client: this program's own, on the loopback
    net::http::test_server proxy{net::http::forward_proxy(o)};
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    auto r = c.get(origin.url() + "/");
    print("{}", *r->text());
}
```

Output:

```text
hello, Via 1.1 gate
```

## See also

- [forward_proxy::options](../forward_proxy-options.md)
- [proxy](../proxy/README.md): the client's side
- [reverse_proxy](../reverse_proxy/README.md)
- [socks5::server](../../socks5-server/README.md): a SOCKS5 proxy
- [net::http](../README.md)
