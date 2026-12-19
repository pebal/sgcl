[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [forward_proxy](README.md)

# sgcl::net::http::forward_proxy::tunnels

```cpp
size_t tunnels() const noexcept;
```

The tunnels open: a CONNECT's, counted from its answer `200 Connection Established`, and a request in absolute form
that the origin upgraded, counted from its `101 Switching Protocols`, each to its end.

## Parameters

None.

## Return value

The number of tunnels.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::listener target = net::tcp::listen("127.0.0.1:0");
    // every client: this program's own, on the loopback
    net::http::forward_proxy p({.allow_anonymous = true});
    net::http::test_server proxy(p);
    net::connection c = net::tcp::connect(proxy.url().substr(7));
    c.write("CONNECT " + target.local_endpoint().to_string() + " HTTP/1.1\r\nHost: x\r\n\r\n");
    println("{}", **c.read_line());
    println("{}", p.tunnels());
    p.close();
}
```

Output:

```text
HTTP/1.1 200 Connection Established
1
```

## See also

- [close](close.md)
- [forward_proxy](README.md)
