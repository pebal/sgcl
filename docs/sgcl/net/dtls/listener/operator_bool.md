[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [listener](README.md)

# sgcl::net::dtls::listener::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a listener: false for a default-constructed one, true for one [listen](../listen.md) gave,
closed or not.

## Parameters

None.

## Return value

`true` for a listener.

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
    println("{} {}", bool(net::dtls::listener()), bool(l));
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
false true
```

## See also

- [(constructor)](listener.md)
- [listener](README.md)
