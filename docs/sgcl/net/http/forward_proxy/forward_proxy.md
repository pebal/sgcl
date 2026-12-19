[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [forward_proxy](README.md)

# sgcl::net::http::forward_proxy::forward_proxy

```cpp
forward_proxy();                              // (1)
explicit forward_proxy(const options& o);     // (2)
forward_proxy(const forward_proxy& other);    // (3)
```

1. A proxy for everyone to everywhere: no credentials asked, every target allowed, TCP from here.
2. A proxy with the [options](../forward_proxy-options.md): the credentials, the rules, the dial, the client, the
   timeouts, Via.
3. The same proxy: a copy shares the settings and the tunnels.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the options, copied |
| `other` | the proxy to share |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::test_server origin([](net::http::request, net::http::response_writer w) {
        w.write("hi\n");
    });
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;  // every client: this program's own, on the loopback
    o.allow = [](const net::endpoint&, const string& target) { return target.ends_with(":443"); };
    net::http::test_server only_tls{net::http::forward_proxy(o)};
    net::http::client c;
    c.proxy = net::http::proxy(only_tls.url());
    println("{}", c.get(origin.url() + "/")->status());
}
```

Output:

```text
403
```

## See also

- [forward_proxy::options](../forward_proxy-options.md)
- [forward_proxy](README.md)
