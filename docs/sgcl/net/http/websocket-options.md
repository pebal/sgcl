[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [websocket](websocket/README.md) › options

# sgcl::net::http::websocket::options

```cpp
#include <sgcl/net/http/websocket.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class websocket {
    public:
        struct options {
            vector<string> subprotocols;
            http::headers headers;
            vector<string> origins;
            size_t max_message_bytes = size_t(32) << 20;
            duration ping_interval = 30 * second;
            duration handshake_timeout = 30 * second;
            bool compression = false;
            async::stop_token stop;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::websocket::options` is how a WebSocket connection is made and kept, on either side: what a client
offers and a server takes, the fields of the handshake, the origins a server lets in, the limit of a message,
keep-alive, compression and a stop. A plain struct, its fields set by name; the forms of
[connect](websocket/connect.md) and [accept](websocket/accept.md) without it take its defaults.

## Member objects

| Member | Description |
|---|---|
| `subprotocols` | a client's offer (`Sec-WebSocket-Protocol`), in its order, each a token and each once (RFC 6455 §4.1; else `std::errc::invalid_argument` before the dial); a server's own, its preference first: it takes the first of them the client offered. Empty by default: none |
| `headers` | a client's fields of the request (`Origin`, `Authorization`, `Cookie`); a server's of the 101. The handshake's own fields are not taken from it, nor a client's `Proxy-Authorization`, which the origin would read. Empty by default |
| `origins` | a server's: the hosts of `Origin` it takes beside the request's own (`"app.example"`, or the origin whole, `"https://app.example"`), `"*"` for every one; a request without `Origin` is taken. Empty by default: the request's own host alone, as Go's gorilla checks it |
| `max_message_bytes` | the most bytes of a message received (after decompression), past which the connection fails with close 1009 and `net::errc::body_too_large`; 32 MB by default. A frame's declared length is not taken at its word: the message grows by the bytes that came (twice them, 64 KB at least), so a header declaring 32 MB and nothing after it holds 64 KB |
| `ping_interval` | keep-alive, on either side: a ping each interval while the connection is open, whether the peer was heard or not, and the connection closed when a [receive](websocket/receive.md) has waited in one read of the connection from the moment a ping was written to a look one interval later, and nothing of the peer came, where a pong, any frame and the bytes of a frame's payload as they come count (the receive then fails with `ETIMEDOUT`, "no answer to a ping"); a ping behind this side's own message is judged from its write. Limits: while no receive waits nothing is judged, so a peer gone silent under a side that only sends is ended by the writes' own bounds (a server's `write_idle_timeout`, the system's) or by [close](websocket/close.md); a written ping still waits behind what both systems' buffers hold (here up to 1.4 MB), so a peer reading less than that within an interval can be closed while it reads ([the rules](websocket/README.md#rules)). 30 s by default; zero: none |
| `handshake_timeout` | a client's dial and handshake together, `ETIMEDOUT` past it; zero or less: none; 30 s by default |
| `compression` | permessage-deflate (RFC 7692): offered by a client, taken by a server when a client offers it; `false` by default |
| `stop` | closes the connection with 1001 (going away) when stopped, the waits ending with `ECANCELED`; none by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("/ws", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        net::http::websocket::options o;
        o.compression = true;
        o.headers.set("X-Server", "sgcl");
        net::http::websocket ws = (co_await net::http::websocket::async_accept(req, w, o)).value();
        while (auto m = co_await ws.async_receive()) {
            co_await ws.async_send(m->text());
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "ws://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/ws";

    net::http::websocket::options o;
    o.compression = true;
    o.max_message_bytes = 1 << 20;
    o.headers.set("Authorization", "Bearer token");
    net::http::websocket ws = net::http::websocket::connect(url, o).value();
    ws.send(string(100000, 'z'));
    println("{} {}", ws.compression(), ws.receive()->data.size());
    if (auto done = ws.close(); !done) println("{}", done.error().message());
    srv.close();
}
```

Output:

```text
true 100000
```

A peer that never answers a ping, a client of raw bytes that makes the handshake and then sends nothing: the
server's receive fails one interval after its first ping, the interval set short here:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::event closed;
    net::http::server srv;
    srv.route("/ws", [closed](net::http::request req,
                              net::http::response_writer w) -> async::task<> {
        net::http::websocket::options o;
        o.ping_interval = 100ms;  // 30 s by default
        net::http::websocket ws = (co_await net::http::websocket::async_accept(req, w, o)).value();
        auto m = co_await ws.async_receive();
        println("{}", m.error().message());
        closed.set();
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    // the handshake of RFC 6455's example key, then silence
    net::connection c = net::tcp::connect(l.local_endpoint()).value();
    c.write("GET /ws HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
    closed.wait();
    if (auto done = c.close(); !done) println("{}", done.error().message());
    srv.close();
}
```

Output:

```text
websocket no answer to a ping: Operation timed out
```

## See also

- [connect, async_connect](websocket/connect.md), [accept, async_accept](websocket/accept.md): what take them
- [websocket](websocket/README.md)
