[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [listener](README.md)

# sgcl::net::dtls::listener::local_endpoint

```cpp
endpoint local_endpoint() const;
```

The address and port the listener's socket is bound to: the port the system chose for `":0"`.

## Parameters

None.

## Return value

The [endpoint](../../endpoint/README.md).

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
    println("{} {}", l.local_endpoint().address(), l.local_endpoint().port() != 0);
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
127.0.0.1 true
```

## See also

- [connection::local_endpoint](../connection/local_endpoint.md)
- [listener](README.md)
