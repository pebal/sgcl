[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [forward_proxy](README.md)

# sgcl::net::http::forward_proxy::operator()

```cpp
async::task<> operator()(request r, response_writer w) const noexcept;
```

The handler of a server whose every request is the proxy's: `srv.route("/", proxy)`, or a
[test_server](../test_server/README.md) made of it. A CONNECT opens a tunnel, a request in absolute form is sent on
to its URL; a request in origin form (`GET /x`), which is not a proxy's, is answered 400. Where the server keeps
pages of its own beside the proxy, [server::use](../server/use.md) or [wrap](wrap.md) takes the proxy's requests and
leaves the rest.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the request received |
| `w` | its writer |

## Return value

The task of the exchange, done when the response has been passed back or the tunnel has ended.

## Complexity

Linear in the bytes passed on.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::test_server proxy(net::http::forward_proxy{});
    net::http::client direct;
    println("{}", direct.get(proxy.url() + "/x")->status());
}
```

Output:

```text
400
```

## See also

- [wrap](wrap.md)
- [server::route](../server/route.md)
- [forward_proxy](README.md)
