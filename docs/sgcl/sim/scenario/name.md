[sgcl](../../README.md) › [sim](../README.md) › [scenario](README.md)

# sgcl::sim::scenario::name

```cpp
const char* name() const noexcept;
```

Returns the scenario's name: the pointer its [constructor](scenario.md) was given.

## Parameters

None.

## Return value

The name.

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

async::task<> nothing(sim::world) {
    co_return;
}

sim::scenario s("named", nothing);

int main() {
    println("{}", s.name());
}
```

Output:

```text
named
```

## See also

- [sgcl::sim::scenario](README.md)
