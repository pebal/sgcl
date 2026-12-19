[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [client](README.md)

# sgcl::net::nats::client::max_payload

```cpp
size_t max_payload() const;
```

The largest message the server takes, from its INFO, its header block and its data together, at most 64 MiB
(nats-server's own ceiling; a larger value announced is taken as 64 MiB); a larger publication or request is refused
by the client with `errc::max_payload`, and a larger message from the server ends the connection.

## Parameters

None.

## Return value

The size in bytes.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    println("{}", nc.max_payload());
}
```

Output:

```text
1048576
```

## See also

- [publish](publish.md)
- [client](README.md)
