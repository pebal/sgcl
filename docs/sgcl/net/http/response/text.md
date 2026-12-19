[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response](README.md)

# sgcl::net::http::response::text, async_text

```cpp
expected<string, io::error> text() const;                                // (1), from net::mixin::message_body
async::task<expected<string, io::error>> async_text() const noexcept;    // (2)
```

Reads the whole body as text, Go's `io.ReadAll(resp.Body)`: straight into the string it returns when the body declares
its length (the room at first that length or what has come plus 64 KB, whichever is less, then doubling, never past the
length: a length is not taken at its word before its bytes come), or gathered as it comes and copied once; the end of the body gives the
connection back to the client's pool. The body is read once: a second read gives what is left, `""`. A response
without a body (to HEAD, a 204, a 304) gives `""`. At most the client's `max_response_body_bytes` (64 MB by default)
is read, counted after the body's decoding: a body past it is `net::errc::body_too_large`, and its connection is
closed (over HTTP/2 its stream is reset); [body](body.md) reads one of any size.

1. Blocks the calling thread: the reading runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

(1) comes from [net::mixin::message_body](../../mixin/message_body/text.md), the form for a thread: (2) waited for.

## Parameters

None.

## Return value

The body, or the [error](../../../io/error/README.md) of its reading: `io::errc::unexpected_eof` for a body cut short,
`net::errc::malformed_response` for a broken chunked framing (or HTTP/2 DATA that does not add up to the
`content-length`), `net::errc::body_too_large` past the client's `max_response_body_bytes`, `ETIMEDOUT` when the
client's `timeout` passes,
`std::errc::connection_reset` for an HTTP/2 stream the server reset, or the error of the connection.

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

async::task<string> fetch(string url) {
    net::http::client web;
    net::http::response res = co_await web.async_get(url);
    co_return co_await res.async_text();
}

int main() {
    net::http::server srv;
    srv.route("GET /note", [](net::http::request, net::http::response_writer w) {
        w.write("buy milk\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    net::http::response res = web.get(base + "/note");
    print("{}", res.text().value());
    println("[{}]", res.text().value());
    print("{}", async::run(fetch(base + "/note")));
    srv.close();
}
```

Output:

```text
buy milk
[]
buy milk
```

## See also

- [bytes](bytes.md), [json](json.md), [save](save.md), [body](body.md): the body in another form
- [sgcl::net::http::response](README.md)
