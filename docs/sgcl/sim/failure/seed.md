[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::seed

```cpp
uint64_t seed() const;
```

Returns the seed of the failed run: [run](../run.md) with it, and the same options, fails the same way.

## Parameters

None.

## Return value

The seed.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the failure is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::explore([](sim::world w) -> async::task<> {
        w.check(w.seed() != 5, "seed five");
        co_return;
    }, {.seeds = 10, .run = {.trace = sim::trace_level::off}});
    println("{}", r.error().seed());
}
```

Output:

```text
5
```

## See also

- [sgcl::sim::failure](README.md)
