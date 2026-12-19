[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::now

```cpp
time_point now() const;
```

Returns the run's clock: what `clock::now()` reads in the run's tasks. It starts at a constant point
(2^40 nanoseconds of the steady clock), the same in every run and every process, and moves only when nothing is ready,
to the next timer.

## Parameters

None.

## Return value

The time.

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
        time_point t0 = w.now();
        co_await async::sleep(45s);
        println("{}", duration(w.now() - t0).to_string());
    });
}
```

Output:

```text
45s
```

## See also

- [sgcl::sim::world](README.md)
