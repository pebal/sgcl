[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [server](README.md)

# sgcl::net::ntp::server::answered

```cpp
uint64_t answered() const noexcept;
```

The requests the server has answered since it was made, over all its sockets. A request counts once the send of its
answer has returned, so a client may hold its answer before the count shows it; once `close()` has been called and
every serve has ended, the count is final.

## Parameters

None.

## Return value

The number of answers sent.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::server srv;
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(u));
    for (int i : range(3)) {
        net::ntp::query(u.local_endpoint().to_string());
    }
    srv.close();
    serving.wait();
    println("{}", srv.answered());
}
```

Output:

```text
3
```

## See also

- [server](README.md)
