[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::response

```cpp
#include <sgcl/net/http/response.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class response
    : public net::mixin::message_body<response> {
    public:
        using families = sgcl::families<net::family::message_body>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::response` is a response as the [client](../client/README.md) returns it, Go's `http.Response`: the status and
the head read, the body still on the connection. A 4xx or a 5xx is a response and not an error, as in Go:
[ok](ok.md) tells a 2xx. The body is read once, as text, bytes, JSON, into a file or as a stream, and its end
gives the connection back to the client's pool, with no close; Go asks for `resp.Body.Close()` too.

A `response` is a handle of one word: a copy is the same response, and a response passed by value into a task keeps
it, and its connection, alive. The program does not make one: the client does.

## Rules

- **The body** is read once, with [text](text.md), [bytes](bytes.md), [json](json.md),
  [save](save.md) or the stream [body](body.md), and its end gives the connection back to the
  client's pool. In a task, `co_await res.async_text()`; `text()` blocks the thread. Text, bytes and JSON read at
  most the client's `max_response_body_bytes` (64 MB, counted after the body's decoding; past it
  `net::errc::body_too_large`); the stream and `save` read a body of any size.
- **A secret body** (the request sent with [set_secret_response](../request/set_secret_response.md)) is read by
  [secret_text](secret_text.md) into a `crypto::secret_text`, within the same limit; the client keeps no byte of it
  behind, read, dropped or given up by `close()`. `secret_text()` of any other response throws `std::logic_error`.
- **[close](close.md)** gives the body up without waiting: when the rest of it is already in the connection's
  buffer it is dropped and the connection goes back to the pool, otherwise the connection is closed. A response
  neither read nor closed keeps its connection out of the pool until the collector finds it, which then closes the
  socket; where something else still keeps the connection's state, the client closes that connection at the next
  prune of its list or at its [close](../client/close.md). The stream `body()` has
  no close of its own: the body is given up by the response's `close()`, not by Go's `resp.Body.Close()`. A
  `close()` on another thread stops a read of the body running there, and every read after it ends with
  `io::errc::closed`.
- A body cut short is `io::errc::unexpected_eof`, a chunked framing broken `net::errc::malformed_response`, a total
  `timeout` of the client passing while it is read `ETIMEDOUT`.
- **Over HTTP/2** ([proto](proto.md) is `"HTTP/2.0"`) the body is the stream's DATA, its window given back to
  the server as it is read. `close()` of a body not read to its end resets the stream (`CANCEL`) and leaves the
  connection to the other requests. A stream the server resets while its body is read is
  `std::errc::connection_reset`; DATA that does not add up to the response's `content-length` is
  `net::errc::malformed_response` (RFC 9113 §8.1.1).

## Member types

| Type | Definition |
|---|---|
| [cache_status](../response-cache_status.md) | how the client's cache answered the request |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the copy and the move constructors: the same response; a response is made by the client |
| `(destructor)` | drops the handle |
| `operator=` | makes the handle refer to another response |

#### The head

| Function | Description |
|---|---|
| [status](status.md) | the status code |
| [ok](ok.md) | checks whether the status is 2xx |
| [proto](proto.md) | the protocol the response came over |
| [header](header.md) | the first value of a field |
| [headers](headers.md) | the fields |
| [cookies](cookies.md) | the cookies of the `Set-Cookie` fields |
| [content_length](content_length.md) | the length of the body as the response declared it |
| [uncompressed](uncompressed.md) | whether the client decoded the body by itself |
| [from_cache](from_cache.md) | how the client's cache answered the request |
| [age](age.md) | the age of a response the cache served |
| [url](url.md) | the URL the response came from, the last of the redirects |

#### The body

| Function | Description |
|---|---|
| [text, async_text](text.md) | the whole body as text |
| [bytes, async_bytes](bytes.md) | the whole body as bytes |
| [secret_text, async_secret_text](secret_text.md) | the whole body as a secret, for a request with a secret response |
| [json, async_json](json.md) | the body read as JSON: a value, or a struct of the program's |
| [save, async_save](save.md) | the body streamed into a file |
| [body](body.md) | the body as a stream |
| [trailers](trailers.md) | the trailer fields of a chunked body |
| [close](close.md) | gives the body up |

#### From net::mixin::message_body

[mixin::message_body](../../mixin/message_body/README.md): the forms for a thread, each the `async_` form above waited
for; the pages above say how this message's body is read.

| Function | Description |
|---|---|
| [bytes](../../mixin/message_body/bytes.md) | the whole body as bytes, on the calling thread |
| [text](../../mixin/message_body/text.md) | the whole body as text, on the calling thread |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /old", [](net::http::request, net::http::response_writer w) {
        w.redirect("/new");
    });
    srv.route("GET /new", [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "text/plain");
        w.write("moved here\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    net::http::response res = web.get(base + "/old");
    println("{} {} {} {}", res.status(), res.ok(), res.url().path(), res.header("Content-Type"));
    print("{}", res.text().value());
    srv.close();
}
```

Output:

```text
200 true /new text/plain
moved here
```

## See also

- [family::message_body](../../family/message_body.md): the family it declares
- [client](../client/README.md): where it comes from; [request](../request/README.md): what was sent
- [headers](../headers/README.md); [cookie](../cookie/README.md): `cookie::parse` of a `Set-Cookie` field
- [status](../status.md): the codes as constants
