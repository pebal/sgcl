[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::handler

```cpp
net::http::handler handler() const;
```

The server as an [http::handler](../../http/handler/README.md) value, for `server::route` and a middleware's `wrap`.
Its route takes a path of empty segments as it came — the key `a//b` is `/bucket/a//b`, the key `/a` is
`/bucket//a`, as the AWS SDKs and CLI send them —, where the router redirects any other route's to the path
without them (Go's ServeMux does the same); a middleware's `wrap` around it keeps that.

## Parameters

None.

## Return value

The handler.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server store(net::s3::storage::memory(), {});
    net::http::server app;
    app.route("/", store.handler());
    net::http::response_recorder rec;
    rec.serve(app, net::http::test_request("GET", "/"));
    println("{}", rec.header("Content-Type"));
}
```

Output:

```text
application/xml
```

## See also

- [async_serve](async_serve.md)
- [server](README.md)
