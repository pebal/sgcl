[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response](README.md)

# sgcl::net::http::response::secret_text, async_secret_text

```cpp
expected<crypto::secret_text, io::error> secret_text() const;                       // (1)
async::task<expected<crypto::secret_text, io::error>> async_secret_text() const;    // (2)
```

Reads the whole body as a secret, into a [crypto::secret_text](../../../crypto/secret_text/README.md), for a response
whose request was sent with [set_secret_response](../request/set_secret_response.md), which made the client keep no
byte of the body behind it. The end of the body gives the connection back to the client's pool. The body is read
once: a second read gives what is left, an empty text. At most the client's `max_response_body_bytes` (64 MB by
default) is read: a body past it is `net::errc::body_too_large`, as for [text](text.md). A body in a coding the program
asked for itself comes as it came: the client decodes only what it asked for, and for such a request asks for none.
In Go the body is read by `io.ReadAll(resp.Body)` into a slice nobody zeroes.

1. Blocks the calling thread: the reading runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

## How it works

The text's room is grown by doubling into a new block, the old one zeroed as it goes; the bytes come from the
connection's buffers, which zero each byte they give away (over HTTP/2 the stream's own wiping storage). Each byte of
the body is copied once into the text, plus once per doubling; nothing else allocates per byte.

## Parameters

None.

## Return value

The body, or the [error](../../../io/error/README.md) of its reading, as for [text](text.md):
`io::errc::unexpected_eof` for a body cut short, `net::errc::malformed_response` for a broken framing,
`net::errc::body_too_large` past the client's `max_response_body_bytes`, `ETIMEDOUT` when the client's `timeout`
passes, `std::errc::connection_reset` for an HTTP/2 stream the server reset, or the error of the connection.

## Complexity

Linear in the size of the body.

## Exceptions

- `std::logic_error` at the call for a response whose request was sent without
  [set_secret_response](../request/set_secret_response.md); (2) before its task is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<bool> fetch(string url) {
    net::http::client web;
    net::http::request req("POST", url);
    req.set_secret_response();
    net::http::response res = (co_await web.async_send(req)).value();
    crypto::secret_text key = (co_await res.async_secret_text()).value();
    co_return key.equals("k3y-of-the-service");
}

int main() {
    net::http::server srv;
    srv.route("POST /key", [](net::http::request, net::http::response_writer w) {
        w.write("k3y-of-the-service");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/key";

    net::http::client web;
    net::http::request req("POST", url);
    req.set_secret_response();
    net::http::response res = web.send(req).value();
    println("{}", res.secret_text()->size());
    println("{}", res.secret_text()->empty());
    println("{}", async::run(fetch(url)));
    srv.close();
}
```

Output:

```text
18
true
true
```

## See also

- [set_secret_response](../request/set_secret_response.md): the request that asks for it
- [text](text.md): the body as plain text
- [sgcl::net::http::response](README.md)
