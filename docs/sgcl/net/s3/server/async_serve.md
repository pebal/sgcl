[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::async_serve

```cpp
async::task<> async_serve(net::http::request r, net::http::response_writer w) const noexcept;
```

A request served: its signature checked, its operation done, its answer written — S3's XML, its fields, its status, an `<Error>` for a refusal. What a route of the program's calls; [handler](handler.md) is the same as a value.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the request |
| `w` | its writer |

## Return value

The task.

## Complexity

Linear in the request's body and the answer's.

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
    app.max_body_bytes = 0;
    app.route("/", [store](net::http::request r, net::http::response_writer w) {
        return store.async_serve(r, w);
    });
    net::http::response_recorder rec;
    rec.serve(app, net::http::test_request("GET", "/"));
    println("{}", rec.status());
}
```

Output:

```text
403
```

## See also

- [handler](handler.md)
- [server](README.md)
