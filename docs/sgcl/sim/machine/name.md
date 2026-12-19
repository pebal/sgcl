[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::name

```cpp
string name() const;
```

Returns the machine's name: its host's.

## Parameters

None.

## Return value

The name.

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
    sim::run(1, [](sim::world w) -> async::task<> {
        println("{}", w.add_machine("cache").name());
        co_return;
    });
}
```

Output:

```text
cache
```

## See also

- [sgcl::sim::machine](README.md)
