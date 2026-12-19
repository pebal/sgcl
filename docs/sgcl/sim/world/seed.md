[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::seed

```cpp
uint64_t seed() const;
```

Returns the seed of the run.

## Parameters

None.

## Return value

The seed.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    sim::run(42, [](sim::world w) -> async::task<> {
        println("{}", w.seed());
        co_return;
    });
}
```

Output:

```text
42
```

## See also

- [sgcl::sim::world](README.md)
