[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [websocket](README.md)

# sgcl::net::http::websocket::connect, async_connect

```cpp
static expected<websocket, io::error> connect(const string& url);                                    // (1)
static expected<websocket, io::error> connect(const string& url, const options& o);                  // (2)
static async::task<expected<websocket, io::error>> async_connect(string url) noexcept;               // (3)
static async::task<expected<websocket, io::error>> async_connect(string url, options o) noexcept;    // (4)
```

A client's connection to `url`: the opening handshake of RFC 6455 §4.1 over a connection of the HTTP client of the
process ([http::download](../download.md)'s, its settings the defaults: the environment's proxy, the system's roots).
A request `GET` with `Upgrade: websocket`, a random key, version 13, the subprotocols and the fields of `o`, and
permessage-deflate offered when `o.compression` is on; the answer must be 101 with the accept of the key, a
subprotocol offered or none, an extension offered or none. Redirects are not followed. A client of the program's
settings is [client::websocket](../client/websocket.md).

- (1, 3) The default [options](../websocket-options.md): no subprotocol, no field, 32 MB a message, 30 s for the
  handshake, a ping every 30 s.
- (2, 4) Those of `o`.
- (1–2) Run the exchange on the scheduler and wait for it on the calling thread: for a thread of the program, never
  a handler.
- (3–4) The same for a task.

`ws://` and `wss://` (and `http://`, `https://` as the same); `wss://` is TLS 1.3 (or
1.2, to a server without 1.3) with ALPN `http/1.1` alone.
Through an HTTP proxy the connection goes through a `CONNECT` tunnel, never as a forwarded request. A
`Proxy-Authorization` among the fields of `o` is left out of the handshake on every route, since the origin would read
it; a tunnel's `CONNECT` carries the proxy URL's credentials alone.

## Parameters

| Parameter | Description |
|---|---|
| `url` | `ws://` or `wss://`, the host, the port, the path and the query |
| `o` | the subprotocols, the fields, the limit, keep-alive, compression, the timeout, a stop |

## Return value

The connection; or the [io::error](../../../io/error/README.md), its operation `GET` and its path the URL:
`net::errc::invalid_url`, `net::errc::unsupported_scheme` for a URL of another scheme, the dial's error
(`ECONNREFUSED`, a TLS error, a proxy's), `net::errc::malformed_response`, `net::errc::websocket_handshake` for an
answer that is not an upgrade (the status and what is wrong with it after the URL: `(404: the status is not 101)`),
`ETIMEDOUT` past `o.handshake_timeout`, `ECANCELED` for `o.stop`, and `std::errc::invalid_argument` before anything is
dialed: for a subprotocol that is not a token or comes twice (RFC 6455 §4.1), the URL followed by what is wrong
(`(invalid subprotocol: a\x0D\x0AX: y)`), and for a field of `o.headers` that cannot be sent (a name that is not a
token, a value with CR, LF or another control), its operation `send` and its path the field.

An error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`wss://joe:s3cret@example.com/chat` reads `wss://example.com/chat`; an `@` of its path, query or fragment stays. A
text that does not parse, or parses without a host, loses everything from after the scheme's `://` (from its start
without one) through its last `@`, so there an `@` of a path or query takes the host with it. The error drops what
the URL's form marks as user information, nothing else: a URL mistyped so that its password parses as a path,
`http://u://x:pw@host/`, is shown whole, the password in it.

## Complexity

The dial and one round trip.

## Exceptions

- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3–4) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("/echo", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        net::http::websocket ws = (co_await net::http::websocket::async_accept(req, w)).value();
        while (auto m = co_await ws.async_receive()) {
            m->binary ? co_await ws.async_send(m->data) : co_await ws.async_send(m->text());
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "ws://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/echo";

    net::http::websocket ws = net::http::websocket::connect(url).value();
    ws.send("first");
    println("{}", ws.receive()->text());
    if (auto done = ws.close(); !done) println("{}", done.error().message());

    auto wrong = net::http::websocket::connect("ws://127.0.0.1:1/");
    println("{}", wrong.error().code() == std::errc::connection_refused);
    auto scheme = net::http::websocket::connect("ftp://example.com/");
    println("{}", scheme.error().code() == net::errc::unsupported_scheme);
    srv.close();
}
```

Output:

```text
first
true
true
```

## See also

- [client::websocket](../client/websocket.md): through a client of the program's settings
- [accept, async_accept](accept.md): the server's side
- [options](../websocket-options.md)
- [sgcl::net::http::websocket](README.md)
