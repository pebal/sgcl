[sgcl](../../README.md) › [sim](../README.md) › [scenario](README.md)

# sgcl::sim::scenario::test

```cpp
test_type test() const noexcept;
```

Returns the scenario's function, `async::task<> (*)(world)`, which [run](../run.md) takes too.

## Parameters

None.

## Return value

The function.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> passes(sim::world) {
    co_return;
}

sim::scenario s("passes", passes);

int main() {
    auto r = sim::run(4, s.test());
    println("{}", bool(r));
}
```

Output:

```text
true
```

## See also

- [sgcl::sim::scenario](README.md)
