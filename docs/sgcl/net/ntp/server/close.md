[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [server](README.md)

# sgcl::net::ntp::server::close

```cpp
void close() const;
```

Every socket of the server closed: the serves in progress end with `net::errc::server_closed`, and a serve after it
too.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the sockets.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::server srv;
    auto serving = async::spawn(srv.async_serve("127.0.0.1:0"));
    srv.close();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
true
```

## See also

- [serve, async_serve](serve.md)
- [server](README.md)
