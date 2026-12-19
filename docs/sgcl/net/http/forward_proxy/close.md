[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [forward_proxy](README.md)

# sgcl::net::http::forward_proxy::close

```cpp
void close() const;
```

Every tunnel closed at once, a CONNECT's or an upgraded request's, both of its connections, and the idle connections
to the origins closed. The proxy goes on serving: a request after it is served as before.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the tunnels open.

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
    c.read_line();
    c.read_line();
    p.close();
    byte b[1];
    auto r = c.read(b);
    println("ended: {}", !r || *r == 0);
}
```

Output:

```text
ended: true
```

## See also

- [tunnels](tunnels.md)
- [forward_proxy](README.md)
