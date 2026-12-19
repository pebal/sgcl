[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::at

```cpp
duration at() const;
```

Returns the virtual time the run had taken when it failed.

## Parameters

None.

## Return value

The time since the run's start.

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
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        co_await async::sleep(3min);
        w.check(false, "late");
    }, {.trace = sim::trace_level::off});
    println("{}", r.error().at().to_string());
}
```

Output:

```text
3m0s
```

## See also

- [sgcl::sim::failure](README.md)
