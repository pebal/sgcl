[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::erase_zone

```cpp
bool erase_zone(string_view origin) const;
```

Takes every view of the origin out, primary or secondary (a secondary's timers stopped), from the next query on.

## Parameters

| Parameter | Description |
|---|---|
| `origin` | the zone's origin |

## Return value

`true` when there was a zone of the origin.

## Complexity

Linear in the server's origins.

## Exceptions

`std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be started
([async: The rules](../../async/README.md#the-rules), 5): it comes after the zone is erased and its secondaries
stopped, each woken task queued for the workers' next start, and in place of the `bool`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone("example.test.", {}));
    println("{} {}", ns.erase_zone("example.test."), ns.erase_zone("example.test."));
}
```

Output:

```text
true false
```

## See also

- [put_zone](put_zone.md)
- [sgcl::net::dns::name_server](README.md)
