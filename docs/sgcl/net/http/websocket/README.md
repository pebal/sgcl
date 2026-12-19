[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::websocket

```cpp
#include <sgcl/net/http/websocket.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class websocket {
    public:
        struct options;   // subprotocols, fields, origins, the limit, keep-alive, compression, a stop
        struct message;   // a message received: text or bytes
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::websocket` is a WebSocket connection (RFC 6455): messages of text or of bytes both ways over one
connection, made by a client, [connect](connect.md) (or a client's own [websocket](../client/websocket.md), through its
proxy and TLS settings), or by a server's handler, [accept](accept.md), which answers the request's upgrade and takes
the connection over from the server. Go's standard library has no WebSocket (gorilla/websocket and
`golang.org/x/net/websocket` are outside it); here it is a type of the HTTP module, and permessage-deflate (RFC 7692)
is in it.

A connection is a handle of one word: a copy is the same connection, and a handle passed into a task keeps it. A
message is sent whole, as one frame ([send](send.md)); [receive](receive.md) puts the frames of the next message
together and answers on its way what the peer asks: a ping by its pong, a close by its close.

## Rules

- **Messages**: text (UTF-8, checked as it comes: a byte that cannot be there fails the connection at once with close
  1007) or bytes; at most `options::max_message_bytes` (32 MB), past which the connection fails with close 1009.
- **One receive at a time**, any number of sends from any number of tasks: each frame is one write, and the
  frames of two sends never mix.
- **Masking**: a client masks every frame with a key from `crypto::random`, a server never does, and each side refuses
  a frame masked the other way (close 1002), as it refuses a reserved bit or opcode, a control frame fragmented or
  longer than 125 bytes, a continuation with no message, a message inside another.
- **Closing**: [close](close.md) sends a close frame (1000 by default, a code and a reason of up to 123 bytes),
  waits for the peer's at most 5 s (read by the receive that waits, when there is one) and closes the connection. A
  close of the peer is answered with the same code and the connection closed; every call after it is
  `net::errc::websocket_closed`, the peer's code in [close_status](close_status.md) and its reason in
  [close_reason](close_reason.md). After this side's close every call is `io::errc::closed`.
- **Keep-alive**, on both sides by default: a ping each `options::ping_interval` (30 s) while the connection is open,
  whether the peer was heard or not. The peer is judged only under a receive that waits: the connection is closed
  when a receive has waited in one read of the connection from the moment a ping was written to a look one interval
  later, and nothing of the peer came meanwhile. A pong, any frame and the bytes of a frame's payload as they come all
  count, so a peer in the middle of one large frame is never taken for a silent one; a ping waiting behind this side's
  own message (a message is one frame) is judged from the moment it was written, not from when it was due, and while
  it waits no second ping starts and nothing is judged. RFC 6455 §5.5.2 makes the pong a MUST, so a conforming peer
  that reads is never closed by it. The close fails the waiting receive, and every call after it, with `ETIMEDOUT`, an
  [io::error](../../../io/error/README.md) whose message holds "no answer to a ping". A half-open connection or a
  peer that never answers pings is so closed one to two intervals after the receive began waiting (30 s to 60 s by
  default). Zero turns the pings and the close off. The ping goes out by a task of its own, one at a time, so a write
  the peer does not take never holds the next look; once a close is sent, the close's own wait of 5 s bounds the
  rest. `options::stop` closes the connection with 1001 (going away) when stopped (`ECANCELED`).
- **What the keep-alive does not find**, or finds wrongly:
  - a silent peer while no receive waits. The keep-alive reads nothing itself, so a pong that comes while the program
    runs no receive lies unread and says nothing either way; a side that only sends, or works longer than an interval
    between two receives, keeps its connection, and a peer gone silent under it, or one that stops reading while this
    side writes a long message, is ended by the writes (a server's `write_idle_timeout`, the system's own bounds, a
    write deadline) or by [close](close.md), which waits for the peer's close at most 5 s. Lifting it takes a
    keep-alive that reads the connection itself and holds what it read for the next receive;
  - a slow reader. A written ping still waits behind what both systems' buffers hold (measured up to 1.4 MB on macOS
    over the loopback with the default buffers), so a peer that reads less than that within an interval can be
    closed while it reads. Lifting it takes this side's write progress counted as a sign of the peer's life.
