[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [listener](README.md)

# sgcl::net::dtls::listener::close

```cpp
expected<void, io::error> close() const;
```

Closes the socket: the listener's task ends, the [accept](accept.md) waiting ends with `io::errc::closed`, the
associations not yet accepted are closed, and those given out lose their socket. A second close does nothing.

The listener's cookie keys, the HMAC-SHA-256 keys of its stateless cookies, are zeroed by the close under the
listener's lock, and by the end of its loop when that comes first (the program's socket closed under a listener made
from it); they are never left to the collector. After that no cookie is made and none is taken: a hello still in
flight gets no HelloVerifyRequest or HelloRetryRequest cookie, and a cookie made before does not start an
association.

## Parameters

None.

## Return value

Nothing: the call does not fail.

## Complexity

Linear in the associations waiting for accept.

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
    if (auto done = l.close(); !done) println("{}", done.error().message());
    println("{} {}", l.is_closed(), l.accept().error().code() == io::errc::closed);
}
```

Output:

```text
true true
```

## See also

- [is_closed](is_closed.md)
- [listener](README.md)
