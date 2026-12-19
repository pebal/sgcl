[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::trace_level

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    enum class trace_level : uint8_t { off, failure, full };
}
```

What of a run's [trace](trace.md) is written to a file (`options::trace`). Its hash is computed in every
run whatever the level.

| Value | Description |
|---|---|
| `off` | the hash alone, nothing written |
| `failure` | a failed seed is run once more with its trace written (the default) |
| `full` | every run writes its trace |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        w.check(false, "fails on purpose");
        co_return;
    }, {.trace = sim::trace_level::off});
    println("trace written: {}", !r.error().trace_path().empty());
}
```

Output:

```text
trace written: false
```

## See also

- [The trace](trace.md)
- [options](options.md)
- [sgcl::sim](README.md)
