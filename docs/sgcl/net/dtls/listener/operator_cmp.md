[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [listener](README.md)

# sgcl::net::dtls::listener::operator==

```cpp
friend bool operator==(const listener& a, const listener& b) noexcept;
```

Whether `a` and `b` are the same listener: copies of one handle. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same listener.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();
    net::dtls::listener same = l;
    println("{} {}", same == l, net::dtls::listener() == l);
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true false
```

## See also

- [operator bool](operator_bool.md)
- [listener](README.md)
