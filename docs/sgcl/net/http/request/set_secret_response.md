[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_secret_response

```cpp
request& set_secret_response(bool on = true) noexcept;
```

Marks the response's body as a secret (a token endpoint's answer, a key a service hands out), to be read whole by
[response::secret_text](../response/secret_text.md) into a [crypto::secret_text](../../../crypto/secret_text/README.md):
no buffer of the client keeps a byte of the body once it has left it, whether the body is read, dropped unread,
refused past the limit or given up by the response's [close](../response/close.md), a timeout or a stop; over HTTP/2
also the frames of the body that come after the client let its stream go. Off by default;
[secret_response](secret_response.md) reads it. In Go the body goes through the transport's buffers as any other, which nobody zeroes.

The client asks for no content coding with it: it sends `Accept-Encoding: identity` unless the program set the field,
and decodes nothing, so no decoder's window holds the body. A body in a coding the program asked for itself comes as
it came. A request so marked is neither served from the client's [cache](../cache/README.md) nor stored in it (its
answer reports `cache_status::none`).

## How it works

The mark goes with every response of the request's exchange, a redirect's and a 401's included. Over HTTP/1.1 it is
set on the connection before the request goes, since the body's first bytes may come with the head: from then on the
connection's read buffer zeroes every byte it gives away and what it leaves behind when it moves or grows, so a
connection back in the pool holds none of the body, and its room is zeroed whole where the exchange fails or the
connection's work ends; the mark stays on that connection for its life, its later exchanges included. Over HTTP/2
the stream keeps the body's bytes in wiping storage of its own, never in the blocks of a plain body. The connection
is marked when the first such stream opens on it, for the connection's life: from the first read that sees the mark,
every byte the connection's reader has taken from its read buffer is zeroed there, whatever stream the frame was of,
so a DATA frame that comes after the client reset its stream (the body refused past the limit, a timeout, a malformed
body, the response's close) is zeroed too, and what the buffer leaves behind when it moves or grows is zeroed as over
HTTP/1.1. The buffer is zeroed whole when the connection's work ends.

A response so marked pays the zeroing of each byte of the body where it leaves a buffer; the connection's later
exchanges pay it too, and over HTTP/2 so do the other streams of the connection, plain ones among them: one zeroing of
each byte read, in a buffer the read has just passed. A connection that never carried such a response pays a test of
the mark per read.

## Parameters

| Parameter | Description |
|---|---|
| `on` | whether the response's body is a secret |

## Return value

`*this`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("POST /token", [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "text/plain");
        w.write("t0ken-of-the-service");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    net::http::request req("POST", base + "/token");
    req.set_secret_response();
    net::http::response res = web.send(req).value();
    crypto::secret_text token = res.secret_text().value();
    println("{} {}", res.status(), token.equals("t0ken-of-the-service"));
    println("{}", token);
    token.clear();  // zeroed now: the program is done with it
    srv.close();
}
```

Output:

```text
200 true
[REDACTED]
```

## See also

- [secret_response](secret_response.md): the mark read
- [response::secret_text](../response/secret_text.md): the body read as a secret
- [set_secret_body](set_secret_body.md): a body to send that is a secret
- [sgcl::net::http::request](README.md)
