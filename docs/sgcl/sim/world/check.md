[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::check

```cpp
void check(bool ok, string_view what) const;
```

Fails the run when `ok` is false: the failure's kind is `check` and `what` its signature, and the calling
task ends there, by [check_failed](../check_failed.md). The failure is recorded before the throw, so the first one
wins even when the program catches everything; the run ends after the step.

## Parameters

| Parameter | Description |
|---|---|
| `ok` | what must hold |
| `what` | the failure's signature |

## Return value

None.

## Complexity

Constant.

## Exceptions

- [check_failed](../check_failed.md) when `ok` is false.
- `std::logic_error` when the handle is empty (default-constructed), whatever `ok` is.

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
        int balance = 100 - 120;
        w.check(balance >= 0, "balance " + to_string(balance));
        co_return;
    }, {.trace = sim::trace_level::off});
    println("{}", r.error().signature());
}
```

Output:

```text
balance -20
```

## See also

- [sgcl::sim::world](README.md)
