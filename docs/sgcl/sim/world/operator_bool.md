[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a run.

## Parameters

None.

## Return value

`true` for a world given by a run.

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

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        println("{} {}", bool(w), bool(sim::world()));
        co_return;
    });
}
```

Output:

```text
true false
```

## See also

- [sgcl::sim::world](README.md)
