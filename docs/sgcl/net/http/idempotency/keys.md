[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [idempotency](README.md)

# sgcl::net::http::idempotency::keys

```cpp
size_t keys() const noexcept;
```

Returns how many keys the middleware keeps now: the running ones and the answered ones still in its store. A key let
go of (a 5xx, a 401 or 403, a streamed answer) is not among them.

## Parameters

None.

## Return value

The count.

## Complexity

Constant, under the store's lock.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::idempotency once;
    net::http::server srv;
    srv.route("POST /a", once.wrap([](net::http::request, net::http::response_writer w) {
        w.write("ok");
    }));
    srv.route("POST /b", once.wrap([](net::http::request, net::http::response_writer w) {
        w.error(net::http::status::forbidden);
    }));
    for (const char* target : {"/a", "/a", "/b"}) {
        auto req = net::http::test_request("POST", target, "x");
        req.set_header("Idempotency-Key", "\"k1\"");
        net::http::response_recorder rec;
        rec.serve(srv, req);
    }
    println("{}", once.keys());
}
```

Output:

```text
1
```

## See also

- [idempotency](README.md)
