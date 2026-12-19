[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::request

```cpp
#include <sgcl/net/http/request.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class request
    : public net::mixin::message_body<request> {
    public:
        using families = sgcl::families<net::family::message_body>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::request` is a request of HTTP, Go's `http.Request`: one type for the [client](../client/README.md), which builds
one and sends it ([send](../client/send.md)), and for the [server](../server/README.md), which reads one and hands it to the
handler of the route it matched. A program builds a request of a method and a URL, sets its fields and its body, and
sends it; a handler reads the wildcards of its route, the query, the fields, the cookies and the body of the one it
was given.

A `request` is a handle of one word: a copy is the same request, and a request passed by value into a task keeps it
alive. Its fields are a [headers](../headers/README.md) of its own, which [headers](headers.md) gives by reference;
the `Authorization` of a request to send and its secret fields are apart from them, secrets.

## Rules

- **Built by a program**: the method as given, the URL parsed at once by [net::url](../../url/README.md); one that does not parse,
  or a text past 512 MiB ([the limit](../../url/README.md#rules)), is reported by the send, `net::errc::invalid_url`, and
  [url](url.md) throws `invalid_argument` for it; the constructor throws nothing. A body
  is text, bytes, a stream or a [form](../form/README.md) ([set_body](set_body.md)): text and bytes are held in memory and can be sent
  again (a retry, a 307); a stream is read once, with a `Content-Length` when its length is given and chunked when it
  is not.
- **Received by a server**: [url](url.md) is the URL the request was for (`http://`, the `Host` and the
  target, or the target in absolute form); [path_value](path_value.md) gives the wildcards of the route that
  matched, unescaped; [query](query.md) the first value of a name in the query; [cookie](cookie.md)
  the first cookie of a name in the `Cookie` fields; [content_length](content_length.md) the length the
  request declared (none for chunked).
- **The body of a received request** is read once, with [text](text.md), [bytes](bytes.md) or the
  stream [body](body.md); every read is bounded by the server's `max_body_bytes` (`net::errc::body_too_large`
  past it). A request without a body has no object for it: `body()` is an empty stream, one for the program. A
  handler that does not read the body has what is left read for it after it returns, up to 256 KB (Go's bound), and
  past that the connection is closed.
- **Waiting**: a handler runs on a worker, so it reads with `co_await req.async_text()`; `text()` blocks a thread (the
  reading runs on the scheduler and the thread waits) and is for code on a thread of its own.
- [stop](stop.md) is a token stopped when the server closes and when a write of the response fails (Go's
  `r.Context()`); a long handler waits on it, or checks it.
- [trailers](trailers.md) holds the trailer fields of a chunked body once the body has been read to its end.
- **The `Authorization` of a request to send** is a [crypto::secret_text](../../../crypto/secret_text/README.md) of
  the request's own, never a field: [set_authorization](set_authorization.md) sets the whole value,
  [set_bearer_token](set_bearer_token.md) `Bearer` and a token, [set_basic_auth](set_basic_auth.md) `Basic` of a user
  and a password; [authorization](authorization.md) reads it, [header](header.md) and [headers](headers.md) do not
  show it. It wins over an `Authorization` field the program set, which is then not sent, and over the client's
  credentials. The bytes of the head or of the HTTP/2 HEADERS frame that carry it are zeroed once written, the
  exchange's copy at the end of each hop; the request keeps its own until it is set empty or the request is collected
  ([how](set_authorization.md#how-it-works)): set it empty when the request will not go again. A received request's
  `Authorization` is a field of its head.
- **Secret fields of a request to send** ([set_secret_header](set_secret_header.md)): a field whose value is a secret
  (an API key, a session token) kept the same way, under its name, read by [secret_header](secret_header.md) and
  never by [header](header.md) or [headers](headers.md). Each wins over a field of its name the program set, goes
  after the `Authorization`, is dropped by a redirect where the `Authorization` is, and keeps the request out of the
  client's cache; a name the client writes itself is refused by the send. The exchange's one copy is zeroed when the
  response's head has come.
- **A secret body of a request to send** ([set_secret_body](set_secret_body.md)): a body that is a secret (a form
  with a password, a refresh token) kept the same way, read by [secret_body](secret_body.md). A redirect that keeps the
  method (a 307 or 308; a 301, 302 or 303 of a GET or a HEAD) carries it only to the same host or one under it and
  never from `https` to `http`, else the redirect is the response; it keeps
  the request out of the client's cache. The exchange's one copy and the buffers that wrote it are zeroed when the
  exchange ends. **A secret response** ([set_secret_response](set_secret_response.md)): the response's body read
  whole by [response::secret_text](../response/secret_text.md), no buffer of the client keeping a byte of it behind,
read, dropped or given up; over HTTP/2 the connection that carried one zeroes every byte it reads from then on,
other streams' among them.
- **`Proxy-Authorization`**, plain or secret, goes only to a proxy that forwards the request (plain `http` through an
  HTTP proxy), in place of the proxy URL's credentials; on every other route it is left out of the request, which the
  program's object keeps as set (RFC 9110 §11.7.2; [the client's rules](../client/README.md#rules)).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](request.md) | constructs a request of a method and a URL, to send |
| `(destructor)` | drops the handle |
| `operator=` | makes the handle refer to another request |

#### The head

| Function | Description |
|---|---|
| [method](method.md) | the method |
| [proto](proto.md) | the protocol the request came or went over |
| [url](url.md) | the URL |
| [header](header.md) | the first value of a field |
| [headers](headers.md) | the fields |
| [authorization](authorization.md) | the `Authorization` set as a secret, empty for none |
| [secret_header](secret_header.md) | the value of a secret field, empty for none |
| [secret_body](secret_body.md) | the body set as a secret, empty for none |
| [secret_response](secret_response.md) | whether the response's body is marked a secret |

#### Modifiers

| Function | Description |
|---|---|
| [set_header](set_header.md) | sets a field, in the place of the first of its name |
| [add_header](add_header.md) | appends a field |
| [set_body](set_body.md) | sets the body to send: text, bytes, a stream or a form |
| [set_url](set_url.md) | sets the URL to send to |
| [set_stop](set_stop.md) | ties the exchange to a stop token: a stop cancels it |
| [set_authorization](set_authorization.md) | sets the `Authorization`, a secret apart from the fields |
| [set_bearer_token](set_bearer_token.md) | sets `Authorization: Bearer` of a token, a secret |
| [set_basic_auth](set_basic_auth.md) | sets `Authorization: Basic` of a user and a password, a secret sent at once |
| [set_secret_header](set_secret_header.md) | sets a field whose value is a secret, apart from the fields |
| [set_secret_body](set_secret_body.md) | sets a body that is a secret, apart from the other body forms |
| [set_secret_response](set_secret_response.md) | marks the response's body a secret, kept in no buffer of the client |
| [set_credentials](set_credentials.md) | gives credentials to answer a 401 of the request's origin with: Digest or Basic |

#### Received by a server

| Function | Description |
|---|---|
| [path_value](path_value.md) | the value of a wildcard of the route |
| [query](query.md) | the first value of a name in the query, or the query into a struct |
| [cookie](cookie.md) | the value of the first cookie of a name |
| [content_length](content_length.md) | the length of the body as the request declared it |
| [remote_endpoint](remote_endpoint.md) | the address and the port of the client |
| [tls](tls.md) | what the TLS handshake of its connection settled: the client's certificates, the resumption |
| [stop](stop.md) | a token stopped when the server closes, a write fails or the connection is lost |
| [basic_auth](basic_auth.md) | the user and the password of an `Authorization: Basic` |
| [authenticated_user](authenticated_user.md) | the user an authentication middleware let in |
| [received_at](received_at.md) | when the server began to read its head: the start of its queue delay |
| [csp_nonce](csp_nonce.md) | the nonce of the page's Content Security Policy, made by the csp middleware |

#### Negotiation

| Function | Description |
|---|---|
| [accepts](accepts.md) | the best of the offered media types for `Accept` (RFC 9110 §12.5.1), `""` for 406 |
| [accepts_language](accepts_language.md) | the offered language tag `Accept-Language` chooses by RFC 4647's lookup |
| [accepts_languages](accepts_languages.md) | the offered language tags `Accept-Language` takes by RFC 4647's filtering, heaviest first |

#### The body

| Function | Description |
|---|---|
| [text, async_text](text.md) | the whole body as text |
| [bytes, async_bytes](bytes.md) | the whole body as bytes |
| [body](body.md) | the body as a stream |
| [multipart](multipart.md) | the parts of a multipart body, read as they come |
| [form, async_form](form.md) | the fields of a form, urlencoded or multipart, as pairs or into a struct |
| [json, async_json](json.md) | the body as JSON into a struct, within a limit |
| [trailers](trailers.md) | the trailer fields of a chunked body |

#### From net::mixin::message_body

[mixin::message_body](../../mixin/message_body/README.md): the forms for a thread, each the `async_` form above waited
for; the pages above say how this message's body is read.

| Function | Description |
|---|---|
| [bytes](../../mixin/message_body/bytes.md) | the whole body as bytes, on the calling thread |
| [text](../../mixin/message_body/text.md) | the whole body as text, on the calling thread |

## Example

The server hands a request to the handler of the route it matched: the wildcards by `path_value`, the query by
`query`, the fields by `header`:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /notes/{id}", [](net::http::request req, net::http::response_writer w) {
        w.write(req.method() + " note " + req.path_value("id") + " by " + req.query("author") +
                ", " + req.header("Accept") + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::request ask("GET", base + "/notes/42?author=Ann%20B");
    ask.set_header("Accept", "text/plain");
    net::http::client web;
    print("{}", web.send(ask)->text().value());
    srv.close();
}
```

Output:

```text
GET note 42 by Ann B, text/plain
```

## See also

- [family::message_body](../../family/message_body.md): the family it declares
- [client](../client/README.md), [server](../server/README.md): where a request is sent and received
- [response](../response/README.md): what a client receives back; [response_writer](../response_writer/README.md): what a handler writes
- [headers](../headers/README.md), [cookie](../cookie/README.md)
