[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::sometimes

```cpp
void sometimes(bool happened, const string& what) const;
```

Records that a property was reached in this run (`happened`) or not: [summary](../summary.md)`::reached`
names the ones that were, and [explore](../explore.md) reports in
[explore_summary](../explore_summary.md)`::never_reached` those true in no seed, so a scenario shows it covers what it
claims (a crash that hit a write, a fault that fired).

## Parameters

| Parameter | Description |
|---|---|
| `happened` | whether the property holds now |
| `what` | its name, copied into the run's record of properties |

## Return value

None.

## Complexity

Logarithmic in the names given.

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
    auto r = sim::explore([](sim::world w) -> async::task<> {
        w.sometimes(w.random().next_int(10) == 0, "one in ten");
        co_return;
    }, {.seeds = 100});
    println("never reached: {}", r->never_reached.size());
}
```

Output:

```text
never reached: 0
```

## See also

- [sgcl::sim::world](README.md)
