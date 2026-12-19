[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a machine.

## Parameters

None.

## Return value

`true` for a machine of a run.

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
        println("{}", bool(w.main_machine()));
        co_return;
    });
}
```

Output:

```text
true
```

## See also

- [sgcl::sim::machine](README.md)
