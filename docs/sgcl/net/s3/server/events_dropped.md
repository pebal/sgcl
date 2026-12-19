[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::events_dropped

```cpp
uint64_t events_dropped() const noexcept;
```

The events dropped at a full queue, with `block_when_full` off.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server store(net::s3::storage::memory(), {});
    println("{}", store.events_dropped());
}
```

Output:

```text
0
```

## See also

- [events](events.md)
- [server](README.md)