- **A connection let go of without [close](close.md)** (a handler that returns or throws after the accept, the last
  handle dropped) is collected: the keep-alive and the stop's watch hold it weakly, and a ping only while it is
  written, so only an operation in progress (a receive that waits, a send, the keep-alive's ping while its write
  waits) keeps it, until that operation ends. A ping written to a peer that stopped reading waits until a server's
  `write_idle_timeout` cuts it, and on a client until the connection itself ends. Its connection ends at the next
  collection, where the peer sees it end, and a server's place of `max_connections` comes back within a second after,
  as for any connection taken over ([server](../server/README.md#connections)). The keep-alive ends at its next look,
  and a stop's watch with it. With pings off and a stop given, the watch keeps a few hundred bytes (its frame and the
  connection's end) until the stop comes.
- **permessage-deflate** when `options::compression` is on at both ends: the client offers it, the server takes the
  first offer that does not ask it for a window under 32 KB (`server_max_window_bits` below 15). Each direction keeps
  its window from one message to the next unless its `no_context_takeover` was agreed; the compressor is the compress
  module's DEFLATE at level 1, a sync flush per message.
- **A message carrying a secret**, the library's own ([mqtt](../../mqtt/client/connect.md)'s CONNECT with its
  password), goes uncompressed, as RFC 7692 §6 lets any message: none of it enters the compressor's window, and no
  compressed length tells anything of its bytes. The copies the write makes of it (the frame's buffer, the masked copy)
  are zeroed when the write ends, done or failed. Any other message pays one test for it.
- **Not over HTTP/2** (RFC 8441): a client asks for `http/1.1` alone by ALPN on `wss://`, and [accept](accept.md) of a
  request that came over HTTP/2 answers 505.
- The blocking forms run the exchange on the scheduler and wait for it, so they are for a thread of the program,
  never a handler; a handler awaits the `async_` forms.
- A handle of one word: a copy is the same connection and equal to it ([operator==](operator_cmp.md)), and a move
  copies the word, so a moved-from handle is still the connection. One without a connection (default-constructed)
  answers [operator bool](operator_bool.md) with `false` and `==`; every other operation throws `std::logic_error` at
  the call, an async form before its task is made.

## How it works

The keep-alive is a task of the connection's that wakes once each interval and holds the connection only for its look.
When its last ping has been written and an interval has passed since, a receive was then waiting in a read of the
connection, that same read still waits and nothing of the peer was heard since, it closes the connection; while the
ping is still behind this side's writes it judges nothing and waits another interval. Otherwise it starts the next
ping in a task of its own, which notes when the ping was written and which read was waiting then. A connection pays
for it one allocation when it is made (the object that tells its end to the keep-alive and the stop's watch), and each
interval one timer wake and one ping frame, whether the peer was heard or not (2 bytes from a server, 6 from a client
with its mask), the frame's task and the peer's pong; hearing the peer is one read of the clock and one store per
frame or read of a payload's bytes, and a receive's read that waits stores twice more, before and after the wait (a
frame already buffered pays nothing).

## Member types

| Type | Definition |
|---|---|
| [options](../websocket-options.md) | the settings of a connection |
| [message](../websocket-message.md) | a message received: text or bytes |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](websocket.md) | no connection |
| [connect, async_connect](connect.md) | a client's connection to a URL (static) |
| [accept, async_accept](accept.md) | a server's connection of a request's upgrade (static) |
| [send, async_send](send.md) | sends a message of text or of bytes |
| [receive, async_receive](receive.md) | the next message |
| [ping, async_ping](ping.md) | sends a ping |
| [close, async_close](close.md) | the close handshake |

#### Observers

| Function | Description |
|---|---|
| [subprotocol](subprotocol.md) | the subprotocol the server chose |
| [compression](compression.md) | whether permessage-deflate was agreed |
| [close_status](close_status.md) | the code of the peer's close |
| [close_reason](close_reason.md) | the reason of the peer's close |
| [is_closed](is_closed.md) | whether the connection is closed |
| [connection](connection.md) | the connection under it |
| [operator bool](operator_bool.md) | whether there is a connection |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are the same connection |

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
            co_await ws.async_send("echo: " + m->text());
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "ws://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/echo";

    net::http::websocket ws = net::http::websocket::connect(url).value();
    ws.send("hello");
    println("{}", ws.receive()->text());
    if (auto done = ws.close(); !done) println("{}", done.error().message());
    srv.close();
}
```

Output:

```text
echo: hello
```

## See also

- [client::websocket](../client/websocket.md): through a client's proxy and TLS settings
- [server](../server/README.md), [response_writer::hijack](../response_writer/hijack.md): the connection taken over
- [errc](../../errc.md): `websocket_handshake`, `websocket_protocol`, `websocket_closed`
- RFC 6455, RFC 7692; `tests/net/http/websocket.cpp` (the codec, cases in Autobahn's manner written from the RFC, a
  peer written by hand in Go from the RFC with the standard library alone)
