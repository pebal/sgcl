[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_secret_body

```cpp
request& set_secret_body(string_view text) noexcept;    // (1)
template<std::same_as<crypto::secret_text> S>
request& set_secret_body(const S& text) noexcept;       // (2)
```

Sets a body that is a secret (a form with a password, a refresh token or a client secret, a JSON document with a key)
as the request's own: the text copied into a [crypto::secret_text](../../../crypto/secret_text/README.md), never into
one of the forms of [set_body](set_body.md), so neither a log nor the client's cache sees it.
[secret_body](secret_body.md) reads it. It goes with every send of the request, with its `Content-Length`. It replaces
a body set with `set_body`, as a later `set_body` replaces it; an empty text takes it away. In Go the body is a reader
as any other, `bytes.NewReader(b)`, and stays in the program's slice.

1. Reads the text from a view, which a literal, a `const char*` and a `string` give.
2. Takes a `secret_text` as itself, copied the same way: a template that only a `secret_text` deduces, so that a
   literal is never ambiguous between the two.

A redirect that keeps the method, a 307 or 308 and a 301, 302 or 303 of a `GET` or a `HEAD`, sends the body again to
the same host or one under it, on any port, never from `https` to plain `http`; such a redirect to any other place is
not followed and is the response the program gets. A 301, 302 or 303 of any other method drops the body with the
method, as for any body: the next hop is a `GET` without one. A request with a secret body is neither served from the client's
[cache](../cache/README.md) nor stored in it (its answer reports `cache_status::none`). The `Content-Type` is the
program's to set, as for a text body.

## How it works

The request keeps its copy until the body is set empty, replaced or the request is collected, whose sweep zeroes it:
a request may be sent again. Set it empty when the request will not go again, to zero it now; the library's own
requests that send a secret body (the token requests of [oauth2](../../oauth2/README.md)) do so once sent.

A send makes one copy of the body for its exchange, held by the exchange's own frame and zeroed when the exchange
ends, done or failed; a retry or a redirect reads the same copy. Over HTTP/1.1 the head and the body are written
together from wiping storage of their exact size, zeroed when the write ends, done or failed. Over HTTP/2 the body is
copied into a block of the hop's own and sent from there in DATA frames, never through the connection's output
buffer; each frame's bytes are zeroed once its write ends, done or failed, and what the stream never took (a reset,
the connection's end) at once.

A request without a secret body pays a test of emptiness per send. One with it pays a copy of the body per send and,
per hop, one allocation the size of the head and the body (HTTP/1.1) or of the body (HTTP/2), and the zeroing of
those bytes.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the body; a view (1) or a `secret_text` (2), copied; empty: the body taken away |

## Return value

`*this`.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("POST /login", [](net::http::request req, net::http::response_writer w)
                                 -> async::task<> {
        net::query_params fields = (co_await req.async_form()).value();
        w.write(fields.get("user") + (fields.get("password") == "s3cret" ? " in\n" : " out\n"));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    net::http::request req("POST", base + "/login");
    req.set_header("Content-Type", "application/x-www-form-urlencoded");
    req.set_secret_body("user=ann&password=s3cret");
    print("{}", web.send(req)->text().value());
    println("{}", req.secret_body().size());
    req.set_secret_body("");  // zeroed now: the request goes no more
    println("{}", req.secret_body().empty());
    srv.close();
}
```

Output:

```text
ann in
24
true
```

## See also

- [secret_body](secret_body.md): the body read
- [set_secret_response](set_secret_response.md): a response whose body is a secret
- [set_secret_header](set_secret_header.md): a field whose value is a secret
- [set_body](set_body.md): a body that is not a secret
- [sgcl::net::http::request](README.md)
