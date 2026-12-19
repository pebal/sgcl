[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [client](README.md)

# sgcl::net::http::client::send, async_send

```cpp
expected<response, io::error> send(const request& req) const;                                // (1)
async::task<expected<response, io::error>> async_send(const request& req) const noexcept;    // (2)
```

Sends the [request](../request/README.md) and follows the redirects, Go's `Client.Do`: a connection is taken from the pool
or dialed, the head and the body written, and the head of the response read; the body stays on the connection, to be
read from the [response](../response/README.md). Every other method of the client that sends is this one with a request it
builds. What is sent, what is refused before a byte goes out, the redirects, the retries and the timeouts are the
[client's rules](README.md#rules), read from the settings when the send starts.

1. Blocks the calling thread: the exchange runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

## Parameters

| Parameter | Description |
|---|---|
| `req` | the request: its method, URL, fields and body; a body given as a stream is read as it is sent |

## Return value

The response, its body not read yet; a 4xx or a 5xx is a response, also one that came before the body went out whole.
A refusal (300 or above, the 413 or the 503 of a server that does not take the body) stops the body, within the
bytes already on their way; a 2xx sent during the body lets it go on to its end, and the response is returned after
it ([an answer while the body goes out](README.md#rules)). Or the [error](../../../io/error/README.md), naming the
method and the URL: the connection's (`ECONNREFUSED`, a TLS error), `ETIMEDOUT` past a timeout,
`std::errc::invalid_argument` for a request that cannot be sent (a method, a field or a target that is not valid on
the wire), the error of a body's stream that fails to be read (`io::errc::unexpected_eof` for one that ends before its
length), over HTTP/1.1 and HTTP/2 alike, or one of [net::errc](../../errc.md): `invalid_url`, `unsupported_scheme`,
`malformed_response`, `header_too_large`, `too_many_redirects`.

An error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`https://joe:s3cret@example.com/` reads `https://example.com/`; an `@` of its path, query or fragment stays. A text
that does not parse, or parses without a host, loses everything from after the scheme's `://` (from its start
without one) through its last `@`, so there an `@` of a path or query takes the host with it. The error drops what
the URL's form marks as user information, nothing else: a URL mistyped so that its password parses as a path,
`http://u://x:pw@host/`, is shown whole, the password in it.

## Complexity

One exchange for each redirect, on a connection of the pool or a new one.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

A request built by hand: a method of its own, a field and a body:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("PUT /notes/{id}", [](net::http::request req, net::http::response_writer w)
                                     -> async::task<> {
        auto text = co_await req.async_text();
        w.write("note " + req.path_value("id") + " (" + req.header("Content-Type") + "): " +
                text.value() + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::request note("PUT", base + "/notes/7");
    note.set_header("Content-Type", "text/plain");
    note.set_body("buy milk");
    net::http::client web;
    net::http::response res = web.send(note);
    print("{} {}", res.status(), res.text().value());
    srv.close();
}
```

Output:

```text
200 note 7 (text/plain): buy milk
```

`timeout` bounds the whole exchange; past it the send is `ETIMEDOUT`:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::http::server srv;
    srv.route("GET /slow", [](net::http::request, net::http::response_writer w) -> async::task<> {
        co_await async::sleep(1s);
        w.write("late\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    web.timeout = 200ms;
    auto slow = web.send(net::http::request("GET", base + "/slow"));
    println("{}", slow.error().is_timeout());
    srv.close();
}
```

Output:

```text
true
```

A server that refuses an upload before it has read the body: its answer is the response, and the client stops the
body of 4 MiB there:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("PUT /upload", [](net::http::request, net::http::response_writer w) {
        w.set_status(413);
        w.write("uploads are closed\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::request upload("PUT", base + "/upload");
    upload.set_body(string(size_t(4) << 20, 'x'));
    net::http::client web;
    net::http::response res = web.send(upload);
    print("{} {}", res.status(), res.text().value());
    srv.close();
}
```

Output:

```text
413 uploads are closed
```

## See also

- [get](get.md), [head](head.md), [post](post.md): the requests the client builds
- [request](../request/README.md): what is sent; [response](../response/README.md): what comes back
- [sgcl::net::http::client](README.md)
