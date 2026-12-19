[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [websocket](README.md)

# sgcl::net::http::websocket::send, async_send

```cpp
expected<void, io::error> send(string_view text) const;                                      // (1)
expected<void, io::error> send(span<const byte> data) const;                                 // (2)
async::task<expected<void, io::error>> async_send(const string& text) const;                 // (3)
async::task<expected<void, io::error>> async_send(const slice<const byte>& data) const;      // (4)
template<class T> async::task<expected<void, io::error>> async_send(const T& text) const;    // (5)
```

Sends a message, whole, as one frame: masked by a client, compressed when permessage-deflate was agreed. Any number of
tasks may send at once: each frame is one write, and two never mix.

- (1, 3) A text message. The text is sent as it is: it is the program's to be UTF-8, which the peer checks.
- (2, 4) A message of bytes; (2) reads them where they lie, from any contiguous memory, a buffer on the stack among
  it.
- (1) The text is read where it lies, lent to the write until the call returns, with no copy: a
  [string_view](../../../core/aliases.md), which every text converts to, a string or a piece of one (of `substr`,
  `trim` or `split`, a line of `read_line`), a `std::string`, a literal, a `char*` or a `const char*`, each up to its
  NUL. An array of `char` is read to its NUL too, as a view reads one: an array filled to the brim, with no NUL, is
  the program's error; (5) reads one to its first NUL or its end. No text converts to the bytes of (2), so a
  text of `char` is a text message and bytes go as a span, a message of bytes.
- (5) A text message, as (3), of a literal or a character array (up to its first NUL or its end), a
  `std::string_view`, a text slice or a `std::string`; takes part only for those. A text of `char` is text: bytes go
  as a slice of bytes, (4), a message of bytes. A slice that is the whole of a string, at any length, sends that
  string's object, with no copy; any other text is copied once, into a string the task holds.
- (1–2) Write on the calling thread, which waits: for a thread of the program, never a handler.
- (3–5) The same for a task; the task holds the text or the bytes until the frame is written.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text of the message |
| `data` | the bytes of the message |

## Return value

Nothing; or the [io::error](../../../io/error/README.md): `io::errc::closed` after this side's close,
`net::errc::websocket_closed` after the peer's, the connection's error (the connection then closed).

## Complexity

Linear in the message: the mask, the compression.

## Exceptions

- (1–5) `std::logic_error` when the handle is empty (default-constructed); (3–5) throw it at the call, before a task
  is made.
- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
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
    ws.send("text");
    ws.send(vector<byte>{byte(1), byte(2), byte(3)});
    ws.send(string(100000, 'x'));
    string line = "a line of text";
    ws.send(line.substr(2, 4));
    ws.send(as_bytes(line.substr(2, 4)));
    for (int i : range(5)) {
        net::http::websocket::message m = ws.receive().value();
        println("{} {}", m.binary ? "bytes" : "text", m.data.size());
    }
    if (auto done = ws.close(); !done) println("{}", done.error().message());
    println("{}", ws.send("late").error().code() == io::errc::closed);
    srv.close();
}
```

Output:

```text
text 4
bytes 3
text 100000
text 4
bytes 4
true
```

## See also

- [receive, async_receive](receive.md)
- [sgcl::net::http::websocket](README.md)
