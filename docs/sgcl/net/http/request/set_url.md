[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_url

```cpp
request& set_url(const string& url) noexcept;
```

Sets the URL the request goes to, parsed now as the [constructor](request.md) parses it; a URL that does not parse is
the send's error, `net::errc::invalid_url`. What the request already holds — its method, fields and body — stays. A
[reverse_proxy](../reverse_proxy/README.md)'s `rewrite` sends a request elsewhere with it.

On a server's request, in a [middleware](../middleware.md) given to [server::use](../server/use.md), it is a rewrite:
the router takes the request by the new URL — its route, its [path_value](path_value.md)s, a 404, a 405 or the router's
redirect — as Go's `r.URL.Path = …` in a middleware before the `ServeMux`. The middlewares do not run again: a
URL rewritten to itself is routed once. A URL that does not parse is answered 500. In a route's handler, or in a
middleware's `wrap` around one route, the route is chosen already: what the handler calls sees the new URL, and the
route stays. A [file_server](../file_server/README.md) and a [reverse_proxy](../reverse_proxy/README.md) behind the
rewrite serve the new path; the server's [access_log](../server/access_log.md) and a
[request_log](../request_log/README.md) record the path the client sent.

## Parameters

| Parameter | Description |
|---|---|
| `url` | the URL, `http://` or `https://` |

## Return value

`*this`.

## Complexity

Linear in the length of the URL. A request whose URL is not set is routed by the path of its head, without a URL made
for it.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::test_server ts([](net::http::request r, net::http::response_writer w) {
        w.write(r.url().path() + " " + r.header("X-Kept") + "\n");
    });
    net::http::request req("GET", ts.url() + "/first");
    req.set_header("X-Kept", "yes");
    req.set_url(ts.url() + "/second");
    print("{}", ts.client().send(req)->text().value());
    req.set_url("not a url");
    println("{}", ts.client().send(req).error().code().message());
}
```

Output:

```text
/second yes
invalid URL
```

A rewrite in a middleware of the server:

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use([](net::http::request& req, net::http::response_writer&) {
        if (req.url().path() == "/old/report") {
            req.set_url(req.url().with_path("/v2/report")->to_string());
        }
        return true;
    });
    srv.route("GET /old/report", [](net::http::request, net::http::response_writer w) {
        w.write("the old handler\n");
    });
    srv.route("GET /v2/{name}", [](net::http::request req, net::http::response_writer w) {
        w.write(req.path_value("name") + " at " + req.url().request_target() + "\n");
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/old/report?year=2026"));
    print("{}", rec.body());
}
```

Output:

```text
report at /v2/report?year=2026
```

## See also

- [url](url.md): the URL it holds
- [middleware](../middleware.md): where a rewrite runs
- [(constructor)](request.md): the method and the URL
- [sgcl::net::http::request](README.md)
