[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_secret_header

```cpp
request& set_secret_header(const string& name, string_view value) noexcept;    // (1)
template<std::same_as<crypto::secret_text> S>
request& set_secret_header(const string& name, const S& value) noexcept;       // (2)
```

Sets a field whose value is a secret (an API key, a session token, a key's base64) as the request's own: the value
copied into a [crypto::secret_text](../../../crypto/secret_text/README.md) under the name, never into the request's
fields. [header](header.md) and [headers](headers.md) do not show it, [secret_header](secret_header.md) does. It goes
with every send of the request, after the [Authorization](set_authorization.md), in place of a field of the same
name set with [set_header](set_header.md), which is then not sent. The name is compared without case: setting it
again under another case replaces the value. An empty value takes the field away. In Go the value is a header as any
other, `r.Header.Set(name, value)`.

1. Reads the value from a view, which a literal, a `const char*` and a `string` give.
2. Takes a `secret_text` as itself, copied the same way: a template that only a `secret_text` deduces, so that a
   literal is never ambiguous between the two.

The send refuses, with `std::errc::invalid_argument` and before a byte goes, a name that is not a token
(`invalid header name: <name>`), `Authorization`, which is [set_authorization](set_authorization.md)'s
(`invalid secret header: Authorization (set_authorization)`), a name the client writes itself or that ends at the hop
(`invalid secret header: <name> (the client's own)`), and a value with CR, LF, NUL or another control but a tab
(`invalid header value: <name>`); the value is never in the message. The names the client writes itself:

| Name | Why |
|---|---|
| `Host` | the URL's authority (over HTTP/2 `:authority`) |
| `Content-Length`, `Transfer-Encoding` | the body's framing, the client's |
| `Connection`, `Keep-Alive`, `Proxy-Connection`, `TE`, `Upgrade` | the connection's own, ending at the hop (RFC 9110 §7.6.1, RFC 9113 §8.2.2) |

A redirect to the same host or one under it carries the secret fields; one to another host, or from `https` to plain
`http`, does not, nor any later hop of that exchange, as for the request's own `Authorization`
([the client's rules](../client/README.md#rules)). A request with a secret field is neither served from the client's
[cache](../cache/README.md) nor stored in it (its answer reports `cache_status::none`); an unsafe one still drops the
URL's entries. A `Proxy-Authorization`, set here or by [set_header](set_header.md), goes only to a proxy that
forwards the request (plain `http` through an HTTP proxy), in place of the proxy URL's credentials; on every other
route (a tunnel, SOCKS5, no proxy) it is left out, since the origin would read it.

## How it works

The request keeps its copies until a value is set empty or the request is collected, whose sweep zeroes them: a
request may be sent again. Set a value empty when the request will not go again, to zero it now; the library's own
requests that carry secrets (a [sigv4](../../sigv4/sign.md) session token, an [s3](../../s3/sse_customer_key.md)
customer key) do so once sent. A reference [secret_header](secret_header.md) gave is valid until the next
`set_secret_header`, of any name.

A send makes one copy of the secret fields for its exchange, held by the exchange's own frame, which ends when the
response's head has come (or the exchange fails, or the client is closed): the copy is zeroed then, a body read long
after keeping nothing of it, and a retry or a redirect reads the same copy. Over HTTP/1.1 the head of such a request
is built in wiping storage of its exact size, the rest of the head made first in a buffer that never holds a byte of a
secret, lent to the write and zeroed when the write ends, done or failed. Over HTTP/2 each secret field is encoded last
into the connection's field buffer, reserved beforehand for the whole block, copied into a managed block of its own and
sent from there; the field buffer is zeroed at once, the block when its write ends. HPACK never indexes a secret field
(a literal never indexed, RFC 7541 §7.1.3), so no table of the connection keeps it, and its name goes in lower case,
its value without spaces or tabs at either end, as every field over HTTP/2.

A request without secret fields pays a test of emptiness per hop. One with them pays a copy of each value per send
and, each time its head goes, one allocation the size of the head (HTTP/1.1) or of the block's bound and one copy of
the block (HTTP/2), and the zeroing of those bytes.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name, compared without case |
| `value` | the value; a view (1) or a `secret_text` (2), copied; empty: the field taken away |

## Return value

`*this`.

## Complexity

Linear in the number of secret fields and the length of the value.

## Exceptions

None. What the send refuses is its error, as above.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        w.write(req.header("X-Api-Key") + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    net::http::request req("GET", base + "/");
    req.set_secret_header("X-Api-Key", "k3y-of-the-program");
    print("{}", web.send(req)->text().value());
    println("{}", req.header("X-Api-Key").empty());
    req.set_secret_header("X-Api-Key", "");  // zeroed now: the request goes no more

    req.set_secret_header("Content-Length", "5");
    println("{}", web.send(req).error().message());
    srv.close();
}
```

Output:

```text
k3y-of-the-program
true
send invalid secret header: Content-Length (the client's own): Invalid argument
```

## See also

- [secret_header](secret_header.md): the value read
- [set_authorization](set_authorization.md): the `Authorization` as a secret
- [set_header](set_header.md): a plain field
- [sgcl::net::http::request](README.md)
