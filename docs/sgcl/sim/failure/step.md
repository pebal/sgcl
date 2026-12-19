[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::step

```cpp
uint64_t step() const;
```

Returns the step the run failed at: the number of tasks resumed and jobs run by then.

## Parameters

None.

## Return value

The step.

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
    auto r = sim::run(1, [](sim::world) -> async::task<> {
        for (;;) {
            co_await async::yield();
        }
    }, {.step_limit = 500, .trace = sim::trace_level::off});
    println("{}", r.error().step());
}
```

Output:

```text
500
```

## See also

- [sgcl::sim::failure](README.md)
