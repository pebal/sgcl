[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [forward_proxy](README.md)

# sgcl::net::http::forward_proxy::wrap

```cpp
handler wrap(const handler& next) const;
```

The proxy around a handler: a CONNECT and a request in absolute form are the proxy's, every other request goes on
to `next`. [server::use](../server/use.md) does the same around the server's routing (`srv.use(proxy)`), so that a
request in absolute form never reaches a route of the server's own, whatever its path.

## Parameters

| Parameter | Description |
|---|---|
| `next` | the handler of the requests that are not the proxy's |

## Return value

The handler of the proxy and `next`.

## Complexity

Constant.

## Exceptions

What the copy of a function throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::test_server origin([](net::http::request, net::http::response_writer w) {
        w.write("the origin's\n");
    });
    // every client: this program's own, on the loopback
    net::http::forward_proxy p({.allow_anonymous = true});
    net::http::test_server proxy(p.wrap([](net::http::request, net::http::response_writer w) {
        w.write("the proxy's own\n");
    }));
    net::http::client direct;
    print("{}", *direct.get(proxy.url() + "/status")->text());
    net::http::client through;
    through.proxy = net::http::proxy(proxy.url());
    print("{}", *through.get(origin.url() + "/status")->text());
}
```

Output:

```text
the proxy's own
the origin's
```

## See also

- [operator()](operator_call.md)
- [server::use](../server/use.md)
- [forward_proxy](README.md)
