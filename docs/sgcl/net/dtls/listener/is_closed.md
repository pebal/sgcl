[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [listener](README.md)

# sgcl::net::dtls::listener::is_closed

```cpp
bool is_closed() const;
```

Whether [close](close.md) was called on this listener, by any of its handles.

## Parameters

None.

## Return value

`true` after [close](close.md).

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
    println("{}", l.is_closed());
    if (auto done = l.close(); !done) println("{}", done.error().message());
    println("{}", l.is_closed());
}
```

Output:

```text
false
true
```

## See also

- [close](close.md)
- [listener](README.md)
