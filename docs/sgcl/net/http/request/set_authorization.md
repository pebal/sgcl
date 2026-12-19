[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_authorization

```cpp
request& set_authorization(string_view value) noexcept;    // (1)
template<std::same_as<crypto::secret_text> S>
request& set_authorization(const S& value) noexcept;       // (2)
```

Sets the request's `Authorization` (RFC 9110 §11.6.2) as a secret: the whole value — `Bearer <token>`,
`Basic <base64>`, another scheme's — copied into a [crypto::secret_text](../../../crypto/secret_text/README.md) of the
request's own, never into its fields. [header](header.md) and [headers](headers.md) do not show it,
[authorization](authorization.md) does. It goes with every send of the request, in place of the client's own
[credentials](../credentials.md) and token source, and in place of an `Authorization` field set with
[set_header](set_header.md), which is then not sent: a request carries one. An empty value takes it away. In Go the
value is a header as any other, `r.Header.Set("Authorization", …)`.

1. Reads the value from a view, which a literal, a `const char*` and a `string` give.
2. Takes a `secret_text` as itself, copied the same way: a template that only a `secret_text` deduces, so that a
   literal is never ambiguous between the two.

A redirect to the same host or one under it carries the value; one to another host, or from `https` to plain `http`,
does not, nor any later hop of that exchange, as the client drops every `Authorization` there
([the rules](../client/README.md#rules)).

## How it works

The request keeps its copy until the value is set again, set empty, or the request is collected, whose sweep zeroes
it: a request may be sent again. Set it empty when the request will not go again, to zero it now. The library's own
requests do so once sent: the token requests of [oauth2](../../oauth2/config/README.md), the userinfo request of
[oidc](../../oidc/provider/userinfo.md), the requests of a [webdav](../../webdav/client/README.md) client and the
revalidation a [cache](../cache/README.md) sends behind a stale response.

A send clones the value for each hop of its exchange (each redirect) and zeroes that copy at the hop's end. Over
HTTP/1.1 the head of a request with the value is built in wiping storage of its exact size, the rest of the head made
first in a buffer that never holds a byte of the value, lent to the write and zeroed when the write ends, done or
failed. Over HTTP/2 the field is encoded last into the connection's field buffer, its room reserved beforehand for the
whole block so that it does not grow with the value in it, then copied into a managed block made for it and sent from
there as the payloads of the HEADERS and CONTINUATION frames; the field buffer is zeroed at once, the block when the
write that took it ends, or at the connection's end when no write took it. HPACK never indexes the value (a literal
never indexed, RFC 7541 §7.1.3), so no table of the connection keeps it.

A request without the value pays a few tests of emptiness, no measurable cost. One with it pays, each time its head
goes, one allocation the size of the head (HTTP/1.1) or of the block's bound and one copy of the block (HTTP/2), and
the zeroing of those bytes; through a [cache](../cache/README.md), one HMAC-SHA256 of the value per lookup, and per
store of a response that varies on it.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the whole value of the field, its scheme first; a view (1) or a `secret_text` (2), copied; empty: none |

## Return value

`*this`.

## Complexity

Linear in the length of the value.

## Exceptions

None. A value with CR, LF, NUL or another control but a tab is refused by the send, not here: it fails with
`std::errc::invalid_argument`, `invalid header value: Authorization`, before a byte goes, the value never in the
message.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /me", [](net::http::request req, net::http::response_writer w) {
        w.write(req.header("Authorization") == "ApiKey k-1" ? "signed in\n" : "who are you?\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/me";

    net::http::request req("GET", url);
    req.set_authorization("ApiKey k-1");
    println("[{}]", req.header("Authorization"));
    net::http::client web;
    print("{}", web.send(req)->text().value());

    req.set_authorization("ApiKey k-1\r\nInjected: yes");
    println("{}", web.send(req).error().message());
    req.set_authorization("");
    print("{}", web.send(req)->text().value());
    srv.close();
}
```

Output:

```text
[]
signed in
send invalid header value: Authorization: Invalid argument
who are you?
```

## See also

- [set_bearer_token](set_bearer_token.md): `Bearer` and a token
- [set_basic_auth](set_basic_auth.md): `Basic` of a user and a password
- [authorization](authorization.md): the value read back
- [set_credentials](set_credentials.md): credentials sent only when the server asks
- [request](README.md)
