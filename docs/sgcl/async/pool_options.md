[sgcl](../README.md) › [async](README.md)

# sgcl::async::pool_options

```cpp
#include <sgcl/async/pool.h>   // or <sgcl/async.h>

namespace sgcl::async {
    struct pool_options {
        size_t max_size = 16;
        size_t max_idle = 16;
        duration max_lifetime = duration::zero();
        duration max_idle_time = duration::zero();
    };
}
```

`sgcl::async::pool_options` is the limits of a [pool](pool/README.md): how many resources may be out at once, how many
idle ones it keeps, and how long a resource lives and may stay idle. A plain value; filled by designated
initializers: `{.max_size = 8, .max_idle_time = 30s}`.

## Member objects

| Member | Description |
|---|---|
| `max_size` | the resources out and being made at once, at least 1: a get past it waits. 16 by default |
| `max_idle` | the idle resources kept; one given back past it is dropped. 16 by default |
| `max_lifetime` | a resource older than this is dropped when it is given back or found idle; zero, the default, for no limit |
| `max_idle_time` | an idle resource unused longer than this is dropped when the pool next looks at the idle ones; zero, the default, for no limit |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::pool_options o{.max_size = 4, .max_idle = 2, .max_lifetime = 30min};
    async::pool<int> p([] { return 1; }, o);
    println("{} {}", p.options().max_size, p.options().max_lifetime.minutes());
}
```

Output:

```text
4 30
```

## See also

- [pool](pool/README.md): what the options limit
