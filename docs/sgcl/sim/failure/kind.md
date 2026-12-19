[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::kind

```cpp
failure_kind kind() const;
```

Returns why the run failed: a [failure_kind](../failure_kind.md).

## Parameters

None.

## Return value

The kind.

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
        throw std::runtime_error("boom");
        co_return;
    }, {.trace = sim::trace_level::off});
    println("{}", r.error().kind() == sim::failure_kind::exception);
}
```

Output:

```text
true
```

## See also

- [sgcl::sim::failure](README.md)
