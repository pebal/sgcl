[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::text, async_text

```cpp
expected<string, io::error> text() const;                                // (1), from net::mixin::message_body
async::task<expected<string, io::error>> async_text() const noexcept;    // (2)
```

Reads the whole body of a received request as text, Go's `io.ReadAll(r.Body)`: straight into the string it returns
when it has a `Content-Length` (the room at first that length or what has come plus 64 KB, whichever is less, then
doubling, never past the length: a length the client declared is not taken at its word before its bytes come), or
gathered as its bytes come and copied once. The read is bounded by the server's
`max_body_bytes`: a chunked body past it is `net::errc::body_too_large` (a request that declares a longer
`Content-Length` is answered 413 by the server before the handler runs). A read waits at most the server's
`body_idle_timeout` (60 s) for the body's next bytes, then fails with `std::errc::timed_out` (over HTTP/2 the stream
is reset). The body is
read once: a second read, or one after [body](body.md) was read, gives what is left. A request without a body gives
`""`.

1. Blocks the calling thread: the reading runs on the scheduler and the thread waits for it. For code on a thread of
   its own, never a handler, which runs on a worker.
2. Returns a task that does the same: a handler is a task and writes `co_await req.async_text()`.

(1) comes from [net::mixin::message_body](../../mixin/message_body/text.md), the form for a thread: (2) waited for.

## Parameters

None.

## Return value

The body, or the [error](../../../io/error/README.md) of its reading: `net::errc::body_too_large`,
`io::errc::unexpected_eof` for a body cut short, `std::errc::timed_out` for one whose bytes stopped coming, or the
error of the connection.

## Complexity

Linear in the size of the body.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.max_body_bytes = 16;
    srv.route("POST /notes", [](net::http::request req, net::http::response_writer w)
                                 -> async::task<> {
        auto text = co_await req.async_text();
        if (!text) {
            w.write(text.error().message() + "\n");
            co_return;
        }
        w.write("saved: " + text->to_upper() + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    net::http::response saved = web.post(base + "/notes", "text/plain", "buy milk");
    print("{} {}", saved.status(), saved.text().value());
    net::http::request long_note("POST", base + "/notes");
    long_note.set_body(io::buffer(string("x").repeat(100)));  // chunked: no length to refuse
    net::http::response cut = web.send(long_note);
    print("{} {}", cut.status(), cut.text().value());
    net::http::response refused = web.post(base + "/notes", "text/plain", string("x").repeat(100));
    println("{}", refused.status());
    srv.close();
}
```

Output:

```text
200 saved: BUY MILK
200 read body: body too large
413
```

## See also

- [bytes](bytes.md): the body as bytes; [body](body.md): the body as a stream
- [max_body_bytes](../server/README.md#member-objects): the bound of a read
- [sgcl::net::http::request](README.md)
